#include "disk_index.h"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <system_error>

#include "disk_format.h"

namespace fs = std::filesystem;

namespace lre {

namespace {

std::vector<char> read_whole_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open " + path.string());
    const std::streamsize size = in.tellg();
    std::vector<char> buf(static_cast<size_t>(size));
    in.seekg(0);
    if (size > 0 && !in.read(buf.data(), size)) throw std::runtime_error("cannot read " + path.string());
    return buf;
}

// Decodes little-endian integers from a byte buffer, checking bounds on
// every read so a truncated or corrupt file produces an error instead of
// reading past the end.
class ByteCursor {
public:
    ByteCursor(const std::vector<char>& buf, std::string name) : buf_(buf), name_(std::move(name)) {}

    uint32_t u32() {
        uint32_t v;
        copy(&v, sizeof(v));
        return v;
    }
    uint64_t u64() {
        uint64_t v;
        copy(&v, sizeof(v));
        return v;
    }
    std::string str(size_t n) {
        need(n);
        std::string s(buf_.data() + pos_, n);
        pos_ += n;
        return s;
    }
    void copy(void* dst, size_t n) {
        need(n);
        std::memcpy(dst, buf_.data() + pos_, n);
        pos_ += n;
    }
    bool done() const { return pos_ == buf_.size(); }

private:
    void need(size_t n) const {
        if (buf_.size() - pos_ < n) throw std::runtime_error("corrupt index: " + name_ + " is truncated");
    }

    const std::vector<char>& buf_;
    std::string name_;
    size_t pos_ = 0;
};

}  // namespace

IoMode parse_io_mode(const std::string& name) {
    if (name == "pread") return IoMode::Pread;
    if (name == "mmap") return IoMode::Mmap;
    throw std::runtime_error("unknown I/O mode '" + name + "' (expected pread or mmap)");
}

const char* io_mode_name(IoMode mode) {
    return mode == IoMode::Mmap ? "mmap" : "pread";
}

DiskIndex::DiskIndex(const std::string& dir, IoMode mode) : dir_(dir), mode_(mode) {
    const fs::path root(dir);
    if (!fs::exists(root / disk::kHeaderFile)) {
        throw std::runtime_error("no index found in '" + dir + "' (missing " + disk::kHeaderFile + ")");
    }

    // header.bin
    uint32_t num_terms = 0;
    {
        const auto buf = read_whole_file(root / disk::kHeaderFile);
        ByteCursor cur(buf, disk::kHeaderFile);
        char magic[sizeof(disk::kMagic)];
        cur.copy(magic, sizeof(magic));
        if (std::memcmp(magic, disk::kMagic, sizeof(magic)) != 0) {
            throw std::runtime_error("not an index directory (bad magic in header.bin): " + dir);
        }
        const uint32_t version = cur.u32();
        if (version != disk::kVersion) {
            throw std::runtime_error("unsupported index version " + std::to_string(version) +
                                     " (rebuild the index with build_index)");
        }
        const uint32_t codec = cur.u32();
        if (codec != static_cast<uint32_t>(Codec::Raw) && codec != static_cast<uint32_t>(Codec::Vbyte)) {
            throw std::runtime_error("corrupt index: unknown codec " + std::to_string(codec) + " in header.bin");
        }
        codec_ = static_cast<Codec>(codec);
        num_docs_ = cur.u32();
        num_terms = cur.u32();
        total_tokens_ = cur.u64();
        postings_bytes_ = cur.u64();
        if (!cur.done()) throw std::runtime_error("corrupt index: header.bin is the wrong size");
    }

    // doclens.bin
    {
        const auto buf = read_whole_file(root / disk::kDocLensFile);
        if (buf.size() != static_cast<size_t>(num_docs_) * sizeof(uint32_t)) {
            throw std::runtime_error("corrupt index: doclens.bin has the wrong size");
        }
        doc_lens_.resize(num_docs_);
        if (!buf.empty()) std::memcpy(doc_lens_.data(), buf.data(), buf.size());
    }

    // lexicon.bin
    {
        const auto buf = read_whole_file(root / disk::kLexiconFile);
        ByteCursor cur(buf, disk::kLexiconFile);
        lexicon_.reserve(num_terms);
        for (uint32_t i = 0; i < num_terms; ++i) {
            const uint32_t len = cur.u32();
            std::string term = cur.str(len);
            TermInfo info;
            info.df = cur.u32();
            info.offset = cur.u64();
            info.num_bytes = cur.u64();
            // raw lists are exactly 8 bytes per posting. a vbyte posting is two
            // numbers of 1 to 5 bytes each, so 2 to 10 bytes per posting
            const uint64_t df = info.df;
            const bool size_ok = codec_ == Codec::Raw ? info.num_bytes == df * sizeof(Posting)
                                                      : info.num_bytes >= 2 * df && info.num_bytes <= 10 * df;
            if (!size_ok || info.offset > postings_bytes_ || info.num_bytes > postings_bytes_ - info.offset) {
                throw std::runtime_error("corrupt index: bad lexicon entry for '" + term + "'");
            }
            lexicon_.emplace(std::move(term), info);
        }
        if (!cur.done()) throw std::runtime_error("corrupt index: trailing bytes in lexicon.bin");
    }

    // postings.bin stays on disk; just open it and check its size.
    const std::string postings_path = (root / disk::kPostingsFile).string();
    postings_fd_ = ::open(postings_path.c_str(), O_RDONLY);
    if (postings_fd_ < 0) {
        throw std::system_error(errno, std::generic_category(), "open " + postings_path);
    }
    struct stat st {};
    if (::fstat(postings_fd_, &st) != 0 || static_cast<uint64_t>(st.st_size) != postings_bytes_) {
        ::close(postings_fd_);
        postings_fd_ = -1;
        throw std::runtime_error("corrupt index: postings.bin size does not match header");
    }

    // map the whole file read only. this just reserves address space, nothing
    // actually gets read until a page is touched. (mmap fails on a length of 0
    // but an index with no postings has nothing to read anyway)
    if (mode_ == IoMode::Mmap && postings_bytes_ > 0) {
        void* addr = ::mmap(nullptr, static_cast<size_t>(postings_bytes_), PROT_READ, MAP_PRIVATE, postings_fd_, 0);
        if (addr == MAP_FAILED) {
            const int err = errno;
            ::close(postings_fd_);
            postings_fd_ = -1;
            throw std::system_error(err, std::generic_category(), "mmap " + postings_path);
        }
        map_ = static_cast<const char*>(addr);
    }
}

