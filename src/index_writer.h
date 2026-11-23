#pragma once

#include <string>

#include "inmemory_index.h"
#include "tokenizer.h"

namespace lre {

// Writes `index` to directory `dir` (created if needed) in the format
// described in disk_format.h. `tokenizer` is the one used to build the index;
// its stopword list is saved with the index.
void write_index(const InMemoryIndex& index, const Tokenizer& tokenizer, const std::string& dir);

}  // namespace lre
