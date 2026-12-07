#pragma once

#include <cstdint>

// on-disk index layout, version 2
//
// an index is a directory with these files:
//
//   header.bin     magic "LREIDX01" (8 bytes)
//                  u32 version          (2)
//                  u32 codec            (0 = raw, 1 = vbyte, see codec.h)
//                  u32 num_docs
//                  u32 num_terms
//                  u64 total_tokens     (sum of all the doc lengths)
//                  u64 postings_bytes   (size of postings.bin)
//
//   doclens.bin    u32 doc_len[num_docs]
//
//   lexicon.bin    num_terms entries, sorted by term (byte order):
//                    u32 term_len, term bytes, u32 df, u64 offset, u64 num_bytes
//                  offset / num_bytes say where the term's posting list is
//                  inside postings.bin
//
//   postings.bin   all the posting lists back to back, in lexicon order,
//                  each one sorted by doc id. how a list is stored depends on
//                  the codec:
//                    raw:   df postings of u32 doc_id + u32 tf (8 bytes each)
//                    vbyte: df (doc gap, tf) pairs in variable byte encoding,
//                           so each posting is 2 to 10 bytes
//
//   stopwords.txt  the stopword list used at build time, so queries get
//                  tokenized the same way the documents did
//
// all integers are little endian. the lexicon and doc lengths are small so
// they get loaded into memory when an index is opened. postings.bin is the big
// one and only gets read on demand at query time
//
// header.bin gets written last, so if a build gets interrupted the directory
// won't have a valid header with missing data behind it
//
// version 1 was the same thing without the codec field (always raw). it isn't
// supported anymore, just rebuild the index

namespace lre::disk {

static_assert(__BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__,
              "the index format currently assumes a little-endian host");

constexpr char kMagic[8] = {'L', 'R', 'E', 'I', 'D', 'X', '0', '1'};
constexpr uint32_t kVersion = 2;

constexpr const char* kHeaderFile = "header.bin";
constexpr const char* kDocLensFile = "doclens.bin";
constexpr const char* kLexiconFile = "lexicon.bin";
constexpr const char* kPostingsFile = "postings.bin";
constexpr const char* kStopwordsFile = "stopwords.txt";

}  // namespace lre::disk