DiskIndex::~DiskIndex() {
    if (map_) ::munmap(const_cast<char*>(map_), static_cast<size_t>(postings_bytes_));
    if (postings_fd_ >= 0) ::close(postings_fd_);
}

double DiskIndex::avg_doc_len() const {
    return num_docs_ == 0 ? 0.0 : static_cast<double>(total_tokens_) / num_docs_;
}

std::string DiskIndex::stopwords_path() const {
    return (fs::path(dir_) / disk::kStopwordsFile).string();
}

bool DiskIndex::postings(const std::string& term, std::vector<Posting>& out) const {
    auto it = lexicon_.find(term);
    if (it == lexicon_.end()) return false;
    const TermInfo& info = it->second;
    bytes_read_ += info.num_bytes;

    // the lexicon check in the constructor already made sure offset +
    // num_bytes fits inside postings.bin (and so inside the mapping too)

    if (codec_ == Codec::Raw) {
        // raw lists on disk are already laid out exactly like Posting, so the
        // bytes can go straight into out without any decoding
        out.resize(info.df);
        if (mode_ == IoMode::Mmap) {
            // no system call here, the bytes are already in our address space
            if (info.num_bytes > 0) std::memcpy(out.data(), map_ + info.offset, static_cast<size_t>(info.num_bytes));
        } else {
            read_exact(out.data(), info.num_bytes, info.offset);
        }
        return true;
    }

    // vbyte: find the compressed bytes and decode them into out. with mmap we
    // can decode right out of the mapping, with pread they have to get copied
    // into a buffer first
    const uint8_t* bytes = nullptr;
    if (mode_ == IoMode::Mmap) {
        bytes = reinterpret_cast<const uint8_t*>(map_) + info.offset;
    } else {
        read_buf_.resize(static_cast<size_t>(info.num_bytes));
        read_exact(read_buf_.data(), info.num_bytes, info.offset);
        bytes = read_buf_.data();
    }
    decode_postings(bytes, static_cast<size_t>(info.num_bytes), info.df, out);
    return true;
}

void DiskIndex::read_exact(void* dst, uint64_t num_bytes, uint64_t offset) const {
    char* out = static_cast<char*>(dst);
    uint64_t done = 0;
    // pread may return fewer bytes than requested, so keep reading until the
    // whole posting list has arrived.
    while (done < num_bytes) {
        const ssize_t n = ::pread(postings_fd_, out + done, static_cast<size_t>(num_bytes - done),
                                  static_cast<off_t>(offset + done));
        if (n < 0) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::generic_category(), "pread postings.bin");
        }
        if (n == 0) throw std::runtime_error("unexpected end of postings.bin");
        done += static_cast<uint64_t>(n);
        ++read_calls_;
    }
}

}  // namespace lre
