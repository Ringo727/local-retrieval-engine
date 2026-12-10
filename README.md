# Local Retrieval Engine

This is my CS 410 (Text Information Systems) course project for Fall 2026. It's a search engine I wrote from scratch in C++. It builds an inverted index, saves it to disk, and ranks documents with BM25.

I was more interested in the systems side than the ranking side, so BM25 stays the same the whole time. What changes is the stuff underneath it: how posting lists are stored, compressed, and read from disk, and how the index gets built with threads. I measured how each of those affects speed, memory, and index size. The search results never change, only the performance, and the tests check that.

There's a longer write-up in [docs/implementation.md](docs/implementation.md).

## What it does

- Tokenizes text (lowercases it, splits on anything that isn't a letter or number, and removes stopwords)
- Builds an inverted index with one thread or several
- Saves the index to disk in my own binary format
- Stores posting lists either raw (8 bytes per posting) or compressed with variable byte encoding (about 2.2 bytes per posting)
- Reads posting lists at query time with either pread or mmap
- Ranks with BM25 and returns the top K
- Evaluates with MAP, nDCG@10, and P@10, and reports query latency, bytes read, and page faults

## Building and running

You need git, a C++17 compiler, and make, and nothing else. I tested it on macOS and on Linux (Ubuntu 22.04 and 24.04, with g++ and clang). On Windows you'd need WSL, since it uses pread and mmap.

If you don't have those yet:

- macOS: run `xcode-select --install`
- Ubuntu or Debian (or WSL): run `sudo apt update && sudo apt install git g++ make`

Then run these from a terminal:

```bash
git clone https://github.com/Ringo727/local-retrieval-engine.git
cd local-retrieval-engine
make
make test
./scripts/demo.sh
```

The demo builds everything, runs the tests, indexes Cranfield (it's included in the repo), and runs all 225 Cranfield queries. Then it builds a compressed index with 4 threads, runs the queries again using mmap, and checks that both runs got the same results. It ends with one example search.

If everything worked, make test ends with `869 checks, 0 failures`, and near the end the demo prints `identical: same documents, same order, same scores` followed by 5 search results about heat transfer. The whole thing takes about 15 seconds.

## Using the tools

The programs end up in bin/. Run any of them with --help to see all the options.

Build an index. The corpus has one document per line, and the doc id is the line number.

```bash
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield
```

Options: --codec raw|vbyte (default raw), --threads N (default 1), and --stopwords FILE (or --stopwords none to keep every word).

Search it:

```bash
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat --k 5 --query "heat transfer in hypersonic boundary layers"
```

If you leave off --query, it lets you type queries one at a time. Enter an empty line to quit. --corpus is only used to show a preview of each result. --io pread|mmap picks how posting lists get read.

Run all the queries and score them:

```bash
./bin/evaluate --index indexes/cranfield --queries data/cranfield/cranfield-queries.txt --qrels data/cranfield/cranfield-qrels.txt
```

Options:

- --io pread|mmap
- --warmup N runs the queries N times first without timing them
- --run FILE saves the results in TREC format
- --k1 and --b set the BM25 parameters (default 1.2 and 0.75)
- --depth sets the number of results per query (default 1000)

There are also three scripts:

- scripts/demo.sh is the demo above.
- scripts/apnews.sh indexes and evaluates AP News, if you have it. You can set THREADS, CODEC, IO, and WARMUP, like `THREADS=8 CODEC=vbyte IO=mmap ./scripts/apnews.sh`.
- scripts/bench.sh runs all the benchmarks and saves the results to results/apnews/. `DATASET=cranfield ./scripts/bench.sh` runs it on Cranfield instead. `COLD=1` adds cold cache runs, which need sudo.
- scripts/memlimit.sh tests what happens when the index doesn't fit in memory, by running the queries in Docker containers with memory limits. It needs Docker and AP News, takes about 30 minutes, and saves its results to results/apnews/memlimit.md.

## How it works

This is the short version. The details are in docs/implementation.md.

To build an index, each line of the corpus is treated as a document. The tokenizer splits it into terms, and a posting (the doc id and how many times the term shows up) gets added to each term's list. With --threads N, the corpus gets split into N chunks at line boundaries, and each thread builds its own index for its chunk. Then the pieces get merged in order, with their doc ids shifted. The result is exactly the same as a single-threaded build.

The index on disk is a folder with header.bin, doclens.bin, lexicon.bin, postings.bin, and stopwords.txt. The lexicon has each term's offset and size in postings.bin. With vbyte, the posting lists store the gaps between doc ids, and every number gets written in as few bytes as it needs.

When you search, opening the index loads the lexicon and document lengths into memory, and the posting lists stay on disk. Each query term's list gets read with one pread call, or through the mmap'd file. BM25 adds up each term's score for every document in its list, then picks the top K. Query terms always get processed in the same order and ties go to the lower doc id, so the scores are exactly the same no matter which options you use.

Where things are:

- src/tokenizer: splitting text into terms
- src/inmemory_index: building the index in memory and merging pieces
- src/parallel_build: building with threads
- src/index_writer and src/disk_format.h: writing the index, and the file layout
- src/codec: variable byte encoding
- src/disk_index: opening an index and reading posting lists with pread or mmap
- src/index.h: the interface both index types implement
- src/bm25: scoring and top K
- src/metrics: MAP, precision, and nDCG
- src/corpus: reading documents, queries, and qrels, and splitting the corpus
- apps/: build_index, search, and evaluate
- tests/: the tests
- scripts/: the demo, AP News, and benchmark scripts
- results/: the benchmark results

## Data

I'm using Cranfield and AP News, the same datasets from the CS 410 MPs. They already come with queries and relevance judgments in a one-document-per-line format, so I didn't have to spend time cleaning data. Only the data is reused. The engine code is all new (the MPs were in Python with Pyserini).

Cranfield is included. It's 1,400 short aeronautics abstracts with 225 queries.

AP News is the bigger one I used for the benchmarks. It's 164,465 news articles (about 440 MiB) with 100 queries, and 99 of the queries have relevance judgments. It isn't in the repo because it's too big for GitHub and the articles aren't mine to share. CS 410 students already have it from the MPs. If you have it, put it in data/apnews/ and run ./scripts/apnews.sh. More details are in data/README.md.

## Results

I measured these on December 7, 2026 on my laptop (Apple M2 Pro with 8 performance and 4 efficiency cores, 16 GB RAM) using scripts/bench.sh. Each number is the median of 3 runs. The full tables are in results/apnews/summary.md.

Search quality is the same for every option (there's no stemming):

| dataset | docs | MAP | nDCG@10 | P@10 |
|---|---|---|---|---|
| Cranfield | 1,400 | 0.279 | 0.341 | 0.224 |
| AP News | 164,465 | 0.214 | 0.392 | 0.369 |

Building AP News with threads:

| threads | build time | speedup | peak memory |
|---|---|---|---|
| 1 | 6.42 s | 1.00x | 346 MiB |
| 2 | 3.53 s | 1.82x | 661 MiB |
| 4 | 1.96 s | 3.28x | 650 MiB |
| 8 | 1.16 s | 5.53x | 678 MiB |
| 12 | 1.10 s | 5.82x | 711 MiB |

The speedup levels off after 8 threads for two reasons: the merge at the end is single-threaded (about 0.23 s), and the last 4 cores are slower efficiency cores. Peak memory roughly doubles with threads, since the pieces and the merged index are both in memory during the merge.

On AP News, the index is 235 MiB raw vs 71 MiB with vbyte (8.00 vs 2.23 bytes per posting).

Query speed on AP News (the mean per query over 100 queries, top 1000 results, one thread):

| codec | I/O | warm | cold |
|---|---|---|---|
| raw | pread | 0.44 ms | 1.10 ms |
| raw | mmap | 0.43 ms | 1.40 ms |
| vbyte | pread | 0.65 ms | 1.30 ms |
| vbyte | mmap | 0.65 ms | 1.32 ms |

Warm means the index was already in the page cache. Cold means I cleared the cache right before the run. Basically, vbyte saves a lot of space, but decoding makes warm queries slower. pread and mmap are the same when warm. When cold, pread wins, since it reads a whole posting list at once instead of page by page. Compression didn't make cold queries faster on my SSD either.

All of that is with the whole index fitting in memory, though, which is the easy case for an uncompressed index. To see what happens when it doesn't fit, scripts/memlimit.sh runs the queries in a Linux container (Docker) with a memory limit, so only part of the index can stay cached. It uses 2,000 queries made from random words in random documents, since the 100 real queries only touch about 30 MiB of the index. The 2,000 queries touch about 167 MiB of the raw index and 66 MiB of the vbyte one. The disk is capped at 125 MiB/s, which is the default speed of a basic AWS cloud disk.

Mean time per query (ms) with different memory limits:

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 0.44 | 0.43 | 0.49 | 0.48 |
| 192 MiB | 0.52 | 0.88 | 0.49 | 0.47 |
| 128 MiB | 0.57 | 2.78 | 0.49 | 0.48 |
| 96 MiB | 0.66 | 4.05 | 0.48 | 0.49 |
| 64 MiB | 1.24 | 5.51 | 0.59 | 1.30 |

Once the raw index stops fitting, it has to keep reading from the disk and slows down, while the vbyte index still fits down to 96 MiB and stays at the same speed. Below that it slows down a little too, but at 64 MiB vbyte with pread is still about 2x faster than raw. So compression does pay off once the index is bigger than the memory you have.

mmap does really badly when memory is tight. It reads 3 to 5 times more from the disk than pread does, because the OS reads extra pages around each page fault and then throws them out before they get used. At 128 MiB, raw with mmap is about 5x slower than raw with pread. The full tables, including runs without the disk cap, are in results/apnews/memlimit.md.

## Tests

make test runs 869 checks. The main ones build the Cranfield index every possible way (in memory, on disk, both codecs, both I/O modes, different thread counts) and check that the results, and even the index files themselves, come out exactly the same. There are also tests for the tokenizer, BM25 against scores worked out by hand, the metrics, variable byte encoding, splitting the corpus, and catching corrupted index files.

To run them with sanitizers (the builds go in build/asan and build/tsan, so they don't mess with the normal build):

```bash
make BUILD=build/asan BIN=build/asan/bin CXXFLAGS="-std=c++17 -O1 -g -fsanitize=address,undefined" LDFLAGS="-pthread -fsanitize=address,undefined" test
make BUILD=build/tsan BIN=build/tsan/bin CXXFLAGS="-std=c++17 -O1 -g -fsanitize=thread" LDFLAGS="-pthread -fsanitize=thread" test
```

## Ideas for later

- Merging with multiple threads
- Stemming
- Skipping postings that can't make the top K (WAND or MaxScore)
- Running queries on multiple threads (DiskIndex isn't thread safe right now)
