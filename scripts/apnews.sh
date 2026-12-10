#!/usr/bin/env bash
# Indexes and evaluates the AP News collection (164,465 documents, ~440 MiB).
# The data is not in the repo; see data/README.md for where to put it.
# optional env vars (defaults in parens):
#   THREADS (1), CODEC raw|vbyte (raw), IO pread|mmap (pread), WARMUP (0)
# e.g. THREADS=8 CODEC=vbyte IO=mmap ./scripts/apnews.sh
set -euo pipefail
cd "$(dirname "$0")/.."

if [[ ! -f data/apnews/apnews.dat ]]; then
  echo "data/apnews/apnews.dat not found; see data/README.md" >&2
  exit 1
fi

make -j4 bin/build_index bin/evaluate

echo "== index AP News =="
./bin/build_index --corpus data/apnews/apnews.dat --out indexes/apnews \
  --threads "${THREADS:-1}" \
  --codec "${CODEC:-raw}"

echo
echo "== evaluate on the 99 AP News queries =="
./bin/evaluate --index indexes/apnews \
  --queries data/apnews/apnews-queries.txt \
  --qrels data/apnews/apnews-qrels.txt \
  --warmup "${WARMUP:-0}" \
  --io "${IO:-pread}" \
  --run runs/apnews-bm25.txt
