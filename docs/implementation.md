# How the engine works, and what I measured

This is the longer write-up for my CS 410 project. The [README](../README.md) covers how to build and use it. This document explains how each part works, why I built it that way, how I tested it, and what the experiments showed.

## Contents

1. [The goal and the one rule](#1-the-goal-and-the-one-rule)
2. [The big picture](#2-the-big-picture)
3. [Tokenizing](#3-tokenizing)
4. [Building the index](#4-building-the-index)
5. [Building with threads](#5-building-with-threads)
6. [The on-disk format](#6-the-on-disk-format)
7. [Compressing posting lists](#7-compressing-posting-lists)
8. [Reading posting lists: pread vs mmap](#8-reading-posting-lists-pread-vs-mmap)
9. [Ranking with BM25](#9-ranking-with-bm25)
10. [Evaluation and timing](#10-evaluation-and-timing)
11. [Testing](#11-testing)
12. [Experiments and results](#12-experiments-and-results)
13. [Limitations and ideas for later](#13-limitations-and-ideas-for-later)

## 1. The goal and the one rule

The project is about the systems side of search: how an inverted index gets stored, compressed, read, and built. The ranking side stays fixed. Every query is ranked with plain BM25 (k1 = 1.2, b = 0.75) the whole time.

The one rule I held myself to is that **every storage option changes speed and size, never results.** A compressed index read with mmap has to return the exact same documents, in the same order, with bit for bit the same scores, as an uncompressed index read with pread or an index that's only in memory. That rule is what makes the experiments fair. If two setups return the same results, then any difference in their numbers comes from the storage and not from the ranking. It also gives me a strong test, since I can compare every new option against the simplest one.

## 2. The big picture

```
                build_index                                search / evaluate
corpus file ──> tokenizer ──> in-memory index ──> index writer ──> index folder ──> DiskIndex ──> BM25 ──> top K
(one doc         (terms)       (one per thread,     (raw or vbyte)     on disk        (pread or
 per line)                      then merged)                                           mmap)
```

There are three programs:

- build_index reads the corpus, builds the index in memory, and writes it to a folder.
- search opens a saved index and runs one query, or lets you type queries one at a time.
- evaluate opens a saved index, runs a whole query file, and reports quality and speed.

All the real code is in src/ and is shared by the three programs and the tests. The key piece is the `Index` interface in src/index.h. It has four functions: the number of documents, the document lengths, the average document length, and `postings(term, out)`, which fills `out` with a term's posting list. Both `InMemoryIndex` and `DiskIndex` implement it, and the BM25 code only ever talks to the interface. That's what lets the tests run the same queries against every kind of index and compare the answers.

## 3. Tokenizing

The tokenizer (src/tokenizer) is deliberately simple:

- ASCII letters get lowercased and ASCII digits are kept. Every other byte, including punctuation, whitespace, and anything outside ASCII, splits terms. So "re-entry" becomes "re" and "entry", and "3D" becomes "3d".
- Stopwords get removed. The default list is data/stopwords.txt, and `--stopwords none` turns that off.
- There's no stemming.

When an index gets written, a copy of the stopword list goes into the index folder. Opening an index loads that copy, so queries are always tokenized the same way the documents were, even if data/stopwords.txt changes later.

## 4. Building the index

The corpus format is one document per line, and a document's id is its line number starting at 0. `InMemoryIndex` (src/inmemory_index) holds:

- a hash map from term to term id
- the list of terms, in the order they were first seen
- one posting list per term, where a posting is `{u32 doc id, u32 term frequency}`
- every document's length in tokens, and the total number of tokens

Adding a document tokenizes the line, counts how many times each term appears, and appends one posting to each of those terms' lists. Documents are added in doc id order, so every posting list comes out sorted by doc id without any sorting step. Everything later on depends on that.

The build step prints how long it spent reading lines, tokenizing, and inserting postings. For AP News on one thread, those three are about 1.2 s, 2.7 s, and 2.5 s, so tokenizing costs about as much as building the index itself.

## 5. Building with threads

With `--threads N`, the build (src/parallel_build) works like this:

1. **Split the corpus.** `split_corpus` (src/corpus) divides the file into N byte ranges of about the same size. Each split point gets moved forward to just after the next newline, so a chunk always starts at the beginning of a line and no document gets cut in half. The split points never move backwards, so a single very long line just makes some chunks empty instead of breaking anything.
2. **Build the pieces.** Each thread builds a completely separate `InMemoryIndex` for its chunk, with doc ids starting at 0. The main thread does chunk 0 itself instead of sitting idle. Thread i only ever writes to slot i of the results arrays, so threads never touch the same data and there are no locks. If a thread hits an error, it catches the exception and saves it, and the main thread rethrows it after all the threads have joined. (An exception that escapes a `std::thread` would otherwise kill the whole program.)
3. **Merge.** `InMemoryIndex::merge` combines the pieces in chunk order, in two passes:
   - Pass 1 walks the pieces in order and gives every term its id in the merged index. Because it goes in chunk order, terms get ids in the same first-seen order a one-thread build would give them. This pass also adds up how long each merged posting list will be.
   - Pass 2 copies the postings over, adding each piece's doc id offset (the number of documents in all the earlier pieces). Each list gets reserved at its full final size the first time it's touched, so it's only allocated once. Since piece k's documents all come after piece k-1's, appending in piece order keeps every list sorted. After a piece is copied, its memory gets freed.

The merged index is exactly the same as the one-thread index: same term ids, same lists, same document lengths. So the files written to disk are byte for byte identical no matter how many threads built them, and there's a test that checks that.

The cost is memory. During the merge, the pieces and the merged index both exist, so peak memory roughly doubles (346 MiB with one thread, 650 to 711 MiB with more). The merge itself is single threaded, which limits the speedup (see [section 12](#121-building-with-threads)).

## 6. The on-disk format

An index is a folder with five files. The exact layout is documented in src/disk_format.h. This is version 2 of the format, and all integers are little endian.

| file | contents |
|---|---|
| header.bin | 40 bytes: magic `LREIDX01` (8 bytes), u32 version (2), u32 codec (0 = raw, 1 = vbyte), u32 number of documents, u32 number of terms, u64 total tokens, u64 size of postings.bin |
| doclens.bin | u32 length of every document, in doc id order |
| lexicon.bin | one entry per term, sorted by term: u32 term length, the term's bytes, u32 document frequency, u64 offset into postings.bin, u64 number of bytes |
| postings.bin | every posting list back to back, in lexicon order |
| stopwords.txt | the stopword list the index was built with |

A few decisions worth explaining:

- **The lexicon stores a byte offset and a byte length for every list.** That means any posting list can be read with exactly one request and no searching, whatever codec it uses.
- **Terms are written in sorted order.** The in-memory term order depends on which document a term first showed up in, so sorting makes the output not depend on that. The same corpus always gives identical files, which the thread test relies on.
- **header.bin is written last,** and an old one gets deleted before anything else is written. If a build gets interrupted, the folder won't have a valid header pointing at half-written files.
- **The header has a version and a codec field.** Version 1 didn't have the codec field. Opening a version 1 index fails with a message saying to rebuild it, instead of misreading the file.

### What gets checked when an index is opened

`DiskIndex` (src/disk_index) loads the header, document lengths, and lexicon into memory when it opens an index. They're small (about 7.6 MiB for AP News). postings.bin stays on disk. Opening fails with a clear error if:

- the magic is wrong, the version isn't 2, the codec isn't 0 or 1, or header.bin isn't exactly 40 bytes
- doclens.bin isn't exactly 4 bytes per document
- a lexicon entry is cut off, or there are extra bytes after the last one
- a raw list isn't exactly 8 bytes per posting, or a vbyte list isn't between 2 and 10 bytes per posting
- a list's offset and length go past the end of postings.bin
- postings.bin isn't the size the header says

Doing these checks once at open time means the query code can trust every offset and length in the lexicon.

## 7. Compressing posting lists

With `--codec vbyte`, posting lists are stored in a compressed form (src/codec). There are two ideas:

**Store doc id gaps instead of doc ids.** Since a list is sorted, each doc id gets replaced by the difference from the one before it. The first posting keeps its actual doc id. For a common term, most gaps are tiny. For example, doc ids 5, 8, 135, 136 become 5, 3, 127, 1.

**Write every number in as few bytes as it needs.** Variable byte encoding splits a number into 7 bit chunks, lowest chunk first, and writes one chunk per byte. The 8th (high) bit of each byte is 1 if more bytes follow and 0 on the last byte. A number under 128 takes 1 byte, under 16,384 takes 2 bytes, and so on, up to 5 bytes for the largest 32 bit number. For example, 300 is binary 10 0101100, so it's written as 0xAC (0101100 with the high bit set) followed by 0x02 (10).

Each posting becomes a (gap, term frequency) pair, so it takes 2 to 10 bytes instead of always 8. Term frequencies are almost always small too. On AP News, the average posting shrinks from 8 bytes to 2.23 bytes.

The raw format doesn't need decoding at all. On disk, a raw posting has the same layout as the `Posting` struct in memory, so the bytes get copied straight into the output list.

### The decoder doesn't trust its input

A corrupt file shouldn't be able to make the decoder read past its buffer or quietly return garbage. So the decoder throws an error if:

- a number says more bytes follow but the list has run out of bytes
- a number is too big for 32 bits (a 5th byte with more than 4 bits set, or a 6th byte)
- a gap is 0 after the first posting, which would mean a repeated doc id
- adding up the gaps goes past the largest 32 bit doc id (the sum is kept in 64 bits so it can't wrap around to a small number)
- the bytes decode to the wrong number of postings, or there are bytes left over

## 8. Reading posting lists: pread vs mmap

`DiskIndex` can read posting lists two ways. You pick with `--io` on search and evaluate.

**pread** (the default): for each query term, look up the term in the lexicon, then call `pread` once to read exactly that list's bytes at its offset. Raw lists get read straight into the output list, while vbyte lists get read into a reusable buffer and then decoded. The read loops in case `pread` returns fewer bytes than asked for, and it retries if it gets interrupted by a signal.

**mmap**: when the index is opened, all of postings.bin gets mapped into the process's address space as read only. That doesn't read anything yet, it just reserves addresses. When a query touches a posting list, the first access to each page causes a page fault, and the OS loads that page from the file (or from its cache, if it's already there). Raw lists get copied out of the mapping, while vbyte lists get decoded directly from it with no copy at all.

The index keeps count of how many bytes of postings it has read and how many `pread` calls it made. evaluate also reads the process's page fault counts with `getrusage` before and after every query. Minor faults are pages that were already in memory and just had to be connected to the process. Major faults are pages that had to be read from the disk.

## 9. Ranking with BM25

src/bm25 implements standard BM25:

```
score(d, q) = sum over query terms t of  qtf(t) * idf(t) * tf(t,d) * (k1 + 1) / (tf(t,d) + k1 * (1 - b + b * len(d) / avg_len))
idf(t)      = ln(1 + (N - df(t) + 0.5) / (df(t) + 0.5))
```

where N is the number of documents, df(t) is how many documents contain t, and qtf(t) is how many times t appears in the query.

It scores term at a time. There's an array with one score slot per document, and it gets reused across queries. For each query term, it fetches the posting list and adds that term's contribution to every document on it. It also keeps a list of which documents got touched, so afterwards it only has to look at (and reset) those instead of the whole array. Then `std::partial_sort` picks the top K.

Getting identical scores across every kind of index takes two details:

- **The query terms always get processed in the same order.** They're sorted first, which also groups repeated terms so each distinct term gets scored once. Floating point addition isn't associative, so adding the same numbers in a different order can change the last bit of a score. A fixed order, plus every index returning the same postings in the same order, means the sums come out identical.
- **Ties get broken by doc id,** with the lower doc id first. That way two documents with the same score always come out in the same order.

## 10. Evaluation and timing

evaluate reports MAP, nDCG@10, and P@10 (src/metrics). Any relevance grade above 0 counts as relevant for MAP and P@10, and nDCG uses the actual grades.

For speed, each query gets timed on its own with a steady clock. The time covers everything a real query does: tokenizing it, reading its posting lists, scoring, and picking the top K. Opening the index, which loads the lexicon and document lengths, isn't timed. The page fault counts get read outside the timed part, so the `getrusage` call doesn't add to the latency. evaluate prints the mean, median (p50), 95th percentile (p95), and maximum latency, plus queries per second. `--warmup N` runs every query N times first without timing it, so the timed run sees a warm cache. `--run FILE` writes the results in TREC format, which is how I compare two runs.

## 11. Testing

`make test` runs 869 checks in tests/run_tests.cpp. There are small unit tests for the tokenizer, stopword loading, posting lists, BM25 (checked against the formula worked out by hand), tie breaking, and the evaluation metrics. The tests I lean on the most are the ones that compare whole systems against each other:

- **Every kind of index gives the same answers.** The Cranfield index gets built in memory, then written to disk with each codec and read with each I/O mode. All 225 queries run on every combination, and the top 100 results (documents, order, and exact scores) have to match the in-memory index.
- **Threads don't change the index.** Cranfield gets built and written with 1, 2, 3, 4, and 7 threads, with both codecs, and the files have to be byte for byte identical to the one-thread files. Another test builds from 1, 2, 3, 8, and 50 chunks and checks the merged index against the normal one term by term.
- **Splitting works on awkward files.** A file with a blank line, a Windows line ending, and no newline at the end gets split into every number of chunks from 1 to 12, and reading the chunks back has to give exactly the original lines.
- **Corruption gets caught.** A truncated postings.bin, a missing index, and an old version 1 header all have to fail with an error. The vbyte decoder gets fed broken bytes (cut off values, values too big for 32 bits, a gap of 0, doc ids past 32 bits, extra or missing bytes) and has to reject every one.
- **Known values.** Variable byte encoding gets checked against hand-computed bytes, like 300 becoming 0xAC 0x02.

On the bigger dataset, scripts/bench.sh saves the full top 1,000 results for all 100 AP News queries from every codec, I/O mode, and warm or cold run, and checks that the run files are identical. They were.

I also ran the tests under AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer (the README has the commands), and they came back clean. A fresh clone builds with no warnings and passes on macOS (Apple clang), Ubuntu 22.04 (g++ 11, on both ARM and x86-64), and Ubuntu 24.04 (g++ 13 and clang 18).

## 12. Experiments and results

**Setup.** All numbers come from scripts/bench.sh, run on December 7, 2026 on my laptop: an Apple M2 Pro (8 performance cores and 4 efficiency cores), 16 GB of RAM, and the built-in SSD, on macOS. The dataset is AP News (164,465 documents, about 440 MB of text, 229,388 unique terms, about 30 million postings) with its 100 queries, getting the top 1,000 results each. MAP and the other quality numbers use the 99 queries that have relevance judgments, and the speed numbers use all 100. Every experiment ran 3 times, and I report the median. The CSVs, the full logs, and a summary are in [results/apnews/](../results/apnews/).

To reproduce them, put AP News in data/apnews/ and run `./scripts/bench.sh`, or `COLD=1 ./scripts/bench.sh` to include the cold cache runs.

### 12.1 Building with threads

| threads | build | speedup | chunk phase | merge | fastest / slowest thread | peak memory |
|---|---|---|---|---|---|---|
| 1 | 6.42 s | 1.00x | 6.42 s | 0 s | 6.42 / 6.42 s | 346 MiB |
| 2 | 3.53 s | 1.82x | 3.37 s | 0.17 s | 3.37 / 3.37 s | 661 MiB |
| 4 | 1.96 s | 3.28x | 1.77 s | 0.18 s | 1.76 / 1.77 s | 650 MiB |
| 8 | 1.16 s | 5.53x | 0.94 s | 0.23 s | 0.91 / 0.94 s | 678 MiB |
| 12 | 1.10 s | 5.82x | 0.86 s | 0.24 s | 0.76 / 0.86 s | 711 MiB |

(The build time doesn't include writing the files, which takes about 0.2 s no matter how many threads there are.)

**The parallel part scales well.** With 8 threads, the chunk phase is 6.8x faster than one thread, and every thread finishes within 3% of the others. It's not quite 8x, because each thread takes about 15% longer than an eighth of the one-thread time. That's probably from the threads sharing memory bandwidth and the memory allocator, and the cores running at lower clock speeds when they're all busy, but I didn't profile it to be sure.

**The serial merge is what holds it back.** It's Amdahl's law: the merge takes about 0.23 s no matter how many threads there are, and at 8 threads that's 20% of the total. Even if the chunk phase got infinitely fast, the build couldn't go below 0.23 s. The merge also gets a little slower with more threads (0.17 s to 0.24 s), because there are more pieces whose terms have to be looked up and combined.

**Going from 8 to 12 threads barely helps (5.53x to 5.82x).** The M2 Pro's last 4 cores are efficiency cores, which are slower. You can see it in the spread between the fastest and slowest thread. At 8 threads it's 0.91 vs 0.94 s, but at 12 threads it's 0.76 vs 0.86 s. Every chunk is the same size, so the threads on slower cores finish last, and the chunk phase can only end when its slowest thread does.

**Threads cost memory.** Any build with more than one thread peaks at about twice the one-thread memory, since the pieces and the merged index are both alive during the merge.

### 12.2 Raw vs compressed posting lists

| codec | whole index | postings.bin | bytes per posting | build | write |
|---|---|---|---|---|---|
| raw | 235.3 MiB | 227.7 MiB | 8.00 | 1.09 s | 0.23 s |
| vbyte | 71.0 MiB | 63.4 MiB | 2.23 | 1.15 s | 0.28 s |

(Both built with 12 threads.)

The posting lists get 3.6x smaller, and the whole index gets 3.3x smaller. The other files (lexicon, document lengths, stopwords) don't change, so they make up a bigger share of the compressed index. Compression barely costs anything at build time: about 5% more build time and 0.05 s more to write.

### 12.3 Query speed

| codec | I/O | cache | mean | p50 | p95 | queries/s | postings read | pread calls | major faults |
|---|---|---|---|---|---|---|---|---|---|
| raw | pread | warm | 0.44 ms | 0.29 ms | 1.29 ms | 2,269 | 42.2 MiB | 372 | 0 |
| raw | mmap | warm | 0.43 ms | 0.29 ms | 1.25 ms | 2,308 | 42.2 MiB | 0 | 0 |
| vbyte | pread | warm | 0.65 ms | 0.38 ms | 2.16 ms | 1,531 | 10.6 MiB | 372 | 0 |
| vbyte | mmap | warm | 0.65 ms | 0.39 ms | 2.13 ms | 1,546 | 10.6 MiB | 0 | 0 |
| raw | pread | cold | 1.10 ms | 0.98 ms | 2.15 ms | 910 | 42.2 MiB | 372 | 0 |
| raw | mmap | cold | 1.40 ms | 1.27 ms | 3.02 ms | 716 | 42.2 MiB | 0 | 1,221 |
| vbyte | pread | cold | 1.30 ms | 1.08 ms | 2.93 ms | 772 | 10.6 MiB | 372 | 0 |
| vbyte | mmap | cold | 1.32 ms | 1.10 ms | 3.16 ms | 756 | 10.6 MiB | 0 | 494 |

"Postings read" and "pread calls" are totals for all 100 queries. Warm means 3 untimed passes over the queries first, so the whole index is in the OS page cache. Cold means the page cache got emptied (`sudo purge`) right before the run, with no warmup, so each posting list comes off the SSD the first time it's used. MAP was 0.2139 in every row, and every row returned exactly the same ranked results.

**When warm, compression makes queries slower.** vbyte reads 4x fewer bytes, but every posting has to be decoded, and that's slower than copying raw bytes. The mean goes from 0.44 to 0.65 ms (48% slower), and p95 goes from 1.29 to 2.16 ms. The slowest queries slow down the most, because they're the ones with long posting lists for common terms, and decoding time grows with list length.

**When warm, pread and mmap are tied.** The data is already in memory either way. pread costs a system call per term (about 3.7 per query), but that's tiny next to scoring thousands of postings. mmap saves the call, but raw lists still get copied out of the mapping.

**When cold, pread beats mmap for raw lists (1.10 vs 1.40 ms).** pread asks the OS for a whole posting list in one request (about 116 KiB on average). With mmap, the OS only finds out what's needed one page fault at a time, and those 1,221 major faults average about 35 KiB each. More, smaller requests mean more waiting on the SSD. With vbyte, the lists are smaller, so mmap needs fewer faults (494), and the two end up almost tied (1.30 vs 1.32 ms).

**Compression didn't make cold queries faster either, which surprised me.** I expected reading 4x fewer bytes from disk to win when the cache is cold. But with pread, going cold added about the same time for both codecs: 0.66 ms per query for raw and 0.64 ms for vbyte. Since both make the same 372 reads, this suggests the cold cost on this SSD comes from the number of reads, not how many bytes each one moves. A modern laptop SSD can move hundreds of KiB in about the time it takes to answer one request. On a slower disk, or with an index too big for memory where reads miss the cache all the time, I'd expect compression to win. (The cold runs also skip the warmup, so the scoring arrays get touched for the first time, which shows up as about 700 minor page faults. That costs around a millisecond in total across 100 queries, which is small next to the disk time.)

**So which setup is best?** On this machine, with an index that fits in memory, raw postings with either I/O mode are fastest. vbyte is the better trade if disk space or memory is tight, since it's 3.3x smaller and only costs a fraction of a millisecond per query. For cold reads, pread is the safer choice, because it asks for whole posting lists at once.

## 13. Limitations and ideas for later

Things that are limited on purpose, or that I didn't get to:

- **The merge is single threaded.** It's now the biggest serial part of the build. The terms could be split into ranges and merged by several threads, since each merged list only depends on the same term's lists in each piece.
- **The whole index has to fit in memory while it's being built,** and with threads it needs about twice that. A bigger collection would need to write partial indexes to disk and merge them from there.
- **DiskIndex isn't thread safe,** because it reuses one read buffer and keeps counters. Running queries on several threads would need one buffer per thread (or one DiskIndex per thread).
- **No dynamic pruning.** Every posting of every query term gets scored. Methods like WAND or MaxScore skip documents that can't make the top K, which would help most on exactly the long-list queries that make p95 high.
- **No stemming, phrases, or field weighting.** The ranking was kept simple on purpose, so quality numbers are just a baseline.
- **Little endian only.** Raw postings get copied straight from disk into memory, so a big endian machine would read them wrong. That covers every Mac and PC from the last decade, so I didn't add byte swapping.
- **32 bit doc ids,** so an index tops out at about 4 billion documents. The merge checks for this.
- **The checks catch broken files, not every possible corruption.** They make sure every list is the right size and sits inside postings.bin, and that vbyte data decodes cleanly. But nothing compares the doc ids inside a list to the number of documents, so if the bytes of a posting list got changed on disk, a bad doc id could crash a search. Catching that would take a check on every posting or a checksum on postings.bin.
- **Cold cache results are from one machine with a fast SSD.** "Cold" also only means cold at the start of the run. Later queries that share terms with earlier ones find those lists already cached, which is realistic but means not every query is fully cold.
