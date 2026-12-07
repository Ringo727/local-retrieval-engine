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
#include <stdexcept>
#include <string>
#include <vector>

#include "bm25.h"
#include "corpus.h"
#include "disk_index.h"
#include "index_writer.h"
#include "inmemory_index.h"
#include "metrics.h"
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
    TempDir dir("roundtrip");
    const Tokenizer tok({"the"});
    const auto mem = build_from_strings({"the cat sat", "the dog", "", "cat cat dog bird"}, tok);
    write_index(mem, tok, dir.path.string());

    for (IoMode mode : {IoMode::Pread, IoMode::Mmap}) {
        const DiskIndex disk(dir.path.string(), mode);
        CHECK(disk.io_mode() == mode);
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
        CHECK(disk.bytes_read() == mem.num_postings() * sizeof(Posting));
        CHECK((disk.read_calls() == 0) == (mode == IoMode::Mmap));  // mmap never calls pread

        const Tokenizer disk_tok = Tokenizer::from_stopword_file(disk.stopwords_path());
        CHECK(disk_tok.stopwords() == tok.stopwords());
    }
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

    TempDir dir("cranfield");
    const Tokenizer tok = Tokenizer::from_stopword_file("data/stopwords.txt");
    const auto mem = build_from_line_corpus(corpus, tok);
    write_index(mem, tok, dir.path.string());
    const auto queries = read_lines(queries_path);

    CHECK(mem.num_docs() == 1400);
    CHECK(queries.size() == 225);

    for (IoMode mode : {IoMode::Pread, IoMode::Mmap}) {
        const DiskIndex disk(dir.path.string(), mode);
        CHECK(disk.num_docs() == mem.num_docs());
        CHECK(count_mismatched_queries(mem, disk, tok, queries) == 0);
    }
}

}  // namespace

int main() {
    const std::vector<std::pair<const char*, std::function<void()>>> tests = {
        {"tokenizer_rules", tokenizer_rules},
        {"stopword_file_loading", stopword_file_loading},
        {"inmemory_index_postings", inmemory_index_postings},
        {"bm25_scores_match_formula", bm25_scores_match_formula},
        {"bm25_ties_break_by_doc_id", bm25_ties_break_by_doc_id},
        {"disk_roundtrip_small", disk_roundtrip_small},
        {"io_mode_names", io_mode_names},
        {"disk_detects_corruption", disk_detects_corruption},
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
