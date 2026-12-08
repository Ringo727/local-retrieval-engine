# Local Retrieval Engine

This is my CS 410 (Text Information Systems) course project for Fall 2026. It's a search engine I wrote from scratch in C++. It builds an inverted index, saves it to disk, and ranks documents with BM25.

I'm more interested in the systems side than the ranking side, so BM25 stays the same the whole time. Instead, I changed one thing at a time underneath it (how posting lists are stored, how they're compressed, how they're read from disk, and how the index gets built with threads) and measured what happened to speed, memory, and index size. The search results never change, only the performance, and the tests check that.

There's a longer write-up of how everything works, how I tested it, and what the experiments showed in [docs/implementation.md](docs/implementation.md).

## Features

- Tokenizing text (lowercase, split on anything that isn't a letter or number, remove stopwords)
- Building the index with one thread or several. Each thread indexes its own chunk of the corpus, and then the pieces get merged.
- Saving the index to disk in my own binary format
- Two ways to store posting lists: raw (8 bytes per posting) or compressed with variable byte encoding (about 2.2 bytes per posting)
- Two ways to read posting lists at query time: pread or mmap
- BM25 ranking and returning the top K results
- An evaluate tool that reports MAP, nDCG@10, P@10, query latency, bytes read, and page faults
- A benchmark script that runs all the experiments and writes the result tables
- 869 test checks, including ones that make sure every option gives exactly the same results

## How to build and run

You just need a C++17 compiler and make. There are no other libraries to install. I've tested it on macOS (Apple clang) and Linux (Ubuntu 22.04 with g++ 11, and Ubuntu 24.04 with g++ 13 and clang 18). On Windows you'd need WSL, since it uses pread and mmap.

```bash
git clone https://github.com/Ringo727/local-retrieval-engine.git
cd local-retrieval-engine
make
make test
./scripts/demo.sh
```

The demo script builds everything, runs the tests, indexes the Cranfield dataset (it's included in the repo), and runs all 225 Cranfield queries. Then it builds a second index with compressed posting lists using 4 threads, runs the queries again reading with mmap, and checks that both runs returned exactly the same results. Last, it does one example search. The whole thing takes a few seconds after the build.

## Using the tools

The three programs end up in bin/. Running any of them with --help prints all of its options.

### build_index

```bash
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield
```

The corpus is one document per line, and a document's id is its line number (starting at 0). It prints how long each step took, how big the index is, and the peak memory. Options:

- --codec raw|vbyte picks how posting lists are stored (default raw)
- --threads N builds with N threads (default 1)
- --stopwords FILE uses a different stopword list, and --stopwords none keeps every word

### search

```bash
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat --k 5 --query "heat transfer in hypersonic boundary layers"
```

If you leave off --query, it lets you type queries one at a time. Press enter on an empty line to quit. The --corpus part is optional and is only used to print a preview of each result. --io pread|mmap picks how posting lists get read (default pread).

### evaluate

```bash
./bin/evaluate --index indexes/cranfield --queries data/cranfield/cranfield-queries.txt --qrels data/cranfield/cranfield-qrels.txt
```

This runs every query, scores the results against the relevance judgments, and reports MAP, nDCG@10, P@10, latency (mean, median, and 95th percentile), how much posting data got read, and page faults. Options:

- --io pread|mmap picks how posting lists get read (default pread)
- --warmup N runs all the queries N times first without timing them
- --run FILE saves the results in TREC format, so you can compare two runs
- --k1 and --b change the BM25 parameters (defaults are 1.2 and 0.75)
- --depth sets how many results to get per query (default 1000)

### Scripts

- scripts/demo.sh is the demo described above.
- scripts/apnews.sh indexes and evaluates AP News, if you have it (see Data below). The THREADS, CODEC, IO, and WARMUP environment variables change its settings, for example `THREADS=8 CODEC=vbyte IO=mmap ./scripts/apnews.sh`.
- scripts/bench.sh runs all the experiments 3 times each and writes CSVs, logs, and a summary.md to results/apnews/. `DATASET=cranfield ./scripts/bench.sh` does a quick run on Cranfield instead. `COLD=1 ./scripts/bench.sh` adds query runs where the OS page cache gets emptied first, which needs sudo.

## How it works

When you build an index, the corpus gets read one line at a time. Each line is one document, and its line number is its doc id. The tokenizer turns the line into terms, and each term gets added to that term's posting list. A posting is just the doc id and how many times the term shows up in that doc. Since documents come in order, the posting lists end up sorted by doc id without any extra work.

With --threads N, the corpus file gets split into N chunks at line boundaries, and each thread builds its own small index for its chunk. The threads don't share anything, so there are no locks. At the end the pieces get merged in order, and each piece's doc ids get shifted by the number of documents before it. That way the posting lists stay sorted, and the merged index is exactly the same as one built with a single thread.

After that, the whole index gets written to a folder with these files:

- header.bin has basic info like the number of documents and terms, the format version, and how posting lists are stored
- doclens.bin has the length of every document (needed for BM25)
- lexicon.bin has every term, along with where its posting list starts in postings.bin and how many bytes it takes
- postings.bin has all the posting lists back to back
- stopwords.txt is a copy of the stopword list, so queries get tokenized the same way the documents were

With --codec vbyte, each posting list stores the gap between one doc id and the next instead of the doc id itself. Then every number gets written with variable byte encoding, which uses 7 bits per byte and the 8th bit to say whether more bytes follow. Gaps and term counts are usually small, so most of them fit in one byte.

When you open an index, the lexicon and document lengths get loaded into memory, since they're small. The posting lists stay on disk. For each query term, it looks up the term in the lexicon and then reads exactly that posting list. With --io pread, that's one pread call per term. With --io mmap, postings.bin gets mapped into memory when the index is opened, and the OS loads pages from the file as they get touched. The exact byte layout is written out in src/disk_format.h.

For ranking, each query term's BM25 score gets added up for every document that has the term, and then it picks the top K. Ties go to the lower doc id, and terms always get processed in the same order, so the scores come out exactly the same every time. That's important because it lets the tests check that every storage option gives the exact same answers.

Where things are in the code:

- src/tokenizer: splitting text into terms
- src/inmemory_index: building the index in memory, and merging pieces of it
- src/parallel_build: splitting the corpus and building it with threads
- src/index_writer: saving the index to disk
- src/disk_format.h: the on-disk layout
- src/codec: variable byte encoding of posting lists
- src/disk_index: opening a saved index and reading posting lists with pread or mmap
- src/index.h: the interface every kind of index implements, so the search code doesn't care which one it's using
- src/bm25: BM25 scoring and picking the top K
- src/metrics: MAP, precision, and nDCG
- src/corpus: reading documents, queries, and relevance judgments, and splitting the corpus into chunks
- apps/: the three command line programs
- tests/: the tests
- scripts/: the demo, AP News, and benchmark scripts
- results/: the benchmark results

## Data

I'm using two standard test collections, Cranfield and AP News. They're the same datasets we used in the CS 410 MPs. I picked them because they already come with queries and relevance judgments in a simple one-document-per-line format, so I could spend my time on the engine instead of cleaning data. Only the data is reused. The engine code is all new and doesn't use anything from the MPs (those were in Python with Pyserini).

Cranfield is included. It's 1,400 short aeronautics abstracts with 225 queries.

AP News is the bigger one I use for performance testing. It's 164,465 news articles (about 440 MB) with 100 queries, 99 of which have relevance judgments. It isn't in the repo because it's too big for GitHub and the articles aren't mine to redistribute. CS 410 students already have it from the MPs. If you have it, put it in data/apnews/ and run ./scripts/apnews.sh. There are more details in data/README.md.

## Results

These were measured on December 7, 2026 on my laptop (Apple M2 Pro with 8 performance cores and 4 efficiency cores, 16 GB RAM) with scripts/bench.sh. Every number is the median of 3 runs. The full tables are in results/apnews/summary.md.

Search quality is the same for every option, since the results are identical. There's no stemming.

| dataset | documents | unique terms | MAP | nDCG@10 | P@10 |
|---|---|---|---|---|---|
| Cranfield | 1,400 | 7,200 | 0.279 | 0.341 | 0.224 |
| AP News | 164,465 | 229,388 | 0.214 | 0.392 | 0.369 |

### Building AP News with threads

| threads | build time | speedup | peak memory |
|---|---|---|---|
| 1 | 6.42 s | 1.00x | 346 MiB |
| 2 | 3.53 s | 1.82x | 661 MiB |
| 4 | 1.96 s | 3.28x | 650 MiB |
| 8 | 1.16 s | 5.53x | 678 MiB |
| 12 | 1.10 s | 5.82x | 711 MiB |

The speedup flattens out after 8 threads for two reasons. The merge at the end runs on one thread and takes about 0.23 s, which is 20% of the 8 thread build. Also, 4 of the 12 cores are efficiency cores, which are slower, so the last few threads add less. Using more than one thread also roughly doubles peak memory, because the pieces and the merged index are both in memory during the merge.

### Raw vs compressed posting lists (AP News)

| codec | index size | postings.bin | bytes per posting |
|---|---|---|---|
| raw | 235 MiB | 228 MiB | 8.00 |
| vbyte | 71 MiB | 63 MiB | 2.23 |

### Query speed (AP News)

These are the mean latencies for all 100 queries, getting the top 1,000 results on one thread. Warm means the index was already in the OS page cache. Cold means I emptied the cache right before the run, so the posting lists had to come off the SSD.

| codec | I/O | warm | cold | postings read (all 100 queries) |
|---|---|---|---|---|
| raw | pread | 0.44 ms | 1.10 ms | 42.2 MiB |
| raw | mmap | 0.43 ms | 1.40 ms | 42.2 MiB |
| vbyte | pread | 0.65 ms | 1.30 ms | 10.6 MiB |
| vbyte | mmap | 0.65 ms | 1.32 ms | 10.6 MiB |

What I took away from it:

- Compression makes the index 3.3x smaller and reads 4x fewer bytes, but decoding makes warm queries slower (0.65 ms vs 0.44 ms).
- Compression didn't make cold queries faster either, at least with pread. Going cold added about the same time for raw and vbyte (0.66 ms vs 0.64 ms per query), even though vbyte reads 4x less. My SSD is fast enough that the cost is the number of reads, not how big they are. On a slower disk, I'd expect compression to win.
- pread and mmap are basically tied when the index is warm. When it's cold, pread wins with raw postings (1.10 ms vs 1.40 ms). pread asks for a whole posting list in one read, while mmap pulls it in a page at a time, which caused 1,221 major page faults.
- All 8 query runs returned exactly the same ranked results.

## Tests

Run make test. The tests check:

- the tokenizer and stopword loading
- building posting lists
- BM25 scores against the formula worked out by hand, and tie breaking
- variable byte encoding against known values, and that corrupted bytes get caught instead of decoded into garbage
- splitting a corpus into chunks on line boundaries, including files with blank lines, Windows line endings, and no newline at the end
- merging pieces of an index
- saving and loading an index with both codecs and both I/O modes, and catching a corrupted or outdated index file
- the evaluation metrics

The biggest tests use Cranfield. One builds the index with 1, 2, 3, 4, and 7 threads and checks that the files written to disk are byte for byte the same. Another builds it in memory and on disk with every codec and I/O mode, runs all 225 queries on each, and checks that the top 100 results and their scores match exactly.

To run the tests with the address, undefined behavior, or thread sanitizers (they build into build/asan and build/tsan, so they don't mess up the normal build):

```bash
make BUILD=build/asan BIN=build/asan/bin CXXFLAGS="-std=c++17 -O1 -g -fsanitize=address,undefined" LDFLAGS="-pthread -fsanitize=address,undefined" test
make BUILD=build/tsan BIN=build/tsan/bin CXXFLAGS="-std=c++17 -O1 -g -fsanitize=thread" LDFLAGS="-pthread -fsanitize=thread" test
```

## Ideas for later

- Merging the pieces with multiple threads, since the single-threaded merge is now what limits the build speedup
- Stemming, to improve search quality
- Skipping documents that can't make the top K (like WAND or MaxScore), so not every posting has to be scored
- Running queries on multiple threads. DiskIndex isn't thread safe right now, because it reuses one read buffer.
