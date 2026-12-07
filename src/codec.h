#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <string>
#include <vector>

#include "index.h"

// variable byte (vbyte) compression for posting lists
//
// each number gets split into 7 bit chunks, lowest chunk first, one chunk per
// byte. the high bit of a byte is 1 if more bytes follow and 0 on the last
// byte. so anything under 128 takes 1 byte, under 16384 takes 2, and so on up
// to 5 bytes for the biggest uint32
//
//   300 = 0b10_0101100  ->  0xAC 0x02
//         (0101100 with the "more" bit set, then 10)
//
// a posting list is stored as (doc gap, tf) pairs. the doc gap is the
// difference from the previous doc id (the first one is just its doc id), so
// for a common term the gaps are tiny and most postings end up taking 2 bytes
// instead of 8

namespace lre {

// how postings.bin stores posting lists. the number is what goes in header.bin
enum class Codec : uint32_t {
    Raw = 0,    // 8 bytes per posting: u32 doc id, u32 tf
    Vbyte = 1,  // doc gaps + tfs in variable byte encoding
};

// "raw" or "vbyte", throws for anything else
Codec parse_codec(const std::string& name);
const char* codec_name(Codec codec);

// appends v to out
inline void vbyte_encode(uint32_t v, std::vector<uint8_t>& out) {
    while (v >= 0x80) {
        out.push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}

// reads one value starting at p and moves p past it. throws if the value runs
// past end or doesn't fit in 32 bits, so a corrupt file can't make us read
// out of bounds
inline uint32_t vbyte_decode(const uint8_t*& p, const uint8_t* end) {
    uint32_t v = 0;
    for (int shift = 0; shift <= 28; shift += 7) {
        if (p == end) throw std::runtime_error("corrupt postings: vbyte value runs past the end");
        const uint8_t byte = *p++;
        // the 5th byte only has room for 4 more bits (7 * 4 + 4 = 32)
        if (shift == 28 && byte > 0x0f) throw std::runtime_error("corrupt postings: vbyte value too big");
        v |= static_cast<uint32_t>(byte & 0x7f) << shift;
        if ((byte & 0x80) == 0) return v;
    }
    throw std::runtime_error("corrupt postings: vbyte value too big");
}

// appends the compressed form of `list` (must be sorted by doc id) to out
void encode_postings(const std::vector<Posting>& list, std::vector<uint8_t>& out);

// decodes exactly `count` postings from the `size` bytes at data into out
// (replacing what was there). throws if the bytes don't decode to exactly
// that many postings
void decode_postings(const uint8_t* data, size_t size, uint32_t count, std::vector<Posting>& out);

}  // namespace lre
