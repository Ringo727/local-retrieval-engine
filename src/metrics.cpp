#include "metrics.h"

#include <algorithm>
#include <cmath>
#include <functional>

namespace lre {

namespace {

int grade_of(const Judgments& judged, DocId doc) {
    auto it = judged.find(doc);
    return it == judged.end() ? 0 : std::max(it->second, 0);
}

}  // namespace

size_t num_relevant(const Judgments& judged) {
    size_t n = 0;
    for (const auto& [doc, grade] : judged) {
        (void)doc;
        if (grade > 0) ++n;
    }
    return n;
}

double average_precision(const std::vector<DocId>& ranked, const Judgments& judged) {
    const size_t total_relevant = num_relevant(judged);
    if (total_relevant == 0) return 0.0;

    size_t hits = 0;
    double sum = 0.0;
    for (size_t i = 0; i < ranked.size(); ++i) {
        if (grade_of(judged, ranked[i]) > 0) {
            ++hits;
            sum += static_cast<double>(hits) / static_cast<double>(i + 1);
        }
    }
    return sum / static_cast<double>(total_relevant);
}

double precision_at_k(const std::vector<DocId>& ranked, const Judgments& judged, size_t k) {
    if (k == 0) return 0.0;
    size_t hits = 0;
    for (size_t i = 0; i < std::min(k, ranked.size()); ++i) {
        if (grade_of(judged, ranked[i]) > 0) ++hits;
    }
    return static_cast<double>(hits) / static_cast<double>(k);
}

double ndcg_at_k(const std::vector<DocId>& ranked, const Judgments& judged, size_t k) {
    double dcg = 0.0;
    for (size_t i = 0; i < std::min(k, ranked.size()); ++i) {
        dcg += grade_of(judged, ranked[i]) / std::log2(static_cast<double>(i) + 2.0);
    }

    std::vector<int> ideal;
    for (const auto& [doc, grade] : judged) {
        (void)doc;
        if (grade > 0) ideal.push_back(grade);
    }
    std::sort(ideal.begin(), ideal.end(), std::greater<int>());
    double idcg = 0.0;
    for (size_t i = 0; i < std::min(k, ideal.size()); ++i) {
        idcg += ideal[i] / std::log2(static_cast<double>(i) + 2.0);
    }
    return idcg == 0.0 ? 0.0 : dcg / idcg;
}

}  // namespace lre
