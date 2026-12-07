#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "inmemory_index.h"
#include "tokenizer.h"

namespace lre {

// timing for a parallel build
struct ParallelBuildStats {
    size_t threads = 0;
    double chunks_seconds = 0;           // wall time until the last thread finished its chunk
    double merge_seconds = 0;            // wall time for merging the parts afterwards
    std::vector<double> thread_seconds;  // how long each thread took on its chunk
    BuildStats summed;                   // read/tokenize/insert time added up over all threads
};

// builds an index using num_threads threads
//
//   corpus -> split into num_threads chunks (on line boundaries)
//          -> each thread indexes its own chunk into its own InMemoryIndex
//          -> merge the parts in order on the main thread
//
// while the threads are running they don't share anything they write to, so
// there are no locks at all. the cost of that is the merge at the end, which
// is single threaded, and having all the parts in memory at once
//
// the result is exactly the same index a single threaded build gives (same
// doc ids, same postings, same term order), just built faster
InMemoryIndex build_parallel(const std::string& corpus_path, const Tokenizer& tokenizer, size_t num_threads,
                             ParallelBuildStats* stats = nullptr);

}  // namespace lre
