#!/usr/bin/env bash
# builds everything, runs the tests, then indexes, evaluates, and queries the
# cranfield collection (included in the repo). run from anywhere.
# also builds a second index with the other options (vbyte, threads, mmap) to
# show they give the exact same results
set -euo pipefail
cd "$(dirname "$0")/.."

echo "== build =="
make -j4

echo
echo "== tests =="
./bin/run_tests

echo
echo "== index Cranfield =="
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield

echo
echo "== evaluate on the 225 Cranfield queries =="
./bin/evaluate --index indexes/cranfield \
  --queries data/cranfield/cranfield-queries.txt \
  --qrels data/cranfield/cranfield-qrels.txt \
  --run runs/cranfield-bm25.txt

echo
echo "== index Cranfield again: vbyte compressed postings, 4 threads =="
./bin/build_index --corpus data/cranfield/cranfield.dat --out indexes/cranfield-vbyte \
  --codec vbyte --threads 4

echo
echo "== evaluate the compressed index, reading postings with mmap =="
./bin/evaluate --index indexes/cranfield-vbyte \
  --queries data/cranfield/cranfield-queries.txt \
  --qrels data/cranfield/cranfield-qrels.txt \
  --io mmap \
  --run runs/cranfield-vbyte-mmap.txt

echo
echo "== compare the two run files =="
# the storage options should only change speed and size, never the ranking
if cmp -s runs/cranfield-bm25.txt runs/cranfield-vbyte-mmap.txt; then
  echo "identical: same documents, same order, same scores"
else
  echo "the run files differ, which should never happen" >&2
  exit 1
fi

echo
echo "== example query =="
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat --k 5 \
  --query "heat transfer in hypersonic boundary layers"
