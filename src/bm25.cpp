#include "bm25.h"

#include <algorithm>
#include <cmath>

namespace lre {

double bm25_idf(uint32_t num_docs, uint32_t df) {
    const double n = static_cast<double>(num_docs);
    const double d = static_cast<double>(df);
    return std::log(1.0 + (n - d + 0.5) / (d + 0.5));
}

double bm25_tf_weight(uint32_t tf, uint32_t doc_len, double avg_doc_len, const Bm25Params& params) {
    const double length_ratio = avg_doc_len > 0.0 ? static_cast<double>(doc_len) / avg_doc_len : 1.0;
    const double norm = params.k1 * (1.0 - params.b + params.b * length_ratio);
    const double f = static_cast<double>(tf);
    return f * (params.k1 + 1.0) / (f + norm);
}

Bm25Searcher::Bm25Searcher(const Index& index, const Tokenizer& tokenizer, Bm25Params params)
    : index_(index), tokenizer_(tokenizer), params_(params) {}

std::vector<SearchResult> Bm25Searcher::search(std::string_view query, size_t k) {
    terms_.clear();
    tokenizer_.tokenize(query, terms_);

    // Sorting puts repeated query terms next to each other (each distinct term
    // is scored once, weighted by how often it appears in the query) and fixes
    // the order terms are processed in. A fixed order makes the floating-point
    // sums bit-for-bit identical across index back ends, which the tests rely on.
    std::sort(terms_.begin(), terms_.end());

    const uint32_t num_docs = index_.num_docs();
    if (acc_.size() != num_docs) acc_.assign(num_docs, 0.0);
    const std::vector<uint32_t>& doc_lens = index_.doc_lens();
    const double avg_doc_len = index_.avg_doc_len();

    for (size_t i = 0; i < terms_.size();) {
        size_t j = i;
        while (j < terms_.size() && terms_[j] == terms_[i]) ++j;
        const double query_tf = static_cast<double>(j - i);

        if (index_.postings(terms_[i], postings_) && !postings_.empty()) {
            const double idf = bm25_idf(num_docs, static_cast<uint32_t>(postings_.size()));
            for (const Posting& p : postings_) {
                // Every contribution is > 0 (idf > 0, tf >= 1), so an
                // accumulator of exactly 0 means "not seen yet".
                if (acc_[p.doc] == 0.0) touched_.push_back(p.doc);
                acc_[p.doc] += query_tf * idf * bm25_tf_weight(p.tf, doc_lens[p.doc], avg_doc_len, params_);
            }
        }
        i = j;
    }

    std::vector<SearchResult> results;
    results.reserve(touched_.size());
    for (DocId doc : touched_) {
        results.push_back({doc, acc_[doc]});
        acc_[doc] = 0.0;  // reset for the next query
    }
    touched_.clear();

    auto better = [](const SearchResult& a, const SearchResult& b) {
        if (a.score != b.score) return a.score > b.score;
        return a.doc < b.doc;
    };
    if (results.size() > k) {
        std::partial_sort(results.begin(), results.begin() + static_cast<std::ptrdiff_t>(k), results.end(), better);
        results.resize(k);
    } else {
        std::sort(results.begin(), results.end(), better);
    }
    return results;
}

}  // namespace lre
