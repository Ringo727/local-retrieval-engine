# Implementation notes

This goes into more detail than the README about how the engine works, how I tested it, and what the benchmarks showed.

## Overview

The idea of the project was to keep the ranking the same (plain BM25 with k1 = 1.2 and b = 0.75) and change things underneath it: how posting lists are stored, compressed, and read from disk, and how the index gets built with threads. Then I measured how each change affects speed, memory, and index size.

None of these options are supposed to change the search results. Every combination should return the same documents in the same order with the same scores. That keeps the comparisons fair, and it also made testing easier, since I could compare each new option against the plain version.

The flow looks like this:

```
corpus -> tokenizer -> in-memory index -> index writer -> index folder -> DiskIndex -> BM25 -> top K
```

build_index does everything up to writing the index folder. search and evaluate open the folder and run queries. The shared code is in src/. The in-memory index and the disk index both implement the same Index interface (src/index.h), and the BM25 code only uses that interface. That way the tests can run the same queries on either one and compare.

## Tokenizing

Lowercase ASCII letters and digits are kept, and every other byte (punctuation, spaces, non-ASCII) splits terms. So "re-entry" becomes "re" and "entry". Then stopwords get removed. There's no stemming. The stopword list gets copied into the index folder, so queries get tokenized the same way the documents were.

## Building the index

Each line of the corpus is a document, and its doc id is its line number starting from 0. The in-memory index has a hash map from term to term id, a posting list for each term, and the length of each document. A posting is a doc id and a term frequency (two 32 bit ints). Since documents get added in order, the posting lists come out already sorted by doc id.

For AP News on one thread, building takes about 6.4 s. That's around 1.2 s reading lines, 2.7 s tokenizing, and 2.5 s adding postings.

## Building with threads

With --threads N:

1. The corpus file gets split into N chunks of about the same size. Each split point gets moved forward to right after a newline, so no document gets cut in half (split_corpus in src/corpus.cpp).
2. Each thread builds its own separate index for its chunk, with doc ids starting at 0. The main thread does the first chunk itself. The threads don't share any data, so there are no locks. If a thread throws an exception, it gets saved and rethrown on the main thread after all the threads finish.
3. The pieces get merged in order (InMemoryIndex::merge). The first pass goes through the pieces and gives out term ids in the same order a single-threaded build would. It also counts how long each merged list will be, so each list only gets allocated once. The second pass copies the postings over and adds an offset to each doc id, which is the number of docs in the pieces before it. Each piece's docs come after the previous piece's, so the lists stay sorted.

The merged index ends up exactly the same as a single-threaded one, so the files written to disk are byte for byte identical no matter how many threads you use. The downside is memory. The pieces and the merged index are both in memory during the merge, so peak memory roughly doubles.

## Disk format

An index is a folder with these files. Everything is little endian, and the full layout is in src/disk_format.h.

```
header.bin     magic "LREIDX01", u32 version (2), u32 codec (0 = raw, 1 = vbyte),
               u32 num_docs, u32 num_terms, u64 total_tokens, u64 postings_bytes
doclens.bin    u32 length of every document
lexicon.bin    for each term (sorted): u32 term length, the term, u32 df,
               u64 offset into postings.bin, u64 number of bytes
postings.bin   all the posting lists back to back
stopwords.txt  the stopword list used at build time
```

Some notes on it:

- The lexicon has the byte offset and size of every list, so reading a list takes one read no matter which codec is used.
- Terms are written in sorted order, so the same corpus always gives the same files.
- header.bin gets written last, so an interrupted build won't leave behind something that looks like a valid index.
- Version 1 of the format didn't have the codec field. Opening an old index gives an error saying to rebuild it.

When an index gets opened, the header, document lengths, and lexicon get loaded into memory (about 7.6 MiB for AP News). postings.bin stays on disk. Opening also checks that the files are the right sizes, that every lexicon entry points inside postings.bin, and that each list's byte size makes sense for its codec. If something's off, it throws an error right away instead of reading garbage later.

## Compression

With --codec vbyte, each posting list stores the gaps between doc ids instead of the doc ids themselves. The first one is just its doc id. For example, 5, 8, 135, 136 becomes 5, 3, 127, 1. The gaps for common terms are small.

Then each number gets written with variable byte encoding. That's 7 bits per byte, lowest bits first, and the high bit of each byte says whether more bytes follow. Anything under 128 fits in one byte. For example, 300 becomes 0xAC 0x02.

