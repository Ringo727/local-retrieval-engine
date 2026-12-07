// Unit and integration tests. Run from the repository root with `make test`.
//
// The most important test is `disk_matches_memory_on_cranfield`: it enforces
// the project's core rule that a storage back end may change speed, but never
// results. Every query must return the same documents with bit-identical
// scores from the on-disk index as from the in-memory reference index
// (checked for both pread and mmap)

#include <unistd.h>

#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "bm25.h"
#include "codec.h"
#include "corpus.h"
#include "disk_index.h"
#include "index_writer.h"
#include "inmemory_index.h"
#include "metrics.h"
#include "parallel_build.h"
#include "tokenizer.h"

namespace fs = std::filesystem;
using namespace lre;

namespace {

int g_checks = 0;
int g_failures = 0;

#define CHECK(cond)                                                                       \
    do {                                                                                  \
        ++g_checks;                                                                       \
        if (!(cond)) {                                                                    \
            ++g_failures;                                                                 \
            std::cerr << "  " << __FILE__ << ":" << __LINE__ << ": CHECK failed: " #cond "\n"; \
        }                                                                                 \
    } while (0)

#define CHECK_NEAR(a, b, eps) CHECK(std::fabs((a) - (b)) < (eps))

// A fresh scratch directory under the system temp dir, removed on destruction.
struct TempDir {
    fs::path path;
    explicit TempDir(const std::string& name)
        : path(fs::temp_directory_path() / ("lre_test_" + std::to_string(::getpid()) + "_" + name)) {
        fs::remove_all(path);
        fs::create_directories(path);
    }
    ~TempDir() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
};

InMemoryIndex build_from_strings(const std::vector<std::string>& docs, const Tokenizer& tok) {
    InMemoryIndex index;
    for (const auto& d : docs) index.add_document(tok.tokenize(d));
    return index;
}

// ---------------------------------------------------------------------------

void tokenizer_rules() {
    Tokenizer tok({"the", "of"});
    const auto terms = tok.tokenize("The Shape of 3D-Models, re-entry!");
    CHECK((terms == std::vector<std::string>{"shape", "3d", "models", "re", "entry"}));

    // Non-ASCII bytes are separators (a known limitation of the simple rules).
    CHECK((tok.tokenize("caf\xc3\xa9 au lait") == std::vector<std::string>{"caf", "au", "lait"}));
    CHECK(tok.tokenize("").empty());
    CHECK(tok.tokenize("  ... the of !!").empty());
}

void stopword_file_loading() {
    TempDir dir("stopwords");
    const auto path = (dir.path / "stop.txt").string();
    std::ofstream(path) << "The\r\nof\n.\ndoesn't\n  and \n";
    const Tokenizer tok = Tokenizer::from_stopword_file(path);
    CHECK(tok.stopwords().count("the") == 1);
    CHECK(tok.stopwords().count("of") == 1);
    CHECK(tok.stopwords().count("and") == 1);
    CHECK(tok.stopwords().size() == 3);  // "." and "doesn't" can never match a term
}

void inmemory_index_postings() {
    const Tokenizer tok;
    const auto index = build_from_strings({"a b a", "", "b c"}, tok);

    CHECK(index.num_docs() == 3);
    CHECK((index.doc_lens() == std::vector<uint32_t>{3, 0, 2}));
    CHECK_NEAR(index.avg_doc_len(), 5.0 / 3.0, 1e-12);
    CHECK(index.num_terms() == 3);
    CHECK(index.num_postings() == 4);

    std::vector<Posting> p;
    CHECK(index.postings("a", p));
    CHECK((p == std::vector<Posting>{{0, 2}}));
    CHECK(index.postings("b", p));
    CHECK((p == std::vector<Posting>{{0, 1}, {2, 1}}));
    CHECK(index.postings("c", p));
    CHECK((p == std::vector<Posting>{{2, 1}}));
    CHECK(!index.postings("zzz", p));
}

void split_corpus_on_line_boundaries() {
    TempDir dir("split");
    // blank line, a \r\n line, and no newline at the very end
    const std::vector<std::pair<std::string, std::string>> files{
        {"tricky.txt", "a b\n\nc d\r\nee ff gg\nlast line has no newline"},
        {"normal.txt", "one\ntwo\nthree\n"},
        {"empty.txt", ""},
    };
    for (const auto& [name, contents] : files) {
        const std::string path = (dir.path / name).string();
        std::ofstream(path, std::ios::binary) << contents;

        std::vector<std::string> expected;
        LineReader whole(path);
        for (std::string line; whole.next(line);) expected.push_back(line);

        for (size_t n = 1; n <= 12; ++n) {
            const auto chunks = split_corpus(path, n);
            CHECK(chunks.size() == n);
            CHECK(chunks.front().begin == 0);
            CHECK(chunks.back().end == contents.size());
            std::vector<std::string> got;
            for (size_t i = 0; i < chunks.size(); ++i) {
                if (i > 0) CHECK(chunks[i].begin == chunks[i - 1].end);  // no gaps, no overlap
                const uint64_t b = chunks[i].begin;
                CHECK(b == 0 || b == contents.size() || contents[b - 1] == '\n');  // starts at a line
                LineReader reader(path, chunks[i]);
                for (std::string line; reader.next(line);) got.push_back(line);
            }
            CHECK(got == expected);  // every line shows up exactly once, in order
        }
    }
}

void merge_shifts_doc_ids() {
    const Tokenizer tok;
    std::vector<InMemoryIndex> parts;
    parts.push_back(build_from_strings({"x y", "y"}, tok));
    parts.push_back(build_from_strings({}, tok));  // an empty chunk in the middle
    parts.push_back(build_from_strings({"y z z"}, tok));
    const InMemoryIndex merged = InMemoryIndex::merge(std::move(parts));

    CHECK(merged.num_docs() == 3);
    CHECK((merged.doc_lens() == std::vector<uint32_t>{2, 1, 3}));
    CHECK(merged.total_tokens() == 6);
    CHECK((merged.terms() == std::vector<std::string>{"x", "y", "z"}));
    std::vector<Posting> p;
    CHECK(merged.postings("y", p));
    CHECK((p == std::vector<Posting>{{0, 1}, {1, 1}, {2, 1}}));
    CHECK(merged.postings("z", p));
    CHECK((p == std::vector<Posting>{{2, 2}}));

    CHECK(InMemoryIndex::merge({}).num_docs() == 0);
}

void chunked_build_matches_single_build_on_cranfield() {
    const std::string corpus = "data/cranfield/cranfield.dat";
    if (!fs::exists(corpus)) {
        std::cout << "  (skipped: Cranfield data not found; run from the repository root)\n";
        return;
    }
    const Tokenizer tok = Tokenizer::from_stopword_file("data/stopwords.txt");
    const InMemoryIndex single = build_from_line_corpus(corpus, tok);

    for (size_t n : {1, 2, 3, 8, 50}) {
        std::vector<InMemoryIndex> parts;
        for (const CorpusChunk& chunk : split_corpus(corpus, n)) parts.push_back(build_from_chunk(corpus, chunk, tok));
        const InMemoryIndex merged = InMemoryIndex::merge(std::move(parts));

        CHECK(merged.num_docs() == single.num_docs());
        CHECK(merged.doc_lens() == single.doc_lens());
        CHECK(merged.total_tokens() == single.total_tokens());
        CHECK(merged.terms() == single.terms());  // even the term id order matches
        size_t different_lists = 0;
        for (uint32_t t = 0; t < single.terms().size() && merged.terms() == single.terms(); ++t) {
            if (!(merged.list(t) == single.list(t))) ++different_lists;
        }
        CHECK(different_lists == 0);
    }
}

std::string read_file(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
}

void parallel_build_writes_identical_files() {
    const std::string corpus = "data/cranfield/cranfield.dat";
    if (!fs::exists(corpus)) {
        std::cout << "  (skipped: Cranfield data not found; run from the repository root)\n";
        return;
    }
    const Tokenizer tok = Tokenizer::from_stopword_file("data/stopwords.txt");
    const InMemoryIndex single = build_from_line_corpus(corpus, tok);
    const std::vector<std::string> files{"header.bin", "doclens.bin", "lexicon.bin", "postings.bin", "stopwords.txt"};

    for (Codec codec : {Codec::Raw, Codec::Vbyte}) {
        TempDir expected_dir(std::string("parallel_expected_") + codec_name(codec));
        write_index(single, tok, expected_dir.path.string(), codec);

        for (size_t threads : {1, 2, 3, 4, 7}) {
            ParallelBuildStats stats;
            const InMemoryIndex built = build_parallel(corpus, tok, threads, &stats);
            CHECK(stats.threads == threads);
            CHECK(stats.thread_seconds.size() == threads);

            TempDir dir("parallel_" + std::to_string(threads));
            write_index(built, tok, dir.path.string(), codec);
            // the whole point: more threads, same bytes on disk
            for (const auto& f : files) CHECK(read_file(dir.path / f) == read_file(expected_dir.path / f));
        }
    }

    // a missing corpus should throw like normal, not crash in a thread
    bool threw = false;
    try {
        build_parallel("data/does-not-exist.dat", tok, 4);
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void bm25_scores_match_formula() {
    const Tokenizer tok;
    const auto index = build_from_strings({"a b a", "", "b c"}, tok);
    Bm25Searcher searcher(index, tok, Bm25Params{1.2, 0.75});

    // Expected scores computed independently from the textbook formula.
    const double N = 3, avgdl = 5.0 / 3.0, k1 = 1.2, b = 0.75;
    auto idf = [&](double df) { return std::log(1 + (N - df + 0.5) / (df + 0.5)); };
    auto w = [&](double tf, double dl) { return tf * (k1 + 1) / (tf + k1 * (1 - b + b * dl / avgdl)); };
    const double doc0 = idf(1) * w(2, 3) + idf(2) * w(1, 3);
    const double doc2 = idf(2) * w(1, 2);

    const auto results = searcher.search("a b", 10);
    CHECK(results.size() == 2);  // the empty doc 1 matches nothing
    CHECK(results.size() == 2 && results[0].doc == 0 && results[1].doc == 2);
    if (results.size() == 2) {
        CHECK_NEAR(results[0].score, doc0, 1e-12);
        CHECK_NEAR(results[1].score, doc2, 1e-12);
    }

    // A repeated query term counts twice.
    const auto twice = searcher.search("c c", 10);
    CHECK(twice.size() == 1 && twice[0].doc == 2);
    if (twice.size() == 1) CHECK_NEAR(twice[0].score, 2 * idf(1) * w(1, 2), 1e-12);

    // k smaller than the number of matches, unknown terms, empty query.
    CHECK(searcher.search("a b", 1).size() == 1);
    CHECK(searcher.search("nothing here", 10).empty());
    CHECK(searcher.search("", 10).empty());
}

void bm25_ties_break_by_doc_id() {
    const Tokenizer tok;
    const auto index = build_from_strings({"x y", "x y", "x y"}, tok);
    Bm25Searcher searcher(index, tok);
    const auto results = searcher.search("x", 10);
    CHECK(results.size() == 3);
    CHECK(results.size() == 3 && results[0].doc == 0 && results[1].doc == 1 && results[2].doc == 2);
}

void disk_roundtrip_small() {
    const Tokenizer tok({"the"});
    const auto mem = build_from_strings({"the cat sat", "the dog", "", "cat cat dog bird"}, tok);

    for (Codec codec : {Codec::Raw, Codec::Vbyte}) {
        TempDir dir(std::string("roundtrip_") + codec_name(codec));
        write_index(mem, tok, dir.path.string(), codec);

        for (IoMode mode : {IoMode::Pread, IoMode::Mmap}) {
            const DiskIndex disk(dir.path.string(), mode);
            CHECK(disk.io_mode() == mode);
            CHECK(disk.codec() == codec);
            CHECK(disk.num_docs() == mem.num_docs());
            CHECK(disk.num_terms() == mem.num_terms());
            CHECK(disk.doc_lens() == mem.doc_lens());
            CHECK(disk.avg_doc_len() == mem.avg_doc_len());

            std::vector<Posting> a, b;
            for (const auto& term : mem.terms()) {
                CHECK(mem.postings(term, a));
                CHECK(disk.postings(term, b));
                CHECK(a == b);
            }
            CHECK(!disk.postings("the", b));  // stopword was never indexed
            CHECK(disk.bytes_read() == disk.postings_bytes());  // every list got read exactly once
            CHECK((disk.read_calls() == 0) == (mode == IoMode::Mmap));  // mmap never calls pread

            const Tokenizer disk_tok = Tokenizer::from_stopword_file(disk.stopwords_path());
            CHECK(disk_tok.stopwords() == tok.stopwords());
        }
    }
}

void codec_names() {
    CHECK(parse_codec("raw") == Codec::Raw);
    CHECK(parse_codec("vbyte") == Codec::Vbyte);
    CHECK(std::string(codec_name(Codec::Vbyte)) == "vbyte");
    bool threw = false;
    try {
        parse_codec("gzip");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void io_mode_names() {
    CHECK(parse_io_mode("pread") == IoMode::Pread);
    CHECK(parse_io_mode("mmap") == IoMode::Mmap);
    CHECK(std::string(io_mode_name(parse_io_mode("mmap"))) == "mmap");
    bool threw = false;
    try {
        parse_io_mode("MMAP");
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);
}

void disk_detects_corruption() {
    TempDir dir("corrupt");
    const Tokenizer tok;
    write_index(build_from_strings({"alpha beta", "beta gamma"}, tok), tok, dir.path.string());

    // Truncate postings.bin by one byte; opening must fail loudly.
    const auto postings = dir.path / "postings.bin";
    fs::resize_file(postings, fs::file_size(postings) - 1);
    bool threw = false;
    try {
        DiskIndex disk(dir.path.string());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    threw = false;
    try {
        DiskIndex disk((dir.path / "does-not-exist").string());
    } catch (const std::runtime_error&) {
        threw = true;
    }
    CHECK(threw);

    // an old version 1 index should get turned away with a "rebuild it" message
    TempDir old_dir("old_version");
    write_index(build_from_strings({"alpha beta"}, tok), tok, old_dir.path.string());
    {
        std::fstream header(old_dir.path / "header.bin", std::ios::in | std::ios::out | std::ios::binary);
        const uint32_t v1 = 1;
        header.seekp(8);  // the version comes right after the 8 byte magic
        header.write(reinterpret_cast<const char*>(&v1), sizeof(v1));
    }
    std::string message;
    try {
        DiskIndex disk(old_dir.path.string());
    } catch (const std::runtime_error& e) {
        message = e.what();
    }
    CHECK(message.find("rebuild") != std::string::npos);
}

void vbyte_known_values() {
    auto enc = [](uint32_t v) {
        std::vector<uint8_t> out;
        vbyte_encode(v, out);
        return out;
    };
    // worked out by hand: 7 bits per byte, low bits first, high bit = more bytes
    CHECK((enc(0) == std::vector<uint8_t>{0x00}));
    CHECK((enc(127) == std::vector<uint8_t>{0x7f}));
    CHECK((enc(128) == std::vector<uint8_t>{0x80, 0x01}));
    CHECK((enc(300) == std::vector<uint8_t>{0xac, 0x02}));
    CHECK((enc(UINT32_MAX) == std::vector<uint8_t>{0xff, 0xff, 0xff, 0xff, 0x0f}));

    // values right at each byte length boundary should come back the same
    const std::vector<uint32_t> edges{0,       1,           127,         128,        16383,     16384,
                                      2097151, 2097152,     268435455,   268435456,  UINT32_MAX};
    const std::vector<size_t> lengths{1, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5};
    std::vector<uint8_t> all;
    for (size_t i = 0; i < edges.size(); ++i) {
        CHECK(enc(edges[i]).size() == lengths[i]);
        vbyte_encode(edges[i], all);
    }
    const uint8_t* p = all.data();
    for (uint32_t v : edges) CHECK(vbyte_decode(p, all.data() + all.size()) == v);
    CHECK(p == all.data() + all.size());
}

void vbyte_rejects_corrupt_bytes() {
    auto throws = [](std::vector<uint8_t> bytes) {
        const uint8_t* p = bytes.data();
        try {
            vbyte_decode(p, bytes.data() + bytes.size());
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    CHECK(throws({}));                                    // nothing there
    CHECK(throws({0x80}));                                // says more bytes follow but there aren't any
    CHECK(throws({0xff, 0xff, 0xff, 0xff, 0x10}));        // 5th byte has more than 4 bits
    CHECK(throws({0x80, 0x80, 0x80, 0x80, 0x80, 0x01}));  // 6 bytes long
}

void postings_codec_roundtrip() {
    // gaps 0, 3, 127, 1 and tfs 1, 2, 1, 300 -> 9 bytes instead of 32 raw
    const std::vector<Posting> list{{0, 1}, {3, 2}, {130, 1}, {131, 300}};
    std::vector<uint8_t> bytes;
    encode_postings(list, bytes);
    CHECK((bytes == std::vector<uint8_t>{0x00, 0x01, 0x03, 0x02, 0x7f, 0x01, 0x01, 0xac, 0x02}));

    std::vector<Posting> back{{99, 99}};  // junk that should get replaced
    decode_postings(bytes.data(), bytes.size(), 4, back);
    CHECK(back == list);

    std::vector<uint8_t> none;
    encode_postings({}, none);
    CHECK(none.empty());
    decode_postings(none.data(), 0, 0, back);
    CHECK(back.empty());

    // big doc ids and tfs
    const std::vector<Posting> big{{5, UINT32_MAX}, {UINT32_MAX - 1, 1}, {UINT32_MAX, 7}};
    bytes.clear();
    encode_postings(big, bytes);
    decode_postings(bytes.data(), bytes.size(), 3, back);
    CHECK(back == big);

    // the count and the byte size have to agree
    auto throws = [&](const std::vector<uint8_t>& b, uint32_t count) {
        try {
            decode_postings(b.data(), b.size(), count, back);
        } catch (const std::runtime_error&) {
            return true;
        }
        return false;
    };
    bytes.clear();
    encode_postings(list, bytes);
    CHECK(throws(bytes, 3));                                       // extra bytes left over
    CHECK(throws(bytes, 5));                                       // runs out of bytes
    CHECK(throws({0x05, 0x01, 0x00, 0x01}, 2));                    // gap of 0 means a repeated doc id
    CHECK(throws({0xfe, 0xff, 0xff, 0xff, 0x0f, 0x01, 0x05, 0x01}, 2));  // doc id goes past 32 bits
}

void metrics_known_values() {
    const std::vector<DocId> ranked{1, 2, 3, 4};
    const Judgments judged{{2, 1}, {4, 2}, {9, 1}, {3, 0}};

    CHECK(num_relevant(judged) == 3);
    // Relevant at ranks 2 and 4; doc 9 is never retrieved.
    CHECK_NEAR(average_precision(ranked, judged), (1.0 / 2 + 2.0 / 4) / 3, 1e-12);
    CHECK_NEAR(precision_at_k(ranked, judged, 2), 0.5, 1e-12);
    CHECK_NEAR(precision_at_k(ranked, judged, 10), 0.2, 1e-12);

    const double dcg = 1 / std::log2(3.0) + 2 / std::log2(5.0);
    const double idcg = 2 / std::log2(2.0) + 1 / std::log2(3.0) + 1 / std::log2(4.0);
    CHECK_NEAR(ndcg_at_k(ranked, judged, 4), dcg / idcg, 1e-12);
    CHECK(ndcg_at_k(ranked, Judgments{}, 10) == 0.0);
}

// runs every query on both indexes and returns how many of them came back with
// a different top 100 (different docs, order, or scores). scores have to match
// exactly, not just be close
size_t count_mismatched_queries(const Index& a, const Index& b, const Tokenizer& tok,
                                const std::vector<std::string>& queries) {
    Bm25Searcher sa(a, tok);
    Bm25Searcher sb(b, tok);
    size_t mismatches = 0;
    for (const auto& q : queries) {
        const auto ra = sa.search(q, 100);
        const auto rb = sb.search(q, 100);
        bool same = ra.size() == rb.size();
        for (size_t i = 0; same && i < ra.size(); ++i) {
            same = ra[i].doc == rb[i].doc && ra[i].score == rb[i].score;
        }
        if (!same) ++mismatches;
    }
    return mismatches;
}

void disk_matches_memory_on_cranfield() {
    const std::string corpus = "data/cranfield/cranfield.dat";
    const std::string queries_path = "data/cranfield/cranfield-queries.txt";
    if (!fs::exists(corpus) || !fs::exists(queries_path)) {
        std::cout << "  (skipped: Cranfield data not found; run from the repository root)\n";
        return;
    }

    const Tokenizer tok = Tokenizer::from_stopword_file("data/stopwords.txt");
    const auto mem = build_from_line_corpus(corpus, tok);
    const auto queries = read_lines(queries_path);

    CHECK(mem.num_docs() == 1400);
    CHECK(queries.size() == 225);

    TempDir raw_dir("cranfield_raw");
    TempDir vbyte_dir("cranfield_vbyte");
    write_index(mem, tok, raw_dir.path.string(), Codec::Raw);
    write_index(mem, tok, vbyte_dir.path.string(), Codec::Vbyte);

    // every combination of codec and i/o mode has to give the exact same answers
    for (const TempDir* dir : {&raw_dir, &vbyte_dir}) {
        for (IoMode mode : {IoMode::Pread, IoMode::Mmap}) {
            const DiskIndex disk(dir->path.string(), mode);
            CHECK(disk.num_docs() == mem.num_docs());
            CHECK(count_mismatched_queries(mem, disk, tok, queries) == 0);
        }
    }

    // and compression should actually make postings.bin smaller
    CHECK(DiskIndex(vbyte_dir.path.string()).postings_bytes() < DiskIndex(raw_dir.path.string()).postings_bytes());
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"tokenizer_rules", tokenizer_rules},
        {"stopword_file_loading", stopword_file_loading},
        {"inmemory_index_postings", inmemory_index_postings},
        {"split_corpus_on_line_boundaries", split_corpus_on_line_boundaries},
        {"merge_shifts_doc_ids", merge_shifts_doc_ids},
        {"chunked_build_matches_single_build_on_cranfield", chunked_build_matches_single_build_on_cranfield},
        {"parallel_build_writes_identical_files", parallel_build_writes_identical_files},
        {"bm25_scores_match_formula", bm25_scores_match_formula},
        {"bm25_ties_break_by_doc_id", bm25_ties_break_by_doc_id},
        {"disk_roundtrip_small", disk_roundtrip_small},
        {"io_mode_names", io_mode_names},
        {"codec_names", codec_names},
        {"disk_detects_corruption", disk_detects_corruption},
        {"vbyte_known_values", vbyte_known_values},
        {"vbyte_rejects_corrupt_bytes", vbyte_rejects_corrupt_bytes},
        {"postings_codec_roundtrip", postings_codec_roundtrip},
        {"metrics_known_values", metrics_known_values},
        {"disk_matches_memory_on_cranfield", disk_matches_memory_on_cranfield},
    };

    for (const auto& [name, fn] : tests) {
        const int before = g_failures;
        std::cout << name << "\n";
        try {
            fn();
        } catch (const std::exception& e) {
            ++g_failures;
            std::cerr << "  unexpected exception: " << e.what() << "\n";
        }
        if (g_failures != before) std::cout << "  FAILED\n";
    }

    std::cout << "\n" << g_checks << " checks, " << g_failures << " failures\n";
    return g_failures == 0 ? 0 : 1;
}
