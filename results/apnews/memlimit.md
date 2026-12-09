# Index bigger than memory: apnews

Made by scripts/memlimit.sh on 2026-12-08. Docker 27.4.0,
Linux 6.10.14-linuxkit with 12 CPUs and 7 GB.
Every number is the median of 3 runs. The raw output is in memlimit.log.

2000 generated queries (scripts/gen_queries.awk, seed 42), top 1000 results each, one thread.
Each run gets its own container with the memory limit, the page cache gets emptied first, and
the queries run twice untimed before the timed run. With no limit, the queries touch about
167 MiB of the raw index and 66 MiB of the vbyte index (that's what ends up in the page cache).
The program itself also needs about 30 MiB on top of that.

Fast disk is Docker's normal disk. Slow disk is the same disk capped at 125 MiB/s.

## Mean query time (ms), fast disk

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 0.432 | 0.419 | 0.482 | 0.476 |
| 256 MiB | 0.434 | 0.448 | 0.484 | 0.476 |
| 192 MiB | 0.523 | 0.563 | 0.488 | 0.481 |
| 160 MiB | 0.522 | 0.619 | 0.480 | 0.485 |
| 128 MiB | 0.546 | 0.685 | 0.493 | 0.478 |
| 112 MiB | 0.561 | 0.730 | 0.492 | 0.481 |
| 96 MiB | 0.590 | 0.768 | 0.493 | 0.493 |
| 80 MiB | 0.610 | 0.784 | 0.550 | 0.569 |
| 64 MiB | 0.616 | 0.841 | 0.564 | 0.640 |

## Read from disk during the timed run (MiB), fast disk

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 1.6 | 1.6 | 1.6 | 1.6 |
| 256 MiB | 1.6 | 49.1 | 1.6 | 1.6 |
| 192 MiB | 101.6 | 295.9 | 1.6 | 1.6 |
| 160 MiB | 111.1 | 523.3 | 1.6 | 1.6 |
| 128 MiB | 152.3 | 789.5 | 1.6 | 1.6 |
| 112 MiB | 183.4 | 938.7 | 1.6 | 1.6 |
| 96 MiB | 233.4 | 1117.5 | 1.6 | 23.8 |
| 80 MiB | 295.1 | 1291.9 | 47.5 | 153.5 |
| 64 MiB | 387.4 | 1488.3 | 60.8 | 406.2 |

## Mean query time (ms), slow disk

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 0.444 | 0.428 | 0.493 | 0.482 |
| 256 MiB | 0.443 | 0.482 | 0.494 | 0.485 |
| 192 MiB | 0.518 | 0.875 | 0.490 | 0.471 |
| 160 MiB | 0.515 | 1.762 | 0.492 | 0.485 |
| 128 MiB | 0.573 | 2.783 | 0.485 | 0.478 |
| 112 MiB | 0.604 | 3.370 | 0.501 | 0.479 |
| 96 MiB | 0.657 | 4.047 | 0.480 | 0.488 |
| 80 MiB | 0.909 | 4.738 | 0.549 | 0.576 |
| 64 MiB | 1.240 | 5.511 | 0.585 | 1.296 |

## Read from disk during the timed run (MiB), slow disk

| memory limit | raw + pread | raw + mmap | vbyte + pread | vbyte + mmap |
|---|---|---|---|---|
| none | 1.6 | 1.6 | 1.6 | 1.6 |
| 256 MiB | 1.6 | 48.7 | 1.6 | 1.6 |
| 192 MiB | 101.9 | 299.2 | 1.6 | 1.6 |
| 160 MiB | 111.9 | 521.1 | 1.6 | 1.6 |
| 128 MiB | 152.8 | 785.6 | 1.6 | 1.6 |
| 112 MiB | 183.7 | 940.8 | 1.6 | 1.6 |
| 96 MiB | 232.4 | 1118.6 | 1.6 | 24.7 |
| 80 MiB | 295.6 | 1288.5 | 47.3 | 152.8 |
| 64 MiB | 386.1 | 1486.4 | 61.4 | 405.9 |

Identical results across all runs: yes, every run returned exactly the same results.
