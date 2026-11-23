#include "tokenizer.h"

#include <fstream>
#include <stdexcept>
#include <utility>

namespace lre {

namespace {

// Returns the lowercase form of `c` if it belongs inside a term, or 0 if it
// separates terms.
inline char term_char(unsigned char c) {
    if (c >= 'a' && c <= 'z') return static_cast<char>(c);
    if (c >= '0' && c <= '9') return static_cast<char>(c);
    if (c >= 'A' && c <= 'Z') return static_cast<char>(c - 'A' + 'a');
    return 0;
}

}  // namespace

Tokenizer::Tokenizer(std::unordered_set<std::string> stopwords)
    : stopwords_(std::move(stopwords)) {}

Tokenizer Tokenizer::from_stopword_file(const std::string& path) {
    std::ifstream in(path);
    if (!in) throw std::runtime_error("cannot open stopword file: " + path);

    std::unordered_set<std::string> words;
    std::string line;
    while (std::getline(in, line)) {
        std::string word;
        bool valid = true;
        for (char ch : line) {
            if (ch == ' ' || ch == '\t' || ch == '\r') continue;
            char t = term_char(static_cast<unsigned char>(ch));
            if (t == 0) {
                valid = false;
                break;
            }
            word.push_back(t);
        }
        if (valid && !word.empty()) words.insert(std::move(word));
    }
    return Tokenizer(std::move(words));
}

void Tokenizer::tokenize(std::string_view text, std::vector<std::string>& out) const {
    std::string current;
    auto flush = [&]() {
        if (current.empty()) return;
        if (stopwords_.find(current) == stopwords_.end()) out.push_back(current);
        current.clear();
    };

    for (char ch : text) {
        char t = term_char(static_cast<unsigned char>(ch));
        if (t != 0) {
            current.push_back(t);
        } else {
            flush();
        }
    }
    flush();
}

std::vector<std::string> Tokenizer::tokenize(std::string_view text) const {
    std::vector<std::string> out;
    tokenize(text, out);
    return out;
}

}  // namespace lre
