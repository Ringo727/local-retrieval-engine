#include "corpus.h"

#include <algorithm>
#include <sstream>
#include <stdexcept>

namespace lre {

namespace {

void strip_cr(std::string& line) {
    if (!line.empty() && line.back() == '\r') line.pop_back();
}

}  // namespace

std::vector<CorpusChunk> split_corpus(const std::string& path, size_t n) {
    std::ifstream in(path, std::ios::binary | std::ios::ate);
    if (!in) throw std::runtime_error("cannot open corpus: " + path);
    const auto size = static_cast<uint64_t>(in.tellg());
    if (n == 0) n = 1;

    std::vector<uint64_t> starts{0};
    for (size_t i = 1; i < n; ++i) {
        // aim for an even split, but never go backwards past the last boundary
        uint64_t pos = std::max(size / n * i, starts.back());
        // a line starts at pos if the byte right before it is '\n', so scan
        // forward from pos - 1 until we pass a newline
        if (pos > 0 && pos < size) {
            in.clear();
            in.seekg(static_cast<std::streamoff>(pos - 1));
            char c = 0;
            while (in.get(c) && c != '\n') {
            }
            pos = in ? static_cast<uint64_t>(in.tellg()) : size;  // no newline left means the rest is one line
        }
        starts.push_back(std::min(pos, size));
    }

    std::vector<CorpusChunk> chunks(n);
    for (size_t i = 0; i < n; ++i) {
        chunks[i].begin = starts[i];
        chunks[i].end = i + 1 < n ? starts[i + 1] : size;
    }
    return chunks;
}

LineReader::LineReader(const std::string& path) : in_(path, std::ios::binary) {
    if (!in_) throw std::runtime_error("cannot open corpus: " + path);
}

LineReader::LineReader(const std::string& path, const CorpusChunk& chunk)
    : in_(path, std::ios::binary), pos_(chunk.begin), end_(chunk.end) {
    if (!in_) throw std::runtime_error("cannot open corpus: " + path);
    in_.seekg(static_cast<std::streamoff>(chunk.begin));
}

bool LineReader::next(std::string& line) {
    if (pos_ >= end_) return false;
    if (!std::getline(in_, line)) return false;
    pos_ += line.size() + 1;  // +1 for the '\n' that getline ate (before stripping any '\r')
    strip_cr(line);
    return true;
}

DocStore::DocStore(const std::string& path) : in_(path, std::ios::binary) {
    if (!in_) throw std::runtime_error("cannot open corpus: " + path);

    // Scan in 1 MiB chunks and record the offset of the first byte of every
    // line. This counts lines exactly the way std::getline does, so doc ids
    // here match the ids assigned while indexing.
    std::vector<char> buf(1 << 20);
    uint64_t pos = 0;
    bool at_line_start = true;
    while (in_.read(buf.data(), static_cast<std::streamsize>(buf.size())) || in_.gcount() > 0) {
        const std::streamsize n = in_.gcount();
        for (std::streamsize i = 0; i < n; ++i) {
            if (at_line_start) {
                offsets_.push_back(pos + static_cast<uint64_t>(i));
                at_line_start = false;
            }
            if (buf[static_cast<size_t>(i)] == '\n') at_line_start = true;
        }
        pos += static_cast<uint64_t>(n);
    }
    in_.clear();
}

std::string DocStore::get(DocId doc) {
    if (doc >= offsets_.size()) throw std::out_of_range("doc id out of range: " + std::to_string(doc));
    in_.clear();
    in_.seekg(static_cast<std::streamoff>(offsets_[doc]));
    std::string line;
    std::getline(in_, line);
    strip_cr(line);
    return line;
}

std::vector<std::string> read_lines(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open file: " + path);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        strip_cr(line);
        lines.push_back(line);
    }
    return lines;
}

Qrels load_qrels(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("cannot open qrels file: " + path);

    Qrels qrels;
    std::string line;
    size_t line_no = 0;
    while (std::getline(in, line)) {
        ++line_no;
        strip_cr(line);
        if (line.find_first_not_of(" \t") == std::string::npos) continue;

        std::istringstream fields(line);
        long long qid = 0;
        long long doc = 0;
        int grade = 0;
        if (!(fields >> qid >> doc >> grade) || doc < 0 || doc > UINT32_MAX) {
            throw std::runtime_error(path + ":" + std::to_string(line_no) + ": malformed qrels line");
        }
        qrels[static_cast<int>(qid)][static_cast<DocId>(doc)] = grade;
    }
    return qrels;
}

}  // namespace lre
