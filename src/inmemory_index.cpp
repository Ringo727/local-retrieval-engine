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

InMemoryIndex InMemoryIndex::merge(std::vector<InMemoryIndex> parts) {
    // one part is already the whole index, no point copying it
    if (parts.size() == 1) return std::move(parts[0]);

    InMemoryIndex out;
    uint64_t total_docs = 0;
    for (const auto& part : parts) total_docs += part.num_docs();
    if (total_docs > std::numeric_limits<DocId>::max()) {
        throw std::runtime_error("too many documents for 32-bit doc ids");
    }

    // pass 1: give every term its id in the merged index and add up how long
    // its merged list will be. going through the parts in order hands out ids
    // in the same first seen order a single threaded build would
    std::vector<std::vector<uint32_t>> merged_id(parts.size());  // [part][term id in part] -> merged term id
    std::vector<uint64_t> merged_len;
    for (size_t k = 0; k < parts.size(); ++k) {
        const InMemoryIndex& part = parts[k];
        merged_id[k].reserve(part.terms_.size());
        for (uint32_t t = 0; t < part.terms_.size(); ++t) {
            auto [it, inserted] = out.term_ids_.try_emplace(part.terms_[t], static_cast<uint32_t>(out.terms_.size()));
            if (inserted) {
                out.terms_.push_back(part.terms_[t]);
                merged_len.push_back(0);
            }
            merged_id[k].push_back(it->second);
            merged_len[it->second] += part.lists_[t].size();
        }
    }

    // pass 2: copy the postings over with their doc ids shifted. each part
    // comes after all the docs of the parts before it, so appending in part
    // order keeps every list sorted by doc id
    out.lists_.resize(out.terms_.size());
    for (size_t k = 0; k < parts.size(); ++k) {
        InMemoryIndex& part = parts[k];
        const DocId base = out.num_docs();
        for (uint32_t t = 0; t < part.lists_.size(); ++t) {
            std::vector<Posting>& dst = out.lists_[merged_id[k][t]];
            // reserve the full final size the first time a list gets touched
            // so it only ever gets allocated once
            if (dst.capacity() == 0) dst.reserve(merged_len[merged_id[k][t]]);
            for (const Posting& p : part.lists_[t]) dst.push_back(Posting{base + p.doc, p.tf});
        }
        out.doc_lens_.insert(out.doc_lens_.end(), part.doc_lens_.begin(), part.doc_lens_.end());
        out.total_tokens_ += part.total_tokens_;
        part = InMemoryIndex();  // done with this part, give its memory back
    }
    return out;
}

namespace {

InMemoryIndex build_from_reader(LineReader& reader, const Tokenizer& tokenizer, BuildStats* stats) {
    InMemoryIndex index;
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

}  // namespace

InMemoryIndex build_from_line_corpus(const std::string& corpus_path, const Tokenizer& tokenizer,
                                     BuildStats* stats) {
    LineReader reader(corpus_path);
    return build_from_reader(reader, tokenizer, stats);
}

InMemoryIndex build_from_chunk(const std::string& corpus_path, const CorpusChunk& chunk, const Tokenizer& tokenizer,
                               BuildStats* stats) {
    LineReader reader(corpus_path, chunk);
    return build_from_reader(reader, tokenizer, stats);
}

}  // namespace lre
