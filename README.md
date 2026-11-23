# Local Retrieval Engine

This is my CS 410 (Text Information Systems) course project for Fall 2026. It's a search engine I'm writing from scratch in C++. It builds an inverted index, saves it to disk, and ranks documents with BM25.

I'm more interested in the systems side than the ranking side, so BM25 stays the same the whole time. The plan is to change one thing at a time underneath it (how the index is stored, compressed, read from disk, built with threads) and measure what happens to speed, memory, and index size. The search results shouldn't change at all, only the performance.

## What works so far

- Tokenizing text (lowercase, split on anything that isn't a letter or number, remove stopwords)
- Building the index in memory (single threaded for now)
- Saving the index to disk in my own binary format
- Reading posting lists back from disk with pread when a query comes in
- BM25 ranking and returning the top K results
- An evaluate tool that reports MAP, nDCG@10, P@10, and query latency
- Tests, including one that checks the disk index gives the exact same results as the in-memory one

## How to build and run

You just need a C++17 compiler and make. It works on macOS and Linux. On Windows you'd need WSL since it uses pread. There are no other libraries to install.

```bash
make
make test
./scripts/demo.sh
```

The demo script builds everything, runs the tests, indexes the Cranfield dataset (it's included in the repo), runs all the Cranfield queries, and does one example search.

## Using the tools

Build an index from a corpus file (one document per line):

```bash
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield
```

Search it with one query:

```bash
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat --k 5 --query "heat transfer in hypersonic boundary layers"
```

If you leave off --query, it lets you type queries one at a time. Press enter on an empty line to quit. The --corpus part is optional and is only used to print a preview of each result.

Run all the queries and score them against the relevance judgments:

```bash
./bin/evaluate --index indexes/cranfield --queries data/cranfield/cranfield-queries.txt --qrels data/cranfield/cranfield-qrels.txt
```

Some other options:

- --k1 and --b change the BM25 parameters (defaults are 1.2 and 0.75)
- --depth sets how many results to get per query (default 1000)
- --warmup N runs all the queries N times first without timing them
- --run FILE saves the results in TREC format, so you can diff two runs to make sure they match
- --stopwords none on build_index keeps every word

Running any tool with --help prints its options.

## How it works

When you build an index, the corpus gets read one line at a time. Each line is one document, and its line number is its doc id. The tokenizer turns the line into terms, and each term gets added to that term's posting list. A posting is just the doc id and how many times the term shows up in that doc. Since documents come in order, the posting lists end up sorted by doc id without any extra work.

After that, the whole index gets written to a folder with these files:

- header.bin has basic info like the number of documents and terms
- doclens.bin has the length of every document (needed for BM25)
- lexicon.bin has every term, along with where its posting list starts in postings.bin and how long it is
- postings.bin has all the posting lists back to back
- stopwords.txt is a copy of the stopword list, so queries get tokenized the same way the documents were

When you open an index, the lexicon and document lengths get loaded into memory, since they're small. The posting lists stay on disk. For each query term, it looks up the term in the lexicon and then does one pread to grab exactly that posting list. The exact byte layout is written out in src/disk_format.h.

For ranking, each query term's BM25 score gets added up for every document that has the term, and then it picks the top K. Ties go to the lower doc id, and terms always get processed in the same order, so the scores come out exactly the same every time. That's important because it lets the tests check that a faster version of the index gives the exact same answers.

Where things are in the code:

- src/tokenizer: splitting text into terms
- src/inmemory_index: building the index in memory
- src/index_writer: saving the index to disk
- src/disk_index: opening a saved index and reading posting lists with pread
- src/index.h: the interface every kind of index implements, so the search code doesn't care which one it's using
- src/bm25: BM25 scoring and picking the top K
- src/metrics: MAP, precision, and nDCG
- src/corpus: reading documents, queries, and relevance judgments
- apps/: the three command line programs
- tests/: the tests
- scripts/: the demo script and the AP News script

## Data

I'm using two standard test collections, Cranfield and AP News. They're the same datasets we used in the CS 410 MPs. I picked them because they already come with queries and relevance judgments in a simple one-document-per-line format, so I could spend my time on the engine instead of cleaning data. Only the data is reused. The engine code is all new and doesn't use anything from the MPs (those were in Python with Pyserini).

Cranfield is included. It's 1,400 short aeronautics abstracts with 225 queries.

AP News is the bigger one I use for performance testing. It's 164,465 news articles (about 440 MB) with 100 queries, 99 of which have relevance judgments. It isn't in the repo because it's too big for GitHub and the articles aren't mine to redistribute. CS 410 students already have it from the MPs. If you have it, put it in data/apnews/ and run ./scripts/apnews.sh. There are more details in data/README.md.

## Results so far

These were measured on November 22, 2026 on my laptop (Apple M2 Pro, 16 GB RAM), using one thread and BM25 with k1 = 1.2 and b = 0.75. There's no stemming yet.

Cranfield:
- 1,400 documents, 7,200 unique terms
- Builds in 0.02 seconds, and the index is 0.9 MB
- MAP 0.279, nDCG@10 0.341, P@10 0.224
- About 0.04 ms per query

AP News:
- 164,465 documents, 229,388 unique terms, about 30 million postings
- Builds in 6.9 seconds, and the index is 235 MB
- Building it uses about 356 MB of memory at its peak
- MAP 0.214, nDCG@10 0.392, P@10 0.369
- Median query takes 0.29 ms, and the slowest 5% take about 1.3 ms or more

A couple of things I noticed: building the AP News index spends about as much time tokenizing (2.7 s) as it does adding to the index (2.9 s). The uncompressed index is also pretty big, at about half the size of the raw text, since every posting takes 8 bytes even though most term counts are tiny.

## Tests

Run make test. The tests check the tokenizer, building posting lists, BM25 scores against the formula worked out by hand, saving and loading an index, catching a corrupted index file, and the evaluation metrics. The biggest one builds the Cranfield index both in memory and on disk, runs all 225 queries on both, and checks that the top 100 results and their scores match exactly.

## What's next

1. Compressing the posting lists (storing gaps between doc ids with variable byte encoding) and seeing how much smaller and faster it gets
2. Building the index with multiple threads, where each thread builds its own part and they get merged at the end, then checking the speedup with 1, 2, 4, and 8 threads
3. If I have time, comparing mmap to pread for reading posting lists
4. Scripts to run the benchmarks and a write-up of the results
