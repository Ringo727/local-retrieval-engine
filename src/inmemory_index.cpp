#include "inmemory_index.h"

#include <algorithm>
#include <limits>
#include <stdexcept>

#include "corpus.h"
#include "util.h"

namespace lre {

void InMemoryIndex::add_document(const std::vector<std::string>& tokens) {
    if (doc_lens_.size() >= std::numeric_limits<DocId>::max()) {
        throw std::runtime_error("too many documents for 32-bit doc ids");
    }
    const DocId doc = num_docs();

    scratch_.clear();
    for (const std::string& token : tokens) {
        auto [it, inserted] = term_ids_.try_emplace(token, static_cast<uint32_t>(terms_.size()));
        if (inserted) {
            terms_.push_back(token);
            lists_.emplace_back();
        }
        scratch_.push_back(it->second);
    }

    // Sorting the term ids puts repeats of the same term next to each other,
    // so term frequencies come out of one linear pass without a per-document
    // hash map.
    std::sort(scratch_.begin(), scratch_.end());
    for (size_t i = 0; i < scratch_.size();) {
        size_t j = i;
        while (j < scratch_.size() && scratch_[j] == scratch_[i]) ++j;
        lists_[scratch_[i]].push_back(Posting{doc, static_cast<uint32_t>(j - i)});
        i = j;
    }

    doc_lens_.push_back(static_cast<uint32_t>(tokens.size()));
    total_tokens_ += tokens.size();
}

double InMemoryIndex::avg_doc_len() const {
    return doc_lens_.empty() ? 0.0 : static_cast<double>(total_tokens_) / doc_lens_.size();
}

bool InMemoryIndex::postings(const std::string& term, std::vector<Posting>& out) const {
    auto it = term_ids_.find(term);
    if (it == term_ids_.end()) return false;
    out = lists_[it->second];
    return true;
}

uint64_t InMemoryIndex::num_postings() const {
    uint64_t total = 0;
    for (const auto& list : lists_) total += list.size();
    return total;
}

InMemoryIndex build_from_line_corpus(const std::string& corpus_path, const Tokenizer& tokenizer,
                                     BuildStats* stats) {
    InMemoryIndex index;
    LineReader reader(corpus_path);
    BuildStats local;
    std::string line;
    std::vector<std::string> tokens;

    for (;;) {
        Timer t_read;
        const bool more = reader.next(line);
        local.read_seconds += t_read.seconds();
        if (!more) break;
        local.bytes_read += line.size() + 1;

        Timer t_tok;
        tokens.clear();
        tokenizer.tokenize(line, tokens);
        local.tokenize_seconds += t_tok.seconds();

        Timer t_ins;
        index.add_document(tokens);
        local.insert_seconds += t_ins.seconds();
    }

    if (stats) *stats = local;
    return index;
}

}  // namespace lre
