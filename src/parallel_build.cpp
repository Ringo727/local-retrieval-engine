#include "parallel_build.h"

#include <exception>
#include <thread>

#include "corpus.h"
#include "util.h"

namespace lre {

InMemoryIndex build_parallel(const std::string& corpus_path, const Tokenizer& tokenizer, size_t num_threads,
                             ParallelBuildStats* stats) {
    if (num_threads == 0) num_threads = 1;
    const std::vector<CorpusChunk> chunks = split_corpus(corpus_path, num_threads);

    // one slot per thread. thread i only ever writes to slot i of these, so
    // no two threads touch the same element and nothing needs a lock
    std::vector<InMemoryIndex> parts(chunks.size());
    std::vector<BuildStats> part_stats(chunks.size());
    std::vector<double> thread_seconds(chunks.size());
    std::vector<std::exception_ptr> errors(chunks.size());

    auto work = [&](size_t i) {
        // an exception escaping a std::thread kills the whole program, so
        // catch it here and rethrow it on the main thread after the join
        try {
            Timer timer;
            parts[i] = build_from_chunk(corpus_path, chunks[i], tokenizer, &part_stats[i]);
            thread_seconds[i] = timer.seconds();
        } catch (...) {
            errors[i] = std::current_exception();
        }
    };

    Timer chunks_timer;
    std::vector<std::thread> threads;
    threads.reserve(chunks.size() - 1);
    for (size_t i = 1; i < chunks.size(); ++i) threads.emplace_back(work, i);
    work(0);  // the main thread takes chunk 0 instead of just sitting there waiting
    for (std::thread& t : threads) t.join();
    const double chunks_seconds = chunks_timer.seconds();

    for (const std::exception_ptr& e : errors) {
        if (e) std::rethrow_exception(e);
    }

    Timer merge_timer;
    InMemoryIndex index = InMemoryIndex::merge(std::move(parts));
    const double merge_seconds = merge_timer.seconds();

    if (stats) {
        stats->threads = chunks.size();
        stats->chunks_seconds = chunks_seconds;
        stats->merge_seconds = merge_seconds;
        stats->thread_seconds = thread_seconds;
        stats->summed = BuildStats{};
        for (const BuildStats& s : part_stats) {
            stats->summed.bytes_read += s.bytes_read;
            stats->summed.read_seconds += s.read_seconds;
            stats->summed.tokenize_seconds += s.tokenize_seconds;
            stats->summed.insert_seconds += s.insert_seconds;
        }
    }
    return index;
}

}  // namespace lre
