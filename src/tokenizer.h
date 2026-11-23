#pragma once

#include <string>
#include <string_view>
#include <unordered_set>
#include <vector>

namespace lre {

// Turns raw text into index terms.
//
// The rules are deliberately simple so they are easy to reason about:
//   * ASCII letters are lowercased.
//   * A term is a maximal run of [a-z0-9]. Every other byte (punctuation,
//     whitespace, non-ASCII bytes) separates terms.
//   * Terms in the stopword list are dropped.
//
// Documents and queries must go through the same Tokenizer, which is why each
// index directory keeps its own copy of the stopword list it was built with.
class Tokenizer {
public:
    Tokenizer() = default;
    explicit Tokenizer(std::unordered_set<std::string> stopwords);

    // One stopword per line. Entries are lowercased; entries containing
    // characters other than [a-z0-9] are skipped because no term can match them.
    static Tokenizer from_stopword_file(const std::string& path);

    // Appends the terms of `text` to `out`.
    void tokenize(std::string_view text, std::vector<std::string>& out) const;
    std::vector<std::string> tokenize(std::string_view text) const;

    const std::unordered_set<std::string>& stopwords() const { return stopwords_; }

private:
    std::unordered_set<std::string> stopwords_;
};

}  // namespace lre
