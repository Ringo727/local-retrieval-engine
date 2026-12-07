// Builds an on-disk index from a line corpus (one document per line).
//
//   bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield
//                   [--stopwords data/stopwords.txt] [--codec raw|vbyte] [--threads N]

#include <algorithm>
#include <cstdio>
#include <iostream>
#include <thread>

#include "args.h"
#include "index_writer.h"
#include "inmemory_index.h"
#include "parallel_build.h"
#include "tokenizer.h"
#include "util.h"

namespace {

void usage() {
    std::cerr << "usage: build_index --corpus FILE --out DIR [--stopwords FILE] [--codec raw|vbyte] [--threads N]\n"
                 "  --corpus FILE     line corpus: one document per line, doc id = line number\n"
                 "  --out DIR         index directory to create\n"
                 "  --stopwords FILE  stopword list (default data/stopwords.txt; pass --stopwords none\n"
                 "                    to keep every term)\n"
                 "  --codec NAME      how posting lists are stored: raw (8 bytes per posting) or\n"
                 "                    vbyte (doc gaps + variable byte compression). default raw\n"
                 "  --threads N       threads to build with (default 1; this machine has "
              << std::thread::hardware_concurrency() << " cores)\n";
}

}  // namespace

int main(int argc, char** argv) {
    try {
        lre::Args args(argc, argv);
        if (args.has("help") || !args.has("corpus") || !args.has("out")) {
            usage();
            return args.has("help") ? 0 : 2;
        }
        const std::string corpus = args.require("corpus");
        const std::string out = args.require("out");
        const std::string stopwords = args.get("stopwords", "data/stopwords.txt");
        const lre::Codec codec = lre::parse_codec(args.get("codec", "raw"));
        const long long threads = args.get_int("threads", 1);
        if (threads < 1 || threads > 256) throw std::runtime_error("--threads has to be between 1 and 256");

        const lre::Tokenizer tokenizer =
            stopwords == "none" ? lre::Tokenizer() : lre::Tokenizer::from_stopword_file(stopwords);

        lre::Timer total;
        lre::ParallelBuildStats pstats;
        const lre::InMemoryIndex index =
            lre::build_parallel(corpus, tokenizer, static_cast<size_t>(threads), &pstats);
        const double build_s = total.seconds();
        const lre::BuildStats& stats = pstats.summed;
        const auto [fastest, slowest] = std::minmax_element(pstats.thread_seconds.begin(), pstats.thread_seconds.end());

        lre::Timer write_timer;
        lre::write_index(index, tokenizer, out, codec);
        const double write_s = write_timer.seconds();
        const uint64_t postings_bytes = lre::file_size(out + "/postings.bin");

        const double mib = static_cast<double>(stats.bytes_read) / (1024.0 * 1024.0);
        std::printf("corpus            %s (%s)\n", corpus.c_str(), lre::human_bytes(stats.bytes_read).c_str());
        std::printf("documents         %u\n", index.num_docs());
        std::printf("unique terms      %zu\n", index.num_terms());
        std::printf("postings          %llu\n", static_cast<unsigned long long>(index.num_postings()));
        std::printf("tokens indexed    %llu (avg doc length %.1f)\n",
                    static_cast<unsigned long long>(index.total_tokens()), index.avg_doc_len());
        std::printf("threads           %zu\n", pstats.threads);
        std::printf("build time        %.3f s  (%.0f docs/s, %.1f MiB/s)\n", build_s,
                    build_s > 0 ? index.num_docs() / build_s : 0.0, build_s > 0 ? mib / build_s : 0.0);
        std::printf("  chunks          %.3f s  (fastest thread %.3f s, slowest %.3f s)\n", pstats.chunks_seconds,
                    *fastest, *slowest);
        std::printf("  merge           %.3f s\n", pstats.merge_seconds);
        std::printf("  inside the threads, added up over all of them:\n");
        std::printf("    read lines    %.3f s\n", stats.read_seconds);
        std::printf("    tokenize      %.3f s\n", stats.tokenize_seconds);
        std::printf("    insert        %.3f s\n", stats.insert_seconds);
        std::printf("write time        %.3f s\n", write_s);
        std::printf("postings codec    %s (%.2f bytes per posting)\n", lre::codec_name(codec),
                    index.num_postings() > 0 ? static_cast<double>(postings_bytes) / index.num_postings() : 0.0);
        std::printf("index size        %s  (postings.bin %s)\n", lre::human_bytes(lre::dir_size(out)).c_str(),
                    lre::human_bytes(postings_bytes).c_str());
        std::printf("peak memory (RSS) %s\n", lre::human_bytes(lre::peak_rss_bytes()).c_str());
        std::printf("index written to  %s\n", out.c_str());
        return 0;
    } catch (const std::exception& e) {
        std::cerr << "error: " << e.what() << "\n";
        return 1;
    }
}
