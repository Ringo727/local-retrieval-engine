// Runs every query in a query file against an on-disk index, then reports
// retrieval effectiveness (MAP, nDCG@10, P@10) and query latency.
//
//   bin/evaluate --index indexes/cranfield
//                --queries data/cranfield/cranfield-queries.txt
//                --qrels data/cranfield/cranfield-qrels.txt
//                [--depth 1000] [--k1 1.2] [--b 0.75] [--qid-start N]
//                [--warmup N] [--run FILE] [--io pread|mmap]
//
// Query i (0-based line number) gets query id qid_start + i. By default
// qid_start is the smallest query id in the qrels file (1 for Cranfield, 0 for
// AP News).

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

#include "args.h"
#include "bm25.h"
#include "corpus.h"
#include "disk_index.h"
#include "metrics.h"
#include "tokenizer.h"
#include "util.h"

namespace {

void usage() {
    std::cerr
        << "usage: evaluate --index DIR --queries FILE --qrels FILE [options]\n"
           "  --index DIR       index directory created by build_index\n"
           "  --queries FILE    one query per line\n"
           "  --qrels FILE      relevance judgments: \"query_id doc_id grade\" per line\n"
           "  --depth N         results retrieved per query (default 1000)\n"
           "  --k1 X, --b X     BM25 parameters (default 1.2, 0.75)\n"
           "  --qid-start N     query id of the first query line (default: smallest id in qrels)\n"
           "  --warmup N        untimed passes over all queries before measuring (default 0)\n"
           "  --run FILE        also write a TREC-format run file\n"
           "  --io MODE         how posting lists are read: pread or mmap (default pread)\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        lre::Args args(argc, argv);
        if (args.has("help") || !args.has("index") || !args.has("queries") || !args.has("qrels")) {
            usage();
            return args.has("help") ? 0 : 2;
        }

        const lre::DiskIndex index(args.require("index"), lre::parse_io_mode(args.get("io", "pread")));
        const lre::Tokenizer tokenizer = lre::Tokenizer::from_stopword_file(index.stopwords_path());
        lre::Bm25Params params;
        params.k1 = args.get_double("k1", params.k1);
        params.b = args.get_double("b", params.b);
        lre::Bm25Searcher searcher(index, tokenizer, params);

        const std::vector<std::string> queries = lre::read_lines(args.require("queries"));
        const lre::Qrels qrels = lre::load_qrels(args.require("qrels"));
        const auto depth = static_cast<size_t>(args.get_int("depth", 1000));
        const long long warmup = args.get_int("warmup", 0);

        int qid_start = 0;
        if (args.has("qid-start")) {
            qid_start = static_cast<int>(args.get_int("qid-start", 0));
        } else if (!qrels.empty()) {
            qid_start = std::min_element(qrels.begin(), qrels.end(), [](const auto& a, const auto& b) {
                            return a.first < b.first;
                        })->first;
        }

        for (long long pass = 0; pass < warmup; ++pass) {
            for (const auto& q : queries) searcher.search(q, depth);
        }
        index.reset_io_stats();

        std::unique_ptr<std::ofstream> run;
        if (args.has("run")) {
            const std::filesystem::path run_path(args.require("run"));
            if (run_path.has_parent_path()) std::filesystem::create_directories(run_path.parent_path());
            run = std::make_unique<std::ofstream>(run_path, std::ios::trunc);
            if (!*run) throw std::runtime_error("cannot write run file " + run_path.string());
        }

        std::vector<double> latencies_ms;
        latencies_ms.reserve(queries.size());
        double sum_ap = 0, sum_ndcg10 = 0, sum_p10 = 0;
        size_t evaluated = 0;
        std::vector<lre::DocId> ranked;
        uint64_t minor_faults = 0, major_faults = 0;

        for (size_t i = 0; i < queries.size(); ++i) {
            // fault counts get read outside the timer since getrusage is a
            // syscall itself and would make the latencies look worse
            const lre::PageFaults before = lre::page_faults();
            lre::Timer timer;
            const auto results = searcher.search(queries[i], depth);
            latencies_ms.push_back(timer.millis());
            const lre::PageFaults after = lre::page_faults();
            minor_faults += after.minor - before.minor;
            major_faults += after.major - before.major;

            const int qid = qid_start + static_cast<int>(i);
            if (run) {
                for (size_t r = 0; r < results.size(); ++r) {
                    *run << qid << " Q0 " << results[r].doc << ' ' << (r + 1) << ' ' << results[r].score
                         << " lre-bm25\n";
                }
            }

            auto judged = qrels.find(qid);
            if (judged == qrels.end() || lre::num_relevant(judged->second) == 0) continue;
            ranked.clear();
            for (const auto& r : results) ranked.push_back(r.doc);
            sum_ap += lre::average_precision(ranked, judged->second);
            sum_ndcg10 += lre::ndcg_at_k(ranked, judged->second, 10);
            sum_p10 += lre::precision_at_k(ranked, judged->second, 10);
            ++evaluated;
        }

        double total_ms = 0;
        for (double ms : latencies_ms) total_ms += ms;
        const double n = evaluated > 0 ? static_cast<double>(evaluated) : 1.0;

        std::printf("index             %s (%u docs, %zu terms, %s postings)\n", index.dir().c_str(),
                    index.num_docs(), index.num_terms(), lre::codec_name(index.codec()));
        std::printf("queries           %zu run, %zu with relevance judgments (first query id %d)\n",
                    queries.size(), evaluated, qid_start);
        std::printf("BM25              k1=%.2f b=%.2f depth=%zu\n", params.k1, params.b, depth);
        std::printf("MAP               %.4f\n", sum_ap / n);
        std::printf("nDCG@10           %.4f\n", sum_ndcg10 / n);
        std::printf("P@10              %.4f\n", sum_p10 / n);
        std::printf("warmup passes     %lld\n", warmup);
        std::printf("latency mean      %.3f ms\n", latencies_ms.empty() ? 0.0 : total_ms / latencies_ms.size());
        std::printf("latency p50       %.3f ms\n", lre::percentile(latencies_ms, 50));
        std::printf("latency p95       %.3f ms\n", lre::percentile(latencies_ms, 95));
        std::printf("latency max       %.3f ms\n", lre::percentile(latencies_ms, 100));
        std::printf("throughput        %.0f queries/s (1 thread)\n",
                    total_ms > 0 ? 1000.0 * latencies_ms.size() / total_ms : 0.0);
        std::printf("I/O mode          %s\n", lre::io_mode_name(index.io_mode()));
        if (index.io_mode() == lre::IoMode::Mmap) {
            std::printf("postings read     %s through the mapping (no read calls)\n",
                        lre::human_bytes(index.bytes_read()).c_str());
        } else {
            std::printf("postings read     %s in %llu pread calls\n", lre::human_bytes(index.bytes_read()).c_str(),
                        static_cast<unsigned long long>(index.read_calls()));
        }
        std::printf("page faults       %llu minor, %llu major (during timed queries)\n",
                    static_cast<unsigned long long>(minor_faults), static_cast<unsigned long long>(major_faults));
        if (run) std::printf("run file          %s\n", args.require("run").c_str());
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
