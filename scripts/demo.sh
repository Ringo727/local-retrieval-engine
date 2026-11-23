#!/usr/bin/env bash
# Builds everything, runs the tests, then indexes, evaluates, and queries the
# Cranfield collection (included in the repo). Run from anywhere.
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
echo "== example query =="
./bin/search --index indexes/cranfield --corpus data/cranfield/cranfield.dat --k 5 \
  --query "heat transfer in hypersonic boundary layers"
