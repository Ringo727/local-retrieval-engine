#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "index.h"

namespace lre {

// Streams a "line corpus": one document per line, and a document's id is its
// 0-based line number. Lines are read one at a time, so the raw corpus never
// has to fit in memory.
class LineReader {
public:
    explicit LineReader(const std::string& path);

    // Reads the next line into `line` (without the trailing "\n" or "\r\n").
    // Returns false at end of file.
    bool next(std::string& line);

private:
    std::ifstream in_;
};

// Random access to the documents of a line corpus, used to show result
// snippets. Opening it scans the file once to record where each line starts.
class DocStore {
public:
    explicit DocStore(const std::string& path);

    size_t size() const { return offsets_.size(); }
    std::string get(DocId doc);

private:
    std::ifstream in_;
    std::vector<uint64_t> offsets_;
};

// Reads every line of a small text file (e.g. a query file, one query per line).
std::vector<std::string> read_lines(const std::string& path);

// Relevance judgments: qrels[query_id][doc_id] = grade. A grade > 0 means relevant.
using Judgments = std::unordered_map<DocId, int>;
using Qrels = std::unordered_map<int, Judgments>;

// Parses a qrels file with lines of the form "query_id doc_id grade".
Qrels load_qrels(const std::string& path);

}  // namespace lre