```cpp
// from src/codec.h
inline void vbyte_encode(uint32_t v, std::vector<uint8_t>& out) {
    while (v >= 0x80) {
        out.push_back(static_cast<uint8_t>(v | 0x80));
        v >>= 7;
    }
    out.push_back(static_cast<uint8_t>(v));
}
```

On AP News this brings the average posting down from 8 bytes to 2.23 bytes.

The decoder checks for bad data, and it throws an error if:

- a value runs past the end of the list
- a value is too big for 32 bits
- there's a gap of 0, which would mean a repeated doc id
- the doc ids go past 32 bits
- there are leftover bytes at the end

Raw lists don't need any decoding. Their layout on disk matches the Posting struct, so the bytes get copied straight in.

## pread vs mmap

--io picks how posting lists get read.

With pread (the default), each query term does one pread call to read that term's list. For vbyte, the bytes go into a buffer and get decoded from there.

With mmap, postings.bin gets mapped into memory when the index is opened. Nothing actually gets read until a page is touched. Then the OS loads it, which is a page fault. Vbyte lists get decoded right out of the mapping.

evaluate counts how many bytes of postings got read, how many pread calls there were, and the page faults during the timed queries (using getrusage). Minor faults are pages that were already in memory. Major faults are pages that had to come from disk.

## BM25

It's standard BM25:

```
score(d, q) = sum over query terms t of
              qtf * idf(t) * tf * (k1 + 1) / (tf + k1 * (1 - b + b * doclen / avg_doclen))
idf(t)      = ln(1 + (N - df + 0.5) / (df + 0.5))
```

It goes one term at a time and adds that term's score into an array with one slot per document. It keeps a list of which docs got touched, so afterwards it only has to reset those. Then it uses partial_sort to get the top K.

Two things keep the scores exactly the same across every type of index:

1. The query terms get sorted before scoring, so they always get added up in the same order. Floating point addition can give slightly different results if you add things in a different order.
2. Ties go to the lower doc id.

## Evaluation and timing

evaluate reports MAP, nDCG@10, and P@10. Any grade above 0 counts as relevant, and nDCG uses the actual grades.

Each query gets timed by itself. The time includes tokenizing the query, reading the posting lists, scoring, and picking the top K. Opening the index isn't timed. --warmup N runs the queries N extra times first without timing them, so the cache is warm.

## Testing

make test runs 869 checks. Besides the smaller unit tests (tokenizer, BM25 against scores worked out by hand, metrics, etc.), the main ones are:

- The Cranfield index gets built in memory, and on disk with both codecs and both I/O modes. All 225 queries have to give the same top 100 (same docs, same order, and exact same scores) on every one.
- Cranfield gets built with 1, 2, 3, 4, and 7 threads, and the index files have to be byte for byte the same as the single-threaded ones.
- Splitting the corpus gets tested on a file with a blank line, a \r\n line ending, and no newline at the end, for every chunk count from 1 to 12.
- Corrupted files (a truncated postings.bin, an old version 1 header) and bad vbyte bytes have to throw errors.

The bench script also checks that every AP News run (every codec, I/O mode, warm and cold) gives identical run files.

I also ran the tests with AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer, and they came back clean. A fresh clone builds without warnings and passes on macOS and on Ubuntu 22.04 and 24.04 (with both g++ and clang).

## Results

I measured these on December 7, 2026 on my laptop (M2 Pro with 8 performance cores and 4 efficiency cores, 16 GB RAM) with scripts/bench.sh. Each number is the median of 3 runs. AP News has 164,465 docs and 100 queries. 99 of those have judgments, and those 99 are what MAP uses. The raw numbers are in results/apnews/.

### Threads

| threads | build time | speedup | merge | fastest / slowest thread | peak memory |
|---|---|---|---|---|---|
| 1 | 6.42 s | 1.00x | 0 s | 6.42 / 6.42 s | 346 MiB |
| 2 | 3.53 s | 1.82x | 0.17 s | 3.37 / 3.37 s | 661 MiB |
| 4 | 1.96 s | 3.28x | 0.18 s | 1.76 / 1.77 s | 650 MiB |
| 8 | 1.16 s | 5.53x | 0.23 s | 0.91 / 0.94 s | 678 MiB |
| 12 | 1.10 s | 5.82x | 0.24 s | 0.76 / 0.86 s | 711 MiB |

