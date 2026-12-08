# Benchmark results: apnews

Made by scripts/bench.sh on 2026-12-07. Machine: Apple M2 Pro, 12 cores, 16 GB RAM, macOS 26.5.2.
Every number is the median of 3 runs. The raw tool output is in the .log files next to this one.

## 1. Build time vs threads (raw postings)

| threads | build (s) | speedup | chunks (s) | merge (s) | fastest thread (s) | slowest thread (s) | peak memory (MiB) |
|---|---|---|---|---|---|---|---|
| 1 | 6.416 | 1.00 | 6.416 | 0.000 | 6.416 | 6.416 | 346 |
| 2 | 3.530 | 1.82 | 3.373 | 0.172 | 3.366 | 3.373 | 661 |
| 4 | 1.955 | 3.28 | 1.768 | 0.184 | 1.755 | 1.768 | 650 |
| 8 | 1.161 | 5.53 | 0.939 | 0.230 | 0.911 | 0.939 | 678 |
| 12 | 1.102 | 5.82 | 0.861 | 0.241 | 0.758 | 0.861 | 711 |

## 2. Raw vs vbyte postings (built with 12 threads)

| codec | index size (MiB) | postings.bin (MiB) | bytes per posting | build (s) | write (s) |
|---|---|---|---|---|---|
| raw | 235.3 | 227.7 | 8.00 | 1.090 | 0.230 |
| vbyte | 71.0 | 63.4 | 2.23 | 1.146 | 0.281 |

## 3. Query speed

All 100 queries, top 1000 results each, one thread. Warm means 3 untimed passes over the
queries first, so the index is already in memory.
Cold means the OS page cache was emptied right before the run, so the index has to come off the disk.

| codec | I/O | cache | mean (ms) | p50 (ms) | p95 (ms) | queries/s | postings read (MiB) | pread calls | minor faults | major faults | MAP |
|---|---|---|---|---|---|---|---|---|---|---|---|
| raw | pread | warm | 0.441 | 0.288 | 1.285 | 2269 | 42.2 | 372 | 0 | 0 | 0.2139 |
| raw | pread | cold | 1.099 | 0.976 | 2.149 | 910 | 42.2 | 372 | 685 | 0 | 0.2139 |
| raw | mmap | warm | 0.433 | 0.291 | 1.253 | 2308 | 42.2 | 0 | 0 | 0 | 0.2139 |
| raw | mmap | cold | 1.397 | 1.273 | 3.015 | 716 | 42.2 | 0 | 687 | 1221 | 0.2139 |
| vbyte | pread | warm | 0.653 | 0.379 | 2.161 | 1531 | 10.6 | 372 | 0 | 0 | 0.2139 |
| vbyte | pread | cold | 1.295 | 1.076 | 2.934 | 772 | 10.6 | 372 | 699 | 0 | 0.2139 |
| vbyte | mmap | warm | 0.647 | 0.388 | 2.129 | 1546 | 10.6 | 0 | 0 | 0 | 0.2139 |
| vbyte | mmap | cold | 1.324 | 1.095 | 3.160 | 756 | 10.6 | 0 | 705 | 494 | 0.2139 |

Identical results across all query runs: yes, every run returned exactly the same ranked results.
