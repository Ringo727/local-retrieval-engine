#pragma once

#include <cstdint>

// On-disk index layout, version 1 (uncompressed baseline).
//
// An index is a directory containing:
//
//   header.bin     magic "LREIDX01" (8 bytes)
//                  u32 version
//                  u32 num_docs
//                  u32 num_terms
//                  u64 total_tokens     (sum of all document lengths)
//                  u64 postings_bytes   (size of postings.bin)
//
//   doclens.bin    u32 doc_len[num_docs]
//
//   lexicon.bin    num_terms entries, sorted by term (byte order):
//                    u32 term_len, term bytes, u32 df, u64 offset, u64 num_bytes
//                  `offset` / `num_bytes` locate the term's posting list
//                  inside postings.bin.
//
//   postings.bin   all posting lists back to back, in lexicon order. Each
//                  posting is u32 doc_id followed by u32 tf (8 bytes), sorted
//                  by doc_id.
//
//   stopwords.txt  the stopword list used at build time, so queries are
//                  tokenized exactly like the documents were.
//
// All integers are little-endian. The lexicon and document lengths are small
// and are loaded into memory when an index is opened; postings.bin is the
// large file, and it is the one read on demand at query time.
//
// header.bin is written last, so an interrupted build never leaves a directory
// that has a valid header but missing data.

namespace lre::disk {

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "the index format currently assumes a little-endian host");

constexpr char kMagic[8] = {'L', 'R', 'E', 'I', 'D', 'X', '0', '1'};
constexpr uint32_t kVersion = 1;

constexpr const char* kHeaderFile = "header.bin";
constexpr const char* kDocLensFile = "doclens.bin";
constexpr const char* kLexiconFile = "lexicon.bin";
constexpr const char* kPostingsFile = "postings.bin";
constexpr const char* kStopwordsFile = "stopwords.txt";

}  // namespace lre::disk