With 8 threads, the part where the threads build their chunks is 6.8x faster than one thread. But the merge at the end still takes about 0.23 s on one thread. At 8 threads that's about 20% of the total, so Amdahl's law is what limits the speedup.

Going from 8 to 12 threads barely helps, because the last 4 cores are efficiency cores. You can see it in the thread times. At 8 threads the fastest and slowest threads take 0.91 s and 0.94 s, and at 12 threads they take 0.76 s and 0.86 s, so the slower cores end up holding everything up.

Memory roughly doubles with more than one thread because of the merge.

### Compression

| codec | index size | postings.bin | bytes per posting | build time |
|---|---|---|---|---|
| raw | 235 MiB | 228 MiB | 8.00 | 1.09 s |
| vbyte | 71 MiB | 63 MiB | 2.23 | 1.15 s |

(Both built with 12 threads.)

The posting lists get 3.6x smaller and the whole index gets 3.3x smaller. Building with vbyte is only about 5% slower.

### Queries

| codec | I/O | warm mean | warm p95 | cold mean | cold p95 | postings read | major faults (cold) |
|---|---|---|---|---|---|---|---|
| raw | pread | 0.44 ms | 1.29 ms | 1.10 ms | 2.15 ms | 42.2 MiB | 0 |
| raw | mmap | 0.43 ms | 1.25 ms | 1.40 ms | 3.02 ms | 42.2 MiB | 1,221 |
| vbyte | pread | 0.65 ms | 2.16 ms | 1.30 ms | 2.93 ms | 10.6 MiB | 0 |
| vbyte | mmap | 0.65 ms | 2.13 ms | 1.32 ms | 3.16 ms | 10.6 MiB | 494 |

For warm runs, the queries ran 3 times first, so everything was in the page cache. For cold runs, I cleared the page cache (sudo purge) right before the run. "Postings read" is the total for all 100 queries. MAP was 0.2139 for every row, and every run returned the same results.

What I noticed:

- Warm, vbyte is slower (0.65 vs 0.44 ms) because of decoding, even though it reads 4x fewer bytes. The slowest queries (the ones with long posting lists) slow down the most.
- Warm, pread and mmap are about the same, since everything's in memory anyway.
- Cold, pread is faster than mmap for raw lists (1.10 vs 1.40 ms). pread reads a whole list in one call, while mmap loads it page by page and had 1,221 major faults.
- Cold, vbyte still wasn't faster, which surprised me. With pread, going cold added about the same time for raw and vbyte (0.66 vs 0.64 ms per query), even though vbyte reads way less. Both make the same 372 reads, so I think on this SSD the cost is mostly the number of reads and not their size. On a slower disk, compression would probably help more.

So on this laptop, with an index that fits in memory, raw is the fastest, and vbyte is worth it if you care about disk space.

### Index bigger than memory

The numbers above all have the whole index fitting in memory. That's the easy case for an uncompressed index, and it's not what happens with a big collection on a normal machine. To test that case, scripts/memlimit.sh runs the queries with only part of the index able to stay cached. I ran it on December 8 on the same laptop.

How it works:

- It runs inside Linux containers with Docker. Linux lets you put a memory limit on a container, and the page cache counts against that limit. So with a limit of, say, 128 MiB, only part of the index can stay cached, and the rest has to get read from the disk again every time it's needed.
- The 100 real AP News queries only touch about 30 MiB of the raw index, which fits under almost any limit. So the script makes 2,000 queries out of random words from random documents (scripts/gen_queries.awk, with a fixed seed so it always makes the same ones). Those touch about 167 MiB of the raw index and 66 MiB of the vbyte index. The program itself needs about 30 MiB on top of that. There are no relevance judgments for these queries, so they're only for timing.
- For each run, it empties the page cache, starts a new container with the memory limit, runs the queries twice untimed to get whatever fits into the cache, and then times a third run. The amount read from the disk during the timed run comes from the container's I/O stats (/sys/fs/cgroup/io.stat). Each setup runs 3 times and I report the median.
- There are two disks. The "fast" one is Docker's normal disk. On a Mac it's a file on the SSD, and macOS seems to cache that file too, since it read at almost 4 GB/s in a quick test. So a "disk read" there is really cheap. The "slow" one is the same disk capped at 125 MiB/s, which is the default speed of a basic AWS cloud disk (gp3).
- Every timed run saves its results, and the script checks that they all match. They did.

