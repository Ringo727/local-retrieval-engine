#pragma once

#include <cstddef>
#include <string>
#include <string_view>
#include <vector>

#include "index.h"
#include "tokenizer.h"

namespace lre {

struct Bm25Params {
    double k1 = 1.2;
    double b = 0.75;
};

struct SearchResult {
    DocId doc;
    double score;
};

// idf(t) = ln(1 + (N - df + 0.5) / (df + 0.5)). Always > 0.
double bm25_idf(uint32_t num_docs, uint32_t df);

// tf * (k1 + 1) / (tf + k1 * (1 - b + b * doc_len / avg_doc_len))
double bm25_tf_weight(uint32_t tf, uint32_t doc_len, double avg_doc_len, const Bm25Params& params);

// Term-at-a-time BM25 ranking over any Index.
//
// For each query term it fetches the posting list and adds that term's score
// contribution into a per-document accumulator, then selects the top k.
// Ties are broken by smaller doc id, so results are fully deterministic.
//
// Not thread-safe: it reuses its buffers between queries to avoid allocating
// per query. Use one searcher per thread.
class Bm25Searcher {
public:
    Bm25Searcher(const Index& index, const Tokenizer& tokenizer, Bm25Params params = {});

    std::vector<SearchResult> search(std::string_view query, size_t k);

    const Bm25Params& params() const { return params_; }

private:
    const Index& index_;
    const Tokenizer& tokenizer_;
    Bm25Params params_;

    std::vector<double> acc_;          // score accumulator, one slot per document
    std::vector<DocId> touched_;       // documents with a nonzero accumulator
    std::vector<Posting> postings_;    // reused posting list buffer
    std::vector<std::string> terms_;   // reused query term buffer
};

}  // namespace lre
