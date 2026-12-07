#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <unordered_map>
#include <vector>

#include "index.h"

namespace lre {

// a byte range [begin, end) of a line corpus. begin is always the start of a
// line, so a chunk holds whole lines only
struct CorpusChunk {
    uint64_t begin = 0;
    uint64_t end = 0;
};

// splits a line corpus into n chunks of about the same size, in file order.
// each boundary gets pushed forward to the start of the next line so no line
// gets cut in half. chunks can come out empty (like if the file has fewer
// lines than n), which is fine
std::vector<CorpusChunk> split_corpus(const std::string& path, size_t n);

// Streams a "line corpus": one document per line, and a document's id is its
// 0-based line number. Lines are read one at a time, so the raw corpus never
// has to fit in memory.
class LineReader {
public:
    explicit LineReader(const std::string& path);
    // only reads the lines inside chunk
    LineReader(const std::string& path, const CorpusChunk& chunk);

    // reads the next line into `line` (without the trailing "\n" or "\r\n").
    // returns false at the end of the file or the end of the chunk
    bool next(std::string& line);

private:
    std::ifstream in_;
    uint64_t pos_ = 0;           // byte offset of the next line
    uint64_t end_ = UINT64_MAX;  // stop once pos_ gets here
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
