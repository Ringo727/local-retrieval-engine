#include "codec.h"

#include <limits>

namespace lre {

Codec parse_codec(const std::string& name) {
    if (name == "raw") return Codec::Raw;
    if (name == "vbyte") return Codec::Vbyte;
    throw std::runtime_error("unknown codec '" + name + "' (expected raw or vbyte)");
}

const char* codec_name(Codec codec) {
    return codec == Codec::Vbyte ? "vbyte" : "raw";
}

void encode_postings(const std::vector<Posting>& list, std::vector<uint8_t>& out) {
    DocId prev = 0;
    for (const Posting& p : list) {
        vbyte_encode(p.doc - prev, out);
        vbyte_encode(p.tf, out);
        prev = p.doc;
    }
}

void decode_postings(const uint8_t* data, size_t size, uint32_t count, std::vector<Posting>& out) {
    const uint8_t* p = data;
    const uint8_t* end = data + size;
    out.resize(count);

    // add the gaps up in 64 bits so a corrupt gap can't silently wrap around
    // to a small doc id
    uint64_t doc = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint32_t gap = vbyte_decode(p, end);
        // after the first posting every gap has to be at least 1, otherwise
        // doc ids wouldn't be strictly increasing
        if (gap == 0 && i > 0) throw std::runtime_error("corrupt postings: doc ids not increasing");
        doc += gap;
        if (doc > std::numeric_limits<DocId>::max()) throw std::runtime_error("corrupt postings: doc id too big");
        out[i].doc = static_cast<DocId>(doc);
        out[i].tf = vbyte_decode(p, end);
    }
    if (p != end) throw std::runtime_error("corrupt postings: extra bytes after the last posting");
}

}  // namespace lre
