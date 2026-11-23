#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "index.h"

namespace lre {

// An index stored on disk (see disk_format.h).
//
// Opening it loads the header, document lengths, and lexicon into memory.
// Posting lists stay on disk and are fetched per query with pread(2), using
// the lexicon's (offset, length) for the term. This is the "explicit I/O"
// baseline that later back ends (mmap, compressed postings) are compared
// against.
class DiskIndex : public Index {
public:
    // Throws std::runtime_error if the directory is missing files or is corrupt.
    explicit DiskIndex(const std::string& dir);
    ~DiskIndex() override;

    DiskIndex(const DiskIndex&) = delete;
    DiskIndex& operator=(const DiskIndex&) = delete;

    uint32_t num_docs() const override { return num_docs_; }
    double avg_doc_len() const override;
    const std::vector<uint32_t>& doc_lens() const override { return doc_lens_; }
    bool postings(const std::string& term, std::vector<Posting>& out) const override;

    const std::string& dir() const { return dir_; }
    size_t num_terms() const { return lexicon_.size(); }
    uint64_t total_tokens() const { return total_tokens_; }
    uint64_t postings_bytes() const { return postings_bytes_; }

    // Path of the stopword list stored with this index.
    std::string stopwords_path() const;

    // I/O counters for postings.bin since open (or the last reset).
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

    std::string dir_;
    uint32_t num_docs_ = 0;
    uint64_t total_tokens_ = 0;
    uint64_t postings_bytes_ = 0;
    std::vector<uint32_t> doc_lens_;
    std::unordered_map<std::string, TermInfo> lexicon_;
    int postings_fd_ = -1;

    mutable uint64_t bytes_read_ = 0;
    mutable uint64_t read_calls_ = 0;
};

}  // namespace lre
