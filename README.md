# Local Retrieval Engine

A text search engine written from scratch in C++17: tokenizer, inverted
index, persistent on-disk index, and BM25 ranking with top-K retrieval.

The ranking model is deliberately standard. The point of the project is the
systems layer underneath it: the engine is a controlled test bed for
comparing how index storage, I/O, compression, and concurrency choices affect
speed, memory, and index size, while the retrieval results stay exactly the
same.

CS 410 (Text Information Systems) course project, Fall 2026.

## Status

**Working now (baseline):**

- Tokenizer (lowercasing, alphanumeric terms, stopword removal)
- Single-threaded in-memory index construction
- Persistent binary index on disk (lexicon + document lengths + posting lists)
- Query-time posting list reads with `pread(2)`
- BM25 ranking, top-K selection with deterministic tie-breaking
- Evaluation: MAP, nDCG@10, P@10, query latency (mean / p50 / p95), I/O counters
- Test suite, including a check that the on-disk index returns bit-identical
  results to the in-memory reference index

**Next:** see [Roadmap](#roadmap).

## Quick start

Requirements: a C++17 compiler (clang++ or g++) and `make`, on macOS or
Linux. The disk index uses POSIX `pread`, so on Windows use WSL. There are no
other dependencies.

```bash
make             # builds bin/build_index, bin/search, bin/evaluate, bin/run_tests
make test        # runs the test suite
./scripts/demo.sh  # build + test + index Cranfield + evaluate + example query
```

The Cranfield collection is included in `data/`, so the demo works right
after cloning.

## Usage

### Build an index

```bash
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield
```

| Option | Meaning |
|---|---|
| `--corpus FILE` | Line corpus: one document per line; doc id = line number |
| `--out DIR` | Index directory to create |
| `--stopwords FILE` | Stopword list (default `data/stopwords.txt`; `none` keeps every term) |

It prints corpus and index statistics, build time broken down into reading,
tokenizing, and inserting, index size on disk, and peak memory.

### Search

```bash
# one query
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat \
  --k 5 --query "heat transfer in hypersonic boundary layers"

# interactive: one query per line, empty line or Ctrl-D to quit
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat
```

| Option | Meaning |
|---|---|
| `--index DIR` | Index built by `build_index` |
| `--query TEXT` | Run one query and exit (omit for interactive mode) |
| `--k N` | Number of results (default 10) |
| `--corpus FILE` | Original corpus, used only to print result snippets |
| `--k1 X`, `--b X` | BM25 parameters (default 1.2 and 0.75) |

### Evaluate

```bash
./bin/evaluate --index indexes/cranfield \
  --queries data/cranfield/cranfield-queries.txt \
  --qrels data/cranfield/cranfield-qrels.txt \
  --run runs/cranfield-bm25.txt
```

| Option | Meaning |
|---|---|
| `--queries FILE` | One query per line |
| `--qrels FILE` | Judgments: `query_id doc_id grade` per line |
| `--depth N` | Results retrieved per query (default 1000) |
| `--qid-start N` | Query id of the first line (default: smallest id in the qrels) |
| `--warmup N` | Untimed passes over all queries before measuring (default 0) |
| `--run FILE` | Also write a TREC-format run file |
| `--k1 X`, `--b X` | BM25 parameters |

Two run files from different index back ends can be compared with `diff`. If
a change only affects storage, they must be identical.

## How it works

```
line corpus ──► Tokenizer ──► InMemoryIndex ──► write_index ──► index directory
                                                                 │
query ──► Tokenizer ──► Bm25Searcher ──► Index interface ◄── DiskIndex (pread)
                              │
                              └──► top-K results ──► metrics / output
```

| File | Role |
|---|---|
| `src/tokenizer.*` | Lowercases ASCII, splits on anything that is not `[a-z0-9]`, removes stopwords |
| `src/inmemory_index.*` | Builds posting lists in RAM. Documents arrive in id order, so lists are sorted for free; term frequencies come from sorting each document's term ids |
| `src/index_writer.*` | Serializes an in-memory index to the on-disk format |
| `src/disk_index.*` | Opens an index directory: loads the lexicon and doc lengths, then reads posting lists from `postings.bin` with `pread` on demand |
| `src/index.h` | The `Index` interface that the searcher depends on; every storage back end implements it |
| `src/bm25.*` | Term-at-a-time BM25 with a dense score accumulator and partial-sort top-K |
| `src/metrics.*` | Average precision, P@k, nDCG@k |
| `src/corpus.*` | Line corpus streaming, random access for snippets, query and qrels loading |
| `apps/*.cpp` | The three command-line programs |
| `tests/run_tests.cpp` | Unit and integration tests |

### On-disk index format (version 1)

An index is a directory:

| File | Contents |
|---|---|
| `header.bin` | Magic `LREIDX01`, version, number of docs, number of terms, total tokens, size of `postings.bin` |
| `doclens.bin` | `u32` length of every document |
| `lexicon.bin` | Per term, sorted: `u32` length, term bytes, `u32` df, `u64` offset and `u64` byte length of its posting list |
| `postings.bin` | All posting lists back to back; each posting is `u32` doc id + `u32` tf |
| `stopwords.txt` | Stopword list used at build time, so queries are tokenized the same way |

Integers are little-endian. The lexicon and document lengths are loaded into
memory when the index is opened. Posting lists stay on disk, and one query
term costs one hash lookup plus one `pread`. `header.bin` is written last, so
an interrupted build never looks like a complete index. Corrupt or truncated
files are detected when the index is opened. The full layout is documented in
[`src/disk_format.h`](src/disk_format.h).

### Ranking

BM25 with idf = ln(1 + (N − df + 0.5) / (df + 0.5)) and the standard
term-frequency normalization. Query terms are processed in a fixed (sorted)
order and ties are broken by doc id, so results are deterministic down to the
last bit of the score. That property is what makes the storage experiments
trustworthy: a faster back end that changes the results fails the tests.

## Baseline results

Measured 2026-11-22 on an Apple M2 Pro (12 cores, 16 GB RAM), macOS, with
`-O2`, a single thread, BM25 k1 = 1.2 and b = 0.75, 1000 results per query, and
no stemming.

| | Cranfield | AP News |
|---|---|---|
| Documents | 1,400 | 164,465 |
| Corpus size | 1.4 MiB | 436.6 MiB |
| Unique terms | 7,200 | 229,388 |
| Postings | 87,964 | 29,843,474 |
| Build time (in memory) | 0.02 s | 6.9 s (24K docs/s) |
| Index size on disk | 0.9 MiB | 235.3 MiB |
| Peak memory while building | 4.2 MiB | 355.6 MiB |
| MAP | 0.2788 | 0.2139 |
| nDCG@10 | 0.3407 | 0.3917 |
| P@10 | 0.2240 | 0.3687 |
| Query latency p50 / p95 | 0.04 / 0.07 ms | 0.29 / 1.28 ms (warm) |

On AP News, build time splits roughly evenly between tokenizing (2.7 s) and
inserting into the index (2.9 s), with 1.3 s spent reading lines. Latency is
dominated by queries with common terms: one AP News query pass reads 42 MiB of
postings.

## Testing

```bash
make test
```

The tests cover the tokenizer rules, stopword loading, posting list
construction, BM25 scores against a hand-written formula, deterministic
tie-breaking, disk round-trips, corruption detection, and the evaluation
metrics. The last test builds the Cranfield index both in memory and on disk
and checks that all 225 queries return the same top 100 documents with
bit-identical scores.

## Roadmap

Each step changes one systems component and keeps the corpus, queries, and
ranking fixed, so the measured difference comes from that component alone.

1. **Posting list compression**: d-gaps + variable-byte encoding vs. the
   current raw 8-byte postings. Measure index size, bytes read per query,
   decode cost, and latency.
2. **Parallel index construction**: per-thread partial indexes merged at the
   end vs. the single-threaded baseline. Measure speedup at 1/2/4/8 threads,
   merge cost, and peak memory.
3. **Memory-mapped postings** (if time permits): `mmap` vs. `pread`, warm and
   cold page cache.
4. Benchmark scripts that produce the comparison tables, plus a design write-up.

## Repository layout

```
apps/      command-line programs (build_index, search, evaluate)
src/       engine library
tests/     test suite
scripts/   demo.sh (Cranfield end to end), apnews.sh (AP News)
data/      Cranfield collection, stopword list, data formats (AP News not included)
```
