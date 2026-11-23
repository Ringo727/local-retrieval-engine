#pragma once

#include <cstdint>
#include <string>
#include <type_traits>
#include <vector>

namespace lre {

using DocId = uint32_t;

// One entry in a posting list: a document that contains the term, and how many
// times the term occurs in it.
struct Posting {
    DocId doc;
    uint32_t tf;
};

// The uncompressed on-disk format stores postings as raw 8-byte structs.
static_assert(sizeof(Posting) == 8, "Posting must be exactly 8 bytes");
static_assert(std::is_trivially_copyable<Posting>::value, "Posting must be trivially copyable");

inline bool operator==(const Posting& a, const Posting& b) {
    return a.doc == b.doc && a.tf == b.tf;
}

// Read-only view of an inverted index.
//
// The BM25 searcher only talks to this interface, so storage back ends (in
// memory, on disk via pread, and later mmap or compressed postings) can be
// swapped without touching the ranking code. That is what keeps the systems
// experiments controlled: same ranking logic, different storage underneath.
class Index {
public:
    virtual ~Index() = default;

    virtual uint32_t num_docs() const = 0;
    virtual double avg_doc_len() const = 0;
    // Length (number of indexed tokens) of every document, indexed by doc id.
    virtual const std::vector<uint32_t>& doc_lens() const = 0;

    // Replaces the contents of `out` with the posting list for `term`, sorted by
    // doc id. Returns false (and leaves `out` unspecified) if the term is unknown.
    virtual bool postings(const std::string& term, std::vector<Posting>& out) const = 0;
};

}  // namespace lre
