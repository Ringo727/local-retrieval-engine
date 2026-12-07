#pragma once

#include <string>

#include "codec.h"
#include "inmemory_index.h"
#include "tokenizer.h"

namespace lre {

// Writes `index` to directory `dir` (created if needed) in the format
// described in disk_format.h. `tokenizer` is the one used to build the index;
// its stopword list is saved with the index. `codec` picks how posting lists
// get stored in postings.bin (raw or vbyte compressed)
void write_index(const InMemoryIndex& index, const Tokenizer& tokenizer, const std::string& dir,
                 Codec codec = Codec::Raw);

}  // namespace lre
