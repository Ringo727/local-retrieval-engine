// Runs BM25 queries against an on-disk index.
//
//   bin/search --index indexes/cranfield --query "boundary layer flow" [--k 10]
//              [--corpus data/cranfield/cranfield.dat] [--k1 1.2] [--b 0.75]
//              [--io pread|mmap]
//
// Without --query it starts an interactive prompt (one query per line; an
// empty line or Ctrl-D exits). With --corpus it also prints a snippet of each
// result.

#include <cstdio>
#include <iostream>
#include <memory>
#include <string>

#include "args.h"
#include "bm25.h"
#include "corpus.h"
#include "disk_index.h"
#include "tokenizer.h"
#include "util.h"

namespace {

void usage() {
    std::cerr << "usage: search --index DIR [--query TEXT] [--k N] [--corpus FILE] [--k1 X] [--b X] [--io MODE]\n"
                 "  --index DIR     index directory created by build_index\n"
                 "  --query TEXT    run one query and exit (otherwise interactive)\n"
                 "  --k N           number of results (default 10)\n"
                 "  --corpus FILE   the corpus the index was built from, to print snippets\n"
                 "  --k1 X, --b X   BM25 parameters (default 1.2, 0.75)\n"
                 "  --io MODE       how posting lists are read: pread or mmap (default pread)\n";
}

std::string snippet(const std::string& text, size_t max_len) {
    if (text.size() <= max_len) return text;
    size_t cut = text.rfind(' ', max_len);
    if (cut == std::string::npos || cut < max_len / 2) cut = max_len;
    return text.substr(0, cut) + " ...";
}

void run_query(lre::Bm25Searcher& searcher, const lre::DiskIndex& index, lre::DocStore* docs,
               const std::string& query, size_t k) {
    index.reset_io_stats();
    lre::Timer timer;
    const auto results = searcher.search(query, k);
    const double ms = timer.millis();

    std::printf("%zu results in %.3f ms (read %s of postings with %s)\n", results.size(), ms,
                lre::human_bytes(index.bytes_read()).c_str(), lre::io_mode_name(index.io_mode()));
    for (size_t i = 0; i < results.size(); ++i) {
        std::printf("%3zu. doc %-8u score %.4f\n", i + 1, results[i].doc, results[i].score);
        if (docs) std::printf("     %s\n", snippet(docs->get(results[i].doc), 110).c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    try {
        lre::Args args(argc, argv);
        if (args.has("help") || !args.has("index")) {
            usage();
            return args.has("help") ? 0 : 2;
        }
        const lre::DiskIndex index(args.require("index"), lre::parse_io_mode(args.get("io", "pread")));
        const lre::Tokenizer tokenizer = lre::Tokenizer::from_stopword_file(index.stopwords_path());
        lre::Bm25Params params;
        params.k1 = args.get_double("k1", params.k1);
        params.b = args.get_double("b", params.b);
        lre::Bm25Searcher searcher(index, tokenizer, params);
        const auto k = static_cast<size_t>(args.get_int("k", 10));

        std::unique_ptr<lre::DocStore> docs;
        if (args.has("corpus")) {
            docs = std::make_unique<lre::DocStore>(args.require("corpus"));
            if (docs->size() != index.num_docs()) {
                std::cerr << "warning: corpus has " << docs->size() << " lines but the index has "
                          << index.num_docs() << " documents; snippets may not match\n";
            }
        }

        if (args.has("query")) {
            run_query(searcher, index, docs.get(), args.require("query"), k);
            return 0;
        }

        std::printf("index %s: %u documents, %zu terms. Empty line or Ctrl-D to quit.\n", index.dir().c_str(),
                    index.num_docs(), index.num_terms());
        std::string line;
        while (true) {
            std::printf("query> ");
            std::fflush(stdout);
            if (!std::getline(std::cin, line) || line.empty()) break;
            run_query(searcher, index, docs.get(), line, k);
        }
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
