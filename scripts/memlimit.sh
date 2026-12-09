#!/usr/bin/env bash
# simulates an index that doesn't fit in memory, and saves the results in
# results/apnews/memlimit.*
#
# the queries run inside a linux container with a memory limit. linux counts
# the file cache against that limit, so only part of the index can stay cached
# and the rest has to get read off the disk again every time. needs docker and
# the ap news data (see data/README.md)
#
#   ./scripts/memlimit.sh               # everything, 3 repeats (about 20 min)
#   REPEATS=1 ./scripts/memlimit.sh     # quicker
#   KEEP=1 ./scripts/memlimit.sh        # keep the docker volume for next time
#
# what it does:
#   1. builds the engine and the raw + vbyte indexes inside a docker volume
#   2. makes 2,000 queries out of random words from random documents
#      (scripts/gen_queries.awk). the 100 real queries only touch about 30 MiB
#      of the raw index, which fits in almost any limit, so they can't show this
#   3. for every disk, memory limit, codec, and i/o mode: empties the page
#      cache, starts a container with that limit, runs the queries twice to get
#      whatever fits into the cache, then times a third run
#
# two disks:
#   fast  docker's normal disk. on a mac that's a file on the ssd, and macos
#         seems to cache it too (it reads at almost 4 GB/s), so a "disk read"
#         here is really quick
#   slow  the same disk capped at 125 MiB/s, the default speed of a basic aws
#         cloud server disk (gp3)
#
# every timed run saves its results and the script checks they're all the same
set -euo pipefail
cd "$(dirname "$0")/.."

REPEATS="${REPEATS:-3}"
LIMITS="${LIMITS:-none 256 192 160 128 112 96 80 64}"  # MiB
DISKS="${DISKS:-fast slow}"
SLOW_MIB="${SLOW_MIB:-125}"  # MiB/s for the slow disk (docker's "mb" means MiB)
NQUERIES="${NQUERIES:-2000}"
SEED="${SEED:-42}"
KEEP="${KEEP:-0}"
IMAGE="ubuntu:24.04"
VOLUME="lre-memlimit"
OUT="results/apnews"
CORPUS="data/apnews/apnews.dat"

if [[ ! -f "$CORPUS" ]]; then
  echo "$CORPUS not found, see data/README.md" >&2
  exit 1
fi
if ! docker info > /dev/null 2>&1; then
  echo "docker isn't running" >&2
  exit 1
fi

# ---------------------------------------------------------------------------
# 1 + 2. set up the volume: source, linux binaries, indexes, queries

echo "== setting up (builds the engine and indexes inside docker)"
docker volume create "$VOLUME" > /dev/null
docker run --rm -v "$VOLUME":/work -v "$PWD":/src:ro "$IMAGE" bash -c '
  set -e
  export DEBIAN_FRONTEND=noninteractive
  apt-get update -qq > /dev/null && apt-get install -y -qq g++ make > /dev/null 2>&1
  rm -rf /work/engine && mkdir -p /work/engine/data /work/engine/q && cd /work/engine
  cp -r /src/Makefile /src/src /src/apps /src/tests .
  cp /src/data/stopwords.txt data/
  make -j"$(nproc)" bin/build_index bin/evaluate > /dev/null
  for codec in raw vbyte; do
    ./bin/build_index --corpus /src/data/apnews/apnews.dat --out idx/$codec --codec $codec --threads "$(nproc)" > /dev/null
  done
  docs=$(awk "END { print NR }" /src/data/apnews/apnews.dat)
  LC_ALL=C awk -v n='"$NQUERIES"' -v docs=$docs -v seed='"$SEED"' -f /src/scripts/gen_queries.awk \
    /src/data/stopwords.txt /src/data/apnews/apnews.dat > q/queries.txt
  cp /src/data/apnews/apnews-qrels.txt q/qrels.txt
'

# the disk the volume lives on, so the slow runs can cap its read speed
# (vda in docker desktop's vm). DISK_DEVICE=... overrides it
DISK_DEVICE="${DISK_DEVICE:-/dev/$(docker run --rm -v "$VOLUME":/work "$IMAGE" sh -c '
  dev=$(awk "\$5 == \"/work\" { print \$3 }" /proc/self/mountinfo)
  part=$(readlink -f /sys/dev/block/$dev)
  if [ -f "$part/partition" ]; then part=$(dirname "$part"); fi
  basename "$part"')}"
