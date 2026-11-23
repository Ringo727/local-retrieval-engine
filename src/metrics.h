#pragma once

#include <cstddef>
#include <vector>

#include "corpus.h"
#include "index.h"

namespace lre {

// Retrieval effectiveness metrics for one query. `ranked` is the system's
// ranking (best first); `judged` maps doc ids to relevance grades, where a
// grade > 0 means relevant and unjudged documents count as non-relevant.

// Mean of precision at each rank where a relevant document appears, divided
// by the total number of relevant documents (so missed ones count as 0).
double average_precision(const std::vector<DocId>& ranked, const Judgments& judged);

// Fraction of the top k that is relevant. Always divides by k, even if fewer
// than k documents were returned (trec_eval convention).
double precision_at_k(const std::vector<DocId>& ranked, const Judgments& judged, size_t k);

// nDCG@k with linear gain: DCG = sum_i grade_i / log2(i + 2), normalized by
// the DCG of the ideal ranking of the judged documents.
double ndcg_at_k(const std::vector<DocId>& ranked, const Judgments& judged, size_t k);

// Number of documents with grade > 0.
size_t num_relevant(const Judgments& judged);

}  // namespace lre
