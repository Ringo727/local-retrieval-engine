#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

#include "corpus.h"
#include "index.h"
#include "tokenizer.h"

namespace lre {

// An inverted index held entirely in RAM. This is what the index builder
// produces before writing to disk, and it doubles as a reference
// implementation in tests: every other back end must return exactly the same
// postings as this one.
//
// Documents are added in doc-id order, so every posting list stays sorted by
// doc id without a separate sort step.
class InMemoryIndex : public Index {
public:
    // Adds the next document. Its doc id is the value of num_docs() before the call.
    void add_document(const std::vector<std::string>& tokens);

    uint32_t num_docs() const override { return static_cast<uint32_t>(doc_lens_.size()); }
    double avg_doc_len() const override;
    const std::vector<uint32_t>& doc_lens() const override { return doc_lens_; }
    bool postings(const std::string& term, std::vector<Posting>& out) const override;

    size_t num_terms() const { return terms_.size(); }
    uint64_t num_postings() const;
    uint64_t total_tokens() const { return total_tokens_; }

    // Terms and posting lists, both indexed by term id (the order in which
    // terms were first seen). Used by the index writer.
    const std::vector<std::string>& terms() const { return terms_; }
    const std::vector<Posting>& list(uint32_t term_id) const { return lists_[term_id]; }

    // glues together indexes built from consecutive chunks of one corpus
    // (parts[0] is the first chunk, then parts[1], ...). each part's doc ids
    // start at 0, so they get shifted up by however many docs came before it.
    // the result is exactly what one index over the whole corpus would be.
    // parts get freed as they're merged to keep peak memory down
    static InMemoryIndex merge(std::vector<InMemoryIndex> parts);

private:
    std::unordered_map<std::string, uint32_t> term_ids_;
    std::vector<std::string> terms_;
    std::vector<std::vector<Posting>> lists_;
    std::vector<uint32_t> doc_lens_;
    uint64_t total_tokens_ = 0;
    std::vector<uint32_t> scratch_;  // term ids of the document being added
};

// Where the time went while building an index (seconds).
struct BuildStats {
    uint64_t bytes_read = 0;
    double read_seconds = 0;
    double tokenize_seconds = 0;
    double insert_seconds = 0;
};

// Streams a line corpus and indexes each line as one document
// (single-threaded baseline).
InMemoryIndex build_from_line_corpus(const std::string& corpus_path, const Tokenizer& tokenizer,
                                     BuildStats* stats = nullptr);

// same thing but only for the lines in one chunk. doc ids start at 0 at the
// first line of the chunk (merge fixes them up later)
InMemoryIndex build_from_chunk(const std::string& corpus_path, const CorpusChunk& chunk, const Tokenizer& tokenizer,
                               BuildStats* stats = nullptr);

}  // namespace lre
