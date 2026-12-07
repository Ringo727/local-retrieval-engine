#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "codec.h"
#include "index.h"

namespace lre {

// how posting lists get read out of postings.bin when a query comes in
enum class IoMode {
    // one pread() call per posting list, which copies it from the os page
    // cache into our buffer
    Pread,
    // map all of postings.bin into memory once when the index opens. reading a
    // list is then just a memcpy out of the mapping. the first time a page gets
    // touched it page faults and the kernel pulls it in from the page cache
    // (or from disk if it isn't cached yet)
    Mmap,
};

// "pread" or "mmap", throws for anything else
IoMode parse_io_mode(const std::string& name);
const char* io_mode_name(IoMode mode);

// an index stored on disk (see disk_format.h)
//
// opening it loads the header, doc lengths, and lexicon into memory. posting
// lists stay on disk and get fetched per query using the term's (offset,
// length) from the lexicon, either with pread or through mmap (see IoMode).
// both modes give back the exact same postings, only how the bytes get from
// the file to us is different. if the index was built with --codec vbyte the
// lists get decoded on the way out, so callers always see plain postings
//
// not safe to use from multiple threads at once (the i/o counters and the
// read buffer are shared). open one per thread if that's ever needed
class DiskIndex : public Index {
public:
    // Throws std::runtime_error if the directory is missing files or is corrupt.
    explicit DiskIndex(const std::string& dir, IoMode mode = IoMode::Pread);
    ~DiskIndex() override;

    DiskIndex(const DiskIndex&) = delete;
    DiskIndex& operator=(const DiskIndex&) = delete;

    uint32_t num_docs() const override { return num_docs_; }
    double avg_doc_len() const override;
    const std::vector<uint32_t>& doc_lens() const override { return doc_lens_; }
    bool postings(const std::string& term, std::vector<Posting>& out) const override;

    const std::string& dir() const { return dir_; }
    IoMode io_mode() const { return mode_; }
    Codec codec() const { return codec_; }
    size_t num_terms() const { return lexicon_.size(); }
    uint64_t total_tokens() const { return total_tokens_; }
    uint64_t postings_bytes() const { return postings_bytes_; }

    // Path of the stopword list stored with this index.
    std::string stopwords_path() const;

    // i/o counters for postings.bin since open (or the last reset).
    // bytes_read counts posting bytes fetched in either mode (compressed bytes
    // for vbyte). read_calls only counts pread calls so it just stays 0 in mmap mode
    uint64_t bytes_read() const { return bytes_read_; }
    uint64_t read_calls() const { return read_calls_; }
    void reset_io_stats() const {
        bytes_read_ = 0;
        read_calls_ = 0;
    }

private:
    struct TermInfo {
        uint32_t df;
        uint64_t offset;
        uint64_t num_bytes;
    };

    // pread exactly num_bytes starting at offset in postings.bin into dst
    void read_exact(void* dst, uint64_t num_bytes, uint64_t offset) const;

    std::string dir_;
    IoMode mode_;
    Codec codec_ = Codec::Raw;
    uint32_t num_docs_ = 0;
    uint64_t total_tokens_ = 0;
    uint64_t postings_bytes_ = 0;
    std::vector<uint32_t> doc_lens_;
    std::unordered_map<std::string, TermInfo> lexicon_;
    int postings_fd_ = -1;
    const char* map_ = nullptr;  // start of the mapped postings.bin, only used in mmap mode

    mutable uint64_t bytes_read_ = 0;
    mutable uint64_t read_calls_ = 0;
    mutable std::vector<uint8_t> read_buf_;  // compressed bytes from pread before decoding (vbyte only)
};

}  // namespace lre
