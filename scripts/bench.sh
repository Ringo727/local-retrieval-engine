#!/usr/bin/env bash
# runs the systems experiments and saves the results in results/<dataset>/
#
#   ./scripts/bench.sh                    # AP News, every experiment 3 times
#   DATASET=cranfield ./scripts/bench.sh  # quick run on the small dataset that comes with the repo
#   REPEATS=5 ./scripts/bench.sh          # more repeats (the median gets reported)
#   COLD=1 ./scripts/bench.sh             # also do cold cache query runs. this has to empty the
#                                         # os page cache, which needs sudo (it'll ask once)
#
# the experiments:
#   1. build time with 1, 2, 4, 8, ... threads (up to the number of cores)
#   2. raw vs vbyte posting lists: index size and build time
#   3. query speed for every codec + i/o mode combo (pread/mmap x raw/vbyte)
#
# every query run saves its results and the script checks they all match,
# since these settings are only supposed to change speed, never results
set -euo pipefail
cd "$(dirname "$0")/.."

DATASET="${DATASET:-apnews}"
REPEATS="${REPEATS:-3}"
COLD="${COLD:-0}"
CORPUS="data/$DATASET/$DATASET.dat"
QUERIES="data/$DATASET/$DATASET-queries.txt"
QRELS="data/$DATASET/$DATASET-qrels.txt"
OUT="results/$DATASET"
WORK="indexes/bench-$DATASET"  # scratch indexes and run files, not tracked by git

if [[ ! -f "$CORPUS" ]]; then
  echo "$CORPUS not found, see data/README.md" >&2
  exit 1
fi

# thread counts to try: powers of 2 below the core count, then the core count itself
CORES="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"
THREADS=""
for t in 1 2 4 8 16 32 64; do
  if (( t < CORES )); then THREADS="$THREADS $t"; fi
done
THREADS="$THREADS $CORES"

# ---------------------------------------------------------------------------
# helpers

# median of the numbers on stdin (one per line)
median() {
  sort -n | awk '{ v[NR] = $1 }
    END { if (NR == 0) print "nan"; else if (NR % 2) print v[(NR + 1) / 2]; else print (v[NR / 2] + v[NR / 2 + 1]) / 2 }'
}

# median of column $1 of a space separated file $2
col_median() {
  awk -v c="$1" '{ print $c }' "$2" | median
}

# empties the os page cache so the next run has to read the index off the disk
drop_caches() {
  if [[ "$(uname)" == Darwin ]]; then
    sudo purge
  else
    sync
    echo 3 | sudo tee /proc/sys/vm/drop_caches > /dev/null
  fi
}

# prints a csv file as a markdown table
md_table() {
  awk -F, 'NR == 1 { h = "|"; s = "|"; for (i = 1; i <= NF; i++) { h = h " " $i " |"; s = s "---|" } print h; print s; next }
    { r = "|"; for (i = 1; i <= NF; i++) r = r " " $i " |"; print r }' "$1"
}

# the awk bit that turns "368.3 MiB" style sizes from the tools into MiB
AWK_MIB='function mib(n, u) { sub(/[),]$/, "", u); return u == "GiB" ? n * 1024 : u == "KiB" ? n / 1024 : u == "B" ? n / 1048576 : n }'

# ---------------------------------------------------------------------------

if [[ "$COLD" == 1 ]]; then
  echo "cold cache runs need sudo to empty the page cache:"
  sudo -v
fi

make -j"$CORES" bin/build_index bin/evaluate > /dev/null
rm -rf "$OUT"
mkdir -p "$OUT" "$WORK"
echo "dataset $DATASET, $REPEATS repeats each, threads:$THREADS"

# ---------------------------------------------------------------------------
# 1. build time vs threads

echo
echo "== 1. build time vs threads (raw postings)"
csv="$OUT/build_threads.csv"
echo "threads,build (s),speedup,chunks (s),merge (s),fastest thread (s),slowest thread (s),peak memory (MiB)" > "$csv"
base=""
for t in $THREADS; do
  : > "$WORK/samples"
  for r in $(seq 1 "$REPEATS"); do
    echo "--- $t threads, run $r" >> "$OUT/build_threads.log"
    ./bin/build_index --corpus "$CORPUS" --out "$WORK/threads" --threads "$t" | tee -a "$OUT/build_threads.log" |
      awk "$AWK_MIB"' /^build time/ { b = $3 } /^  chunks/ { c = $2; f = $6; s = $9 } /^  merge/ { m = $2 }
        /^peak memory/ { p = mib($4, $5) } END { print b, c, m, f, s, p }' >> "$WORK/samples"
  done
  build="$(col_median 1 "$WORK/samples")"
  if [[ -z "$base" ]]; then base="$build"; fi
  speedup="$(awk -v a="$base" -v b="$build" 'BEGIN { printf "%.2f", a / b }')"
  printf "%s,%s,%s,%s,%s,%s,%s,%.0f\n" "$t" "$build" "$speedup" "$(col_median 2 "$WORK/samples")" \
    "$(col_median 3 "$WORK/samples")" "$(col_median 4 "$WORK/samples")" "$(col_median 5 "$WORK/samples")" \
    "$(col_median 6 "$WORK/samples")" >> "$csv"
  echo "  $t threads: ${build} s (${speedup}x)"
done

# ---------------------------------------------------------------------------
# 2. raw vs vbyte

