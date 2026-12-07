#include "index_writer.h"

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <stdexcept>
#include <vector>

#include "disk_format.h"

namespace fs = std::filesystem;

namespace lre {

namespace {

// Sequential binary writer that tracks how many bytes it has written.
class BinaryWriter {
public:
    explicit BinaryWriter(const fs::path& path) : path_(path), out_(path, std::ios::binary | std::ios::trunc) {
        if (!out_) throw std::runtime_error("cannot create " + path.string());
    }

    void bytes(const void* data, size_t n) {
        out_.write(static_cast<const char*>(data), static_cast<std::streamsize>(n));
        written_ += n;
    }
    void u32(uint32_t v) { bytes(&v, sizeof(v)); }
    void u64(uint64_t v) { bytes(&v, sizeof(v)); }

    uint64_t written() const { return written_; }

    void close() {
        out_.flush();
        if (!out_) throw std::runtime_error("write failed: " + path_.string());
        out_.close();
    }

private:
    fs::path path_;
    std::ofstream out_;
    uint64_t written_ = 0;
};

}  // namespace

void write_index(const InMemoryIndex& index, const Tokenizer& tokenizer, const std::string& dir, Codec codec) {
    fs::create_directories(dir);
    const fs::path root(dir);

    // Remove any old header first: if this write is interrupted, the directory
    // must not look like a complete index.
    std::error_code ec;
    fs::remove(root / disk::kHeaderFile, ec);

    // Lay terms out in sorted order so the files are deterministic (the same
    // corpus always produces byte-identical files).
    const auto& terms = index.terms();
    std::vector<uint32_t> order(terms.size());
    std::iota(order.begin(), order.end(), 0);
    std::sort(order.begin(), order.end(), [&](uint32_t a, uint32_t b) { return terms[a] < terms[b]; });

    struct Entry {
        uint64_t offset;
        uint64_t num_bytes;
    };
    std::vector<Entry> entries(terms.size());
    uint64_t postings_bytes = 0;

    {
        BinaryWriter postings(root / disk::kPostingsFile);
        std::vector<uint8_t> encoded;  // reused for every list so it only allocates a few times
        for (uint32_t id : order) {
            const auto& list = index.list(id);
            const uint64_t offset = postings.written();
            if (codec == Codec::Vbyte) {
                encoded.clear();
                encode_postings(list, encoded);
                postings.bytes(encoded.data(), encoded.size());
            } else {
                postings.bytes(list.data(), list.size() * sizeof(Posting));
            }
            entries[id] = {offset, postings.written() - offset};
        }
        postings_bytes = postings.written();
        postings.close();
    }

    {
        BinaryWriter lexicon(root / disk::kLexiconFile);
        for (uint32_t id : order) {
            const std::string& term = terms[id];
            lexicon.u32(static_cast<uint32_t>(term.size()));
            lexicon.bytes(term.data(), term.size());
            lexicon.u32(static_cast<uint32_t>(index.list(id).size()));
            lexicon.u64(entries[id].offset);
            lexicon.u64(entries[id].num_bytes);
        }
        lexicon.close();
    }

    {
        BinaryWriter doclens(root / disk::kDocLensFile);
        const auto& lens = index.doc_lens();
        doclens.bytes(lens.data(), lens.size() * sizeof(uint32_t));
        doclens.close();
    }

    {
        std::vector<std::string> words(tokenizer.stopwords().begin(), tokenizer.stopwords().end());
        std::sort(words.begin(), words.end());
        std::ofstream out(root / disk::kStopwordsFile, std::ios::trunc);
        for (const auto& w : words) out << w << '\n';
        if (!out) throw std::runtime_error("cannot write stopwords file in " + dir);
    }

    {
        BinaryWriter header(root / disk::kHeaderFile);
        header.bytes(disk::kMagic, sizeof(disk::kMagic));
        header.u32(disk::kVersion);
        header.u32(static_cast<uint32_t>(codec));
        header.u32(index.num_docs());
        header.u32(static_cast<uint32_t>(terms.size()));
        header.u64(index.total_tokens());
        header.u64(postings_bytes);
        header.close();
    }
}

}  // namespace lre