echo "volume is on $DISK_DEVICE"

drop_caches() {
  docker run --rm --privileged "$IMAGE" sh -c 'sync; echo 3 > /proc/sys/vm/drop_caches'
}

# runs inside the container. prints one line:
#   mean p50 p95 disk_read_mib major_faults peak_mib run_checksum
# the query ids start at 100000 so none of them match the qrels (these
# queries don't have judgments). the run file goes through a pipe into cksum
# instead of onto the disk, since a 60 MB file would take up cache too
INNER='
  set -eo pipefail
  cd /work/engine
  ev() { ./bin/evaluate --index idx/$CODEC --queries q/queries.txt --qrels q/qrels.txt --qid-start 100000 --io $IO --warmup 0 "$@"; }
  rbytes() { awk "{ for (i = 2; i <= NF; i++) if (\$i ~ /^rbytes=/) { sub(/rbytes=/, \"\", \$i); s += \$i } } END { print s + 0 }" /sys/fs/cgroup/io.stat; }
  ev > /dev/null
  ev > /dev/null
  before=$(rbytes)
  ev --run /dev/fd/3 3>&1 > /tmp/out.txt | cksum > /tmp/ck.txt
  after=$(rbytes)
  awk -v b=$before -v a=$after -v peak=$(cat /sys/fs/cgroup/memory.peak) -v ck="$(cut -d " " -f 1 /tmp/ck.txt)" "
    /^latency mean/ { mean = \$3 } /^latency p50/ { p50 = \$3 } /^latency p95/ { p95 = \$3 }
    /^page faults/ { major = \$5 }
    END { printf \"%s %s %s %.1f %s %.0f %s\n\", mean, p50, p95, (a - b) / 1048576, major, peak / 1048576, ck }
  " /tmp/out.txt
'

# median of the numbers on stdin
median() {
  sort -n | awk '{ v[NR] = $1 }
    END { if (NR == 0) print "nan"; else if (NR % 2) print v[(NR + 1) / 2]; else print (v[NR / 2] + v[NR / 2 + 1]) / 2 }'
}

# ---------------------------------------------------------------------------
# working set: how much of each index the queries touch with no limit

echo
echo "== working set (page cache after one run with no limit)"
ws_raw="" ws_vbyte=""
for codec in raw vbyte; do
  drop_caches
  ws="$(docker run --rm -e CODEC=$codec -e IO=pread -v "$VOLUME":/work "$IMAGE" bash -c '
    cd /work/engine
    ./bin/evaluate --index idx/$CODEC --queries q/queries.txt --qrels q/qrels.txt --qid-start 100000 > /dev/null
    awk "/^file / { printf \"%.0f\", \$2 / 1048576 }" /sys/fs/cgroup/memory.stat')"
  echo "  $codec: $ws MiB"
  if [[ "$codec" == raw ]]; then ws_raw="$ws"; else ws_vbyte="$ws"; fi
done

# ---------------------------------------------------------------------------
# 3. the runs

echo
echo "== runs ($REPEATS each)"
mkdir -p "$OUT"
csv="$OUT/memlimit.csv"
log="$OUT/memlimit.log"
echo "disk,memory limit (MiB),codec,I/O,mean (ms),p50 (ms),p95 (ms),read from disk (MiB),major faults,peak memory (MiB)" > "$csv"
: > "$log"
checksums="$(mktemp)"
samples="$(mktemp)"
trap 'rm -f "$checksums" "$samples"' EXIT

for disk in $DISKS; do
  disk_flags=()
  if [[ "$disk" == slow ]]; then disk_flags=(--device-read-bps "$DISK_DEVICE:${SLOW_MIB}mb"); fi
  for limit in $LIMITS; do
    mem_flags=()
    if [[ "$limit" != none ]]; then mem_flags=(--memory="${limit}m" --memory-swap="${limit}m"); fi
    for codec in raw vbyte; do
      for io in pread mmap; do
        : > "$samples"
        for r in $(seq 1 "$REPEATS"); do
          drop_caches
          line="$(docker run --rm ${mem_flags[@]+"${mem_flags[@]}"} ${disk_flags[@]+"${disk_flags[@]}"} \
            -e CODEC=$codec -e IO=$io -v "$VOLUME":/work "$IMAGE" bash -c "$INNER" 2>&1)" || line="failed: $line"
          echo "$disk $limit $codec $io run $r: $line" >> "$log"
          if [[ "$line" == failed* ]]; then continue; fi
          echo "$line" >> "$samples"
          echo "$line" | awk '{ print $7 }' >> "$checksums"
        done
        col() { awk -v c="$1" '{ print $c }' "$samples" | median; }
        printf "%s,%s,%s,%s,%s,%s,%s,%s,%s,%s\n" "$disk" "$limit" "$codec" "$io" \
          "$(col 1)" "$(col 2)" "$(col 3)" "$(col 4)" "$(col 5)" "$(col 6)" >> "$csv"
        printf "  %-4s disk, limit %-4s  %-5s %-5s  mean %s ms, read %s MiB from disk\n" \
          "$disk" "$limit" "$codec" "$io" "$(col 1)" "$(col 4)"
      done
    done
  done
done

if [[ "$(sort -u "$checksums" | wc -l | tr -d ' ')" == 1 ]]; then
  same="yes, every run returned exactly the same results"
else
  same="NO, some runs returned different results (this is a bug)"
fi
if grep -q "failed" "$log"; then same="$same (some runs failed, see memlimit.log)"; fi
echo
echo "identical results across all runs: $same"

# ---------------------------------------------------------------------------
# summary

# prints one markdown table for a disk: a row per limit, a column per codec + i/o
# combo, filled with csv column $2
table() {
  awk -F, -v disk="$1" -v c="$2" '
    NR > 1 && $1 == disk {
      if (!($2 in seen)) { seen[$2] = 1; order[++n] = $2 }
      v[$2, $3 " " $4] = $c
    }
    END {
      print "| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |"
      print "|---|---|---|---|---|"
      for (i = 1; i <= n; i++) {
        l = order[i]
        printf "| %s | %s | %s | %s | %s |\n", (l == "none" ? "none" : l " MiB"),
          v[l, "raw pread"], v[l, "raw mmap"], v[l, "vbyte pread"], v[l, "vbyte mmap"]
      }
    }' "$csv"
}

{
  echo "# Index bigger than memory: apnews"
  echo
  echo "Made by scripts/memlimit.sh on $(date '+%Y-%m-%d'). Docker $(docker version --format '{{.Server.Version}}'),"
  echo "Linux $(docker info --format '{{.KernelVersion}}') with $(docker info --format '{{.NCPU}}') CPUs and $(( $(docker info --format '{{.MemTotal}}') / 1073741824 )) GB."
  echo "Every number is the median of $REPEATS runs. The raw output is in memlimit.log."
  echo
  echo "$NQUERIES generated queries (scripts/gen_queries.awk, seed $SEED), top 1000 results each, one thread."
  echo "Each run gets its own container with the memory limit, the page cache gets emptied first, and"
  echo "the queries run twice untimed before the timed run. With no limit, the queries touch about"
  echo "$ws_raw MiB of the raw index and $ws_vbyte MiB of the vbyte index (that's what ends up in the page cache)."
  echo "The program itself also needs about 30 MiB on top of that."
  echo
  echo "Fast disk is Docker's normal disk. Slow disk is the same disk capped at $SLOW_MIB MiB/s."
  echo
  for disk in $DISKS; do
    echo "## Mean query time (ms), $disk disk"
    echo
    table "$disk" 5
    echo
    echo "## Read from disk during the timed run (MiB), $disk disk"
    echo
    table "$disk" 8
    echo
  done
  echo "Identical results across all runs: $same."
} > "$OUT/memlimit.md"

echo "wrote $csv, $log, and $OUT/memlimit.md"

if [[ "$KEEP" != 1 ]]; then
  docker volume rm "$VOLUME" > /dev/null
  echo "removed the docker volume (KEEP=1 keeps it)"
fi