echo
echo "== 2. raw vs vbyte postings (built with $CORES threads)"
csv="$OUT/codecs.csv"
echo "codec,index size (MiB),postings.bin (MiB),bytes per posting,build (s),write (s)" > "$csv"
for codec in raw vbyte; do
  : > "$WORK/samples"
  for r in $(seq 1 "$REPEATS"); do
    echo "--- $codec, run $r" >> "$OUT/codecs.log"
    ./bin/build_index --corpus "$CORPUS" --out "$WORK/$codec" --threads "$CORES" --codec "$codec" |
      tee -a "$OUT/codecs.log" |
      awk "$AWK_MIB"' /^build time/ { b = $3 } /^write time/ { w = $3 } /^postings codec/ { bpp = substr($4, 2) }
        /^index size/ { i = mib($3, $4); p = mib($6, $7) } END { print b, w, bpp, i, p }' >> "$WORK/samples"
  done
  # sizes are the same every run, so any row works for those
  read -r _ _ bpp idx post < "$WORK/samples"
  printf "%s,%.1f,%.1f,%s,%s,%s\n" "$codec" "$idx" "$post" "$bpp" \
    "$(col_median 1 "$WORK/samples")" "$(col_median 2 "$WORK/samples")" >> "$csv"
  printf "  %s: postings.bin %.1f MiB, %s bytes per posting\n" "$codec" "$post" "$bpp"
done

# ---------------------------------------------------------------------------
# 3. query speed for every codec + i/o combo

echo
echo "== 3. query speed (warm = 3 untimed passes first$( [[ "$COLD" == 1 ]] && echo ", cold = page cache emptied first"))"
caches="warm"
if [[ "$COLD" == 1 ]]; then caches="warm cold"; fi
csv="$OUT/queries.csv"
echo "codec,I/O,cache,mean (ms),p50 (ms),p95 (ms),queries/s,postings read (MiB),pread calls,minor faults,major faults,MAP" > "$csv"
: > "$WORK/checksums"
for codec in raw vbyte; do
  for io in pread mmap; do
    for cache in $caches; do
      : > "$WORK/samples"
      for r in $(seq 1 "$REPEATS"); do
        warmup=3
        if [[ "$cache" == cold ]]; then
          drop_caches
          warmup=0
        fi
        run="$WORK/run-$codec-$io-$cache.txt"
        echo "--- $codec $io $cache, run $r" >> "$OUT/queries.log"
        ./bin/evaluate --index "$WORK/$codec" --queries "$QUERIES" --qrels "$QRELS" --io "$io" --warmup "$warmup" \
          --run "$run" | tee -a "$OUT/queries.log" |
          awk "$AWK_MIB"' /^MAP/ { map = $2 } /^latency mean/ { mean = $3 } /^latency p50/ { p50 = $3 }
            /^latency p95/ { p95 = $3 } /^throughput/ { qps = $2 }
            /^postings read/ { read = mib($3, $4); calls = ($0 ~ /pread calls/) ? $6 : 0 }
            /^page faults/ { minor = $3; major = $5 }
            END { print mean, p50, p95, qps, read, calls, minor, major, map }' >> "$WORK/samples"
        cksum < "$run" | awk '{ print $1 }' >> "$WORK/checksums"
      done
      read -r _ _ _ _ read calls _ _ map < "$WORK/samples"
      printf "%s,%s,%s,%s,%s,%s,%.0f,%.1f,%s,%.0f,%.0f,%s\n" "$codec" "$io" "$cache" \
        "$(col_median 1 "$WORK/samples")" "$(col_median 2 "$WORK/samples")" "$(col_median 3 "$WORK/samples")" \
        "$(col_median 4 "$WORK/samples")" "$read" "$calls" "$(col_median 7 "$WORK/samples")" \
        "$(col_median 8 "$WORK/samples")" "$map" >> "$csv"
      echo "  $codec + $io ($cache): p50 $(col_median 2 "$WORK/samples") ms, p95 $(col_median 3 "$WORK/samples") ms"
    done
  done
done

if [[ "$(sort -u "$WORK/checksums" | wc -l | tr -d ' ')" == 1 ]]; then
  same="yes, every run returned exactly the same ranked results"
else
  same="NO, some runs returned different results (this is a bug)"
fi
echo
echo "identical results across all query runs: $same"

# ---------------------------------------------------------------------------
# summary

if [[ "$(uname)" == Darwin ]]; then
  cpu="$(sysctl -n machdep.cpu.brand_string)"
  ram="$(( $(sysctl -n hw.memsize) / 1073741824 )) GB"
  os="macOS $(sw_vers -productVersion)"
else
  cpu="$(awk -F': ' '/model name/ { print $2; exit }' /proc/cpuinfo)"
  ram="$(( $(awk '/MemTotal/ { print $2 }' /proc/meminfo) / 1048576 )) GB"
  os="$(uname -sr)"
fi

{
  echo "# Benchmark results: $DATASET"
  echo
  echo "Made by scripts/bench.sh on $(date '+%Y-%m-%d'). Machine: $cpu, $CORES cores, $ram RAM, $os."
  echo "Every number is the median of $REPEATS runs. The raw tool output is in the .log files next to this one."
  echo
  echo "## 1. Build time vs threads (raw postings)"
  echo
  md_table "$OUT/build_threads.csv"
  echo
  echo "## 2. Raw vs vbyte postings (built with $CORES threads)"
  echo
  md_table "$OUT/codecs.csv"
  echo
  echo "## 3. Query speed"
  echo
  # awk instead of wc -l so a last line without a newline still counts
  echo "All $(awk 'END { print NR }' "$QUERIES") queries, top 1000 results each, one thread. Warm means 3 untimed passes over the"
  echo "queries first, so the index is already in memory."
  if [[ "$COLD" == 1 ]]; then
    echo "Cold means the OS page cache was emptied right before the run, so the index has to come off the disk."
  fi
  echo
  md_table "$OUT/queries.csv"
  echo
  echo "Identical results across all query runs: $same."
} > "$OUT/summary.md"

echo "results saved in $OUT/ (summary.md has the tables)"
