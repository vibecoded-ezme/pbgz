# Benchmarks

Single-machine measurements of pbgz against other gzip/BGZF tools. Treat the
absolute numbers as indicative; the relative behavior is the useful part.

## Setup

| Item | Value |
| --- | --- |
| CPU | AMD Ryzen 5 5600, 6 cores / 12 threads |
| Memory | 31 GiB |
| OS | Arch Linux, kernel 7.3.7-zen1 |
| Compiler | GCC 16.2.1 |
| Corpus | Silesia tar, 211,957,760 bytes (202.1 MiB) |
| Storage | tmpfs (`/tmp`), so the timings exclude disk I/O |
| Repetitions | one warm-up plus five measured runs; median reported |
| Date | 2026-12-07 (tool comparison), 2026-12-08 (chunk size and large corpus) |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | 1.27 | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | 2.8 | zlib 1.4 | zlib 1.4 |
| `tigz` | 0.5.1 | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.3.1 | libdeflate 1.27 | rapidgzip 0.16.2 + zlib-ng 2.3.3 |
| `bgzip` | htslib 1.22 | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |

`pbgz` was built in Release mode with mimalloc, LTO, and native tuning
disabled. The earlier tool-comparison tables use an ISA-L-disabled build; the
[large-corpus section](#large-corpus-scaling-and-isal) also measures an
otherwise identical ISA-L-enabled build. `tigz` was built in Release mode
without native tuning or LTO. The `bgzip` build statically links the same
libdeflate 1.27 used by the other libdeflate tools.

### Fairness notes

- GNU gzip and pigz cannot use libdeflate: gzip has its own deflate
  implementation, and pigz uses the streaming zlib API that libdeflate does not
  provide. The gzip row therefore uses `libdeflate-gzip`, libdeflate's own
  gzip-compatible program. `pigz` is included as a stock-zlib reference and is
  not part of the libdeflate comparison.
- `tigz` and `pbgz` both use libdeflate for compression and rapidgzip with
  zlib-ng for decompression. Their rapidgzip versions differ, and their
  independent-block sizes differ: pbgz writes 64 KiB BGZF blocks, tigz uses
  128 KiB chunks by default.
- `bgzip` is htslib's BGZF implementation. At the same libdeflate level its
  output is byte-identical to pbgz's, which makes the bgzip comparison a pure
  implementation-speed comparison.
- Every produced file decompressed to the original SHA-256, and all tools were
  cross-checked against each other's output; the ratio differences below are
  format/blocking effects, not corruption.

Compression writes the compressed stream to stdout redirected to a file;
decompression writes the original data to `/dev/null`. No fsync is involved.
Speeds are uncompressed MB/s (10^6 bytes per second), and ratio is original
size divided by compressed size. Representative commands:

```bash
pbgz -6 -T 12 -c silesia.tar > out.bgz
pbgz -d -T 12 -c out.bgz > /dev/null
tigz -6 -T 12 -c silesia.tar > out.gz
bgzip -l 5 -@ 12 -c silesia.tar > out.bgz
pigz -6 -p 12 -c silesia.tar > out.gz
libdeflate-gzip -6 -c silesia.tar > out.gz
```

## Compression

`libdeflate-gzip` is single-threaded, so it appears only in the one-thread
table. `pigz` has no level 12.

### One thread

| Level | libdeflate-gzip | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: | ---: |
| 1 | 2.884× / 270.8 | 2.743× / 123.9 | 2.837× / 263.3 | 2.792× / 291.6 |
| 6 | 3.140× / 128.6 | 3.106× / 36.6 | 3.078× / 129.9 | 3.019× / 137.7 |
| 9 | 3.177× / 66.2 | 3.132× / 15.0 | 3.111× / 67.9 | 3.048× / 74.0 |
| 12 | 3.277× / 12.8 | — | 3.204× / 12.3 | 3.134× / 12.9 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 678.1 | 2.837× / 905.9 | 2.792× / 1659.9 |
| 6 | 3.106× / 210.5 | 3.078× / 479.1 | 3.019× / 739.9 |
| 9 | 3.132× / 87.5 | 3.111× / 260.1 | 3.048× / 408.1 |
| 12 | — | 3.204× / 54.8 | 3.134× / 71.9 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 868.3 | 2.837× / 1212.7 | 2.792× / 1993.1 |
| 6 | 3.106× / 312.9 | 3.078× / 627.2 | 3.019× / 845.3 |
| 9 | 3.132× / 140.4 | 3.111× / 346.0 | 3.048× / 469.8 |
| 12 | — | 3.204× / 73.7 | 3.134× / 89.9 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 845 MB/s, against 627 MB/s for tigz and 313 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 89.9 MB/s and tigz 73.7 MB/s. With
one thread pbgz is close to `libdeflate-gzip` at level 12 (12.9 vs 12.8 MB/s).

## Decompression

These measurements use the same two inputs for every decompressor, rather than
each tool's own output:

- BGZF: pbgz level 6, 70,211,041 bytes.
- gzip: tigz level 6, 68,852,785 bytes.

Both decompress to the same 211,957,760-byte corpus. `libdeflate-gzip` and
pigz decompress single-threaded; their 6- and 12-thread entries are not
applicable. pigz does not parallelize decompression.

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 953.8 | — | — |
| pigz | 347.4 | — | — |
| tigz | 760.0 | 2671.0 | 3771.4 |
| pbgz | 771.2 | 2489.9 | 3009.8 |
| pbgz, `-b 128` | — | — | 3594.3 |
| bgzip | 992.0 | 4957.8 | 5981.1 |

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1016.2 | — | — |
| pigz | 401.3 | — | — |
| tigz | 797.5 | 693.5 | 860.1 |
| pbgz | 804.6 | 1531.8 | 1777.2 |
| pbgz, `-b 128` | — | — | 1136.0 |
| bgzip | 445.5 | 443.5 | 442.2 |

On BGZF at 6 and 12 threads, bgzip is the fastest decompressor, followed by tigz
and then pbgz. The pbgz rows above were measured with the historical 4 MiB
default chunk; with the current 1 MiB default pbgz lands near the `-b 128`
entry. See [decompression chunk size](#decompression-chunk-size). On plain
gzip, pbgz's newer rapidgzip is substantially faster than tigz's pinned 0.10.1
(1777 vs 860 MB/s at 12 threads), while a 128 KiB chunk is a disadvantage
(1136 MB/s). tigz does not benefit from more threads on plain gzip; its
6-thread result was slower than one thread. bgzip does not parallelize plain
gzip and stays near 445 MB/s.

## bgzip vs pbgz

Both write BGZF with 64 KiB blocks and the same libdeflate build. At the
matched levels below, their compressed files were byte-identical (SHA-256), so
the ratios are exactly equal; only speed differs.

`bgzip` exposes levels 0–9 and maps 9 to libdeflate 12. There is no bgzip level
that maps to libdeflate 9.

| libdeflate level | pbgz level | bgzip level | pbgz 1T | bgzip 1T | pbgz 6T | bgzip 6T | pbgz 12T | bgzip 12T |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 1 | 291.6 | 284.7 | 1659.9 | 1486.7 | 1993.1 | 1806.5 |
| 6 | 6 | 5 | 137.7 | 134.8 | 739.9 | 705.7 | 845.3 | 783.4 |
| 12 | 12 | 9 | 12.9 | 12.9 | 71.9 | 71.0 | 89.9 | 88.6 |

Compression speed is nearly identical; pbgz is consistently a little ahead.

On the shared BGZF input from the table above:

| Threads | pbgz (4 MiB) | bgzip |
| ---: | ---: | ---: |
| 1 | 771.2 | 992.0 |
| 6 | 2489.9 | 4957.8 |
| 12 | 3009.8 | 5981.1 |

pbgz was measured with the historical 4 MiB default; the current 1 MiB default
raises its BGZF decompression rate to roughly the `-b 128` value in the table
above. bgzip's decompressor is about 1.3× faster at one thread and about 2×
faster at 6 and 12 threads with that older default. pbgz is the faster
compressor, bgzip the faster BGZF decompressor.

## Decompression chunk size

`-b` sets rapidgzip's chunk size. It only affects parallel decompression
(`-T` greater than 1) and interacts with the input-size threshold
`max(4 MiB, 4 x -b)`: a larger chunk raises the size below which pbgz stays
single-threaded.

Sweep over 16 inputs: the 12 Silesia corpus files, `silesia.tar`, and
32/64/200 MiB random-noise files, compressed at level 6 as BGZF (`pbgz`) and as
single-stream gzip (`libdeflate-gzip`). Median of five runs, output to
`/dev/null`. Values are size-weighted MB/s over each input set.

| `-b` KiB | BGZF 6T | BGZF 12T | gzip 6T | gzip 12T |
| ---: | ---: | ---: | ---: | ---: |
| 128 | 2292 | 2554 | 773 | 1022 |
| 256 | 2340 | 2639 | 1042 | 1304 |
| 512 | 2323 | 2618 | 1304 | 1500 |
| **1024** | 2280 | 2524 | 1442 | 1612 |
| 2048 | 1875 | 1938 | 1497 | 1494 |
| 4096 | 1631 | 1669 | 1439 | 1423 |
| 8192 | 1326 | 1355 | 1166 | 1252 |
| 16384 | 1326 | 1343 | 1315 | 1250 |

BGZF prefers small chunks: more, smaller chunks give rapidgzip finer-grained
work and keep the parallel threshold low. Generic gzip prefers 1–4 MiB because
its chunks follow deflate-block boundaries, where very small chunks add
overhead. 1 MiB is the best single default: at 12 threads it is within 5% of
the BGZF optimum and at the gzip optimum, and it improves both formats over the
old 4 MiB default at 12 threads (BGZF 2524 vs 1669 MB/s, gzip 1612 vs
1423 MB/s).

## Large-corpus scaling and ISA-L

The tool-comparison tables above use one 202 MiB corpus. This section checks how
pbgz behaves as the input grows and what ISA-L adds. Inputs:

- `silesia.tar` repeated 1, 2, 4, 8, 16, and 24 times (202 MiB to 4.74 GiB).
- Random data, 256 MiB and 1 GiB.
- The 12 individual Silesia corpus files.

Everything is BGZF at level 6, decompressed with the default 1 MiB chunk. Two
otherwise identical builds were used: ISA-L 2.32.1 enabled and disabled. Each
process writes to `/dev/null`; wall time and CPU time come from `wait4`, peak
RSS from `ru_maxrss`, and CPU utilisation is `(user + sys) / wall`. One warm-up
plus five measured runs; medians are shown. All outputs were verified against
SHA-256.

### Twelve threads

RSS and CPU are for the ISA-L build.

| Input | Uncompressed | Time | ISA-L MB/s | RSS | CPU | no ISA-L MB/s | Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 0.050 s | 4216 | 81.1 MiB | 866% | 3382 | 1.25× |
| 2× | 404.3 MiB | 0.093 s | 4560 | 85.7 MiB | 924% | 3705 | 1.23× |
| 4× | 808.5 MiB | 0.173 s | 4911 | 91.4 MiB | 992% | 3937 | 1.25× |
| 8× | 1617.0 MiB | 0.338 s | 5012 | 97.0 MiB | 996% | 4071 | 1.23× |
| 16× | 3234.1 MiB | 0.659 s | 5146 | 95.1 MiB | 1012% | 4142 | 1.24× |
| 24× | 4851.1 MiB | 0.992 s | 5129 | 101.1 MiB | 1007% | 4155 | 1.23× |
| random 256 MiB | 256.0 MiB | 0.040 s | 6699 | 35.4 MiB | 821% | 6521 | 1.03× |
| random 1 GiB | 1024.0 MiB | 0.124 s | 8675 | 39.7 MiB | 829% | 8065 | 1.08× |

### Thread scaling

ISA-L build. CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 779 (99%) | 14.8 MiB | 3155 (498%) | 54.5 MiB | 4216 (866%) | 81.1 MiB |
| 2× | 404.3 MiB | 771 (98%) | 14.9 MiB | 3472 (529%) | 54.4 MiB | 4560 (924%) | 85.7 MiB |
| 4× | 808.5 MiB | 786 (99%) | 14.8 MiB | 3588 (551%) | 58.2 MiB | 4911 (992%) | 91.4 MiB |
| 8× | 1617.0 MiB | 783 (99%) | 14.8 MiB | 3709 (561%) | 61.1 MiB | 5012 (996%) | 97.0 MiB |
| 16× | 3234.1 MiB | 785 (99%) | 14.8 MiB | 3826 (564%) | 60.2 MiB | 5146 (1012%) | 95.1 MiB |
| 24× | 4851.1 MiB | 788 (99%) | 14.8 MiB | 3855 (567%) | 62.3 MiB | 5129 (1007%) | 101.1 MiB |
| random 256 MiB | 256.0 MiB | 5490 (98%) | 14.8 MiB | 6508 (478%) | 17.1 MiB | 6699 (821%) | 35.4 MiB |
| random 1 GiB | 1024.0 MiB | 6426 (99%) | 14.8 MiB | 8713 (493%) | 17.6 MiB | 8675 (829%) | 39.7 MiB |

### Individual files

ISA-L build. Aggregate is total bytes divided by the sum of the per-file
times, not an average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 525 | 527 | 517 | 14.8 MiB | 98% |
| mozilla | 48.8 MiB | 644 | 2433 | 2453 | 41.4 MiB | 692% |
| mr | 9.5 MiB | 598 | 601 | 597 | 14.9 MiB | 97% |
| nci | 32.0 MiB | 1606 | 1568 | 1582 | 14.8 MiB | 98% |
| ooffice | 5.9 MiB | 388 | 395 | 398 | 14.8 MiB | 97% |
| osdb | 9.6 MiB | 591 | 1279 | 1535 | 18.1 MiB | 399% |
| reymont | 6.3 MiB | 603 | 610 | 633 | 14.8 MiB | 96% |
| samba | 20.6 MiB | 841 | 1957 | 2052 | 27.9 MiB | 535% |
| sao | 6.9 MiB | 387 | 1005 | 1208 | 16.1 MiB | 534% |
| webster | 39.5 MiB | 739 | 2533 | 2411 | 46.1 MiB | 582% |
| xml | 5.1 MiB | 733 | 833 | 820 | 14.9 MiB | 93% |
| x-ray | 8.1 MiB | 360 | 1190 | 1274 | 17.4 MiB | 524% |
| aggregate | 202.1 MiB | 680 | 1318 | 1342 | — | — |

Concatenated throughput rises from 4.2 GB/s at 1× to about 5.1 GB/s from 8×
onward; one thread stays flat near 780 MB/s and six threads approach 3.9 GB/s.
The fixed per-file startup and the final partial chunk are amortized as the
input grows.

CPU utilisation tracks the thread count: about 99% at one thread, 500–570% at
six, and 870–1010% at twelve. The 12-thread result is below the 1200% ceiling
because of memory bandwidth and SMT. Peak RSS stays small: 14.8 MiB at one
thread, 54–62 MiB at six, and 81–101 MiB at twelve across the whole 202 MiB to
4.7 GiB range. Random data needs less at twelve threads (35–40 MiB).

ISA-L adds 23–25% on compressible Silesia data and only 3–8% on random stored
blocks; it is the maximum-performance configuration. The individual files
aggregate 680 / 1318 / 1342 MB/s at 1/6/12 threads, with twelve threads only 2%
ahead of six. Files whose compressed size is below `max(4 MiB, 4 × chunk)`
(4 MiB here) stay single-threaded: dickens, mr, nci, ooffice, reymont, and xml.
Small-file and per-file overhead dominate, so many small BGZF files are much
harder to parallelize than one large file.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2–4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and is at least as fast as `libdeflate-gzip` at one thread (with a lower
  ratio because of its BGZF blocks).
- bgzip is the fastest BGZF decompressor. pbgz's smaller decompression chunk
  closes most of the gap to tigz, and its newer rapidgzip is clearly faster on
  plain gzip.
- With ISA-L, pbgz reaches about 5.1 GB/s on large BGZF inputs at 12 threads
  with peak RSS around 100 MiB; throughput saturates once the input exceeds
  roughly 1.6 GiB.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