Mean time per query (ms) on the slow disk:

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 0.44 | 0.43 | 0.49 | 0.48 |
| 256 MiB | 0.44 | 0.48 | 0.49 | 0.49 |
| 192 MiB | 0.52 | 0.88 | 0.49 | 0.47 |
| 160 MiB | 0.52 | 1.76 | 0.49 | 0.49 |
| 128 MiB | 0.57 | 2.78 | 0.49 | 0.48 |
| 112 MiB | 0.60 | 3.37 | 0.50 | 0.48 |
| 96 MiB | 0.66 | 4.05 | 0.48 | 0.49 |
| 80 MiB | 0.91 | 4.74 | 0.55 | 0.58 |
| 64 MiB | 1.24 | 5.51 | 0.59 | 1.30 |

Read from the disk during the timed run (MiB) on the slow disk:

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 2 | 2 | 2 | 2 |
| 256 MiB | 2 | 49 | 2 | 2 |
| 192 MiB | 102 | 299 | 2 | 2 |
| 160 MiB | 112 | 521 | 2 | 2 |
| 128 MiB | 153 | 786 | 2 | 2 |
| 112 MiB | 184 | 941 | 2 | 2 |
| 96 MiB | 232 | 1,119 | 2 | 25 |
| 80 MiB | 296 | 1,289 | 47 | 153 |
| 64 MiB | 386 | 1,486 | 61 | 406 |

(The 2 MiB in the rows where everything fits is just the program starting up.)

What I noticed:

- With no limit, it's the same story as on the laptop: raw is a little faster because vbyte has to decode. (The gap is smaller here than on macOS, 0.44 vs 0.49 ms instead of 0.44 vs 0.65 ms. It's a different OS and compiler, so I wouldn't compare these numbers directly with the ones above.)
- Once the limit drops below about 200 MiB, the raw index doesn't fit anymore and has to keep reading from the disk, so it gets slower as the limit goes down. The vbyte index still fits all the way down to 96 MiB and doesn't slow down at all. From 192 MiB down, vbyte is faster than raw, and at 64 MiB it's about 2x faster (0.59 vs 1.24 ms).
- vbyte only starts slowing down at 80 MiB, when it stops fitting too. Even then it reads much less from the disk than raw does, since every posting it reads is smaller.
- mmap is the worst choice when memory is tight. With raw lists, it reads 3 to 5 times more from the disk than pread does. When there's a page fault, the OS reads a bunch of pages around it, guessing they'll be needed soon. With not enough memory, those pages push out other pages that were going to be used, and then they get thrown out themselves before they're used. pread only asks for the exact bytes of the list. At 128 MiB, raw with mmap is about 5x slower than raw with pread (2.78 vs 0.57 ms), and at 80 and 64 MiB some queries take more than 50 ms.
- On the fast disk the same patterns show up, just smaller, since a disk read there is so cheap. At 64 MiB, raw with pread is 0.62 ms and vbyte with pread is 0.56 ms. Those tables are in results/apnews/memlimit.md.

So the answer to "is compression worth it?" depends on whether the index fits in memory. If it fits, raw is faster. If it doesn't, compression is faster, and the slower the disk is, the bigger the difference. A bigger collection works the same way as a smaller memory limit, so as the collection grows, compression matters more. And pread is the safer choice than mmap whenever memory might run short.

## Limitations

- The merge is single-threaded, and it's what limits the build speedup now.
- The whole index has to fit in memory while building, and about twice that with threads.
- DiskIndex isn't thread safe (it reuses one read buffer), so queries run on one thread.
- There's no stemming, no phrase queries, and nothing like WAND or MaxScore to skip postings.
- Raw postings get copied straight from disk, so it assumes a little endian machine. That's basically every current computer.
- Doc ids are 32 bits.
- Doc ids inside a posting list don't get checked against the number of documents, so a corrupted postings.bin could crash a search instead of giving an error.
- The cold cache numbers are from one laptop with a fast SSD. Also, "cold" only means cold at the start of the run, since later queries can reuse lists that earlier ones already loaded.
- The bigger-than-memory test is a simulation. It runs in Docker's Linux VM on a Mac, the slow disk is a speed cap on a fast disk instead of a real slow disk, and the 2,000 queries are generated instead of coming from real users. Real query logs would probably reuse popular terms more, which would make caching work a bit better.
