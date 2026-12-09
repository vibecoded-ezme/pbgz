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
| Corpus | Silesia tar, 211,948,032 bytes (202.1 MiB) |
| Storage | tmpfs (`/tmp`), so the timings exclude disk I/O |
| Repetitions | one warm-up plus five measured runs; median reported |
| Date | 2026-12-09 |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | 1.27 | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | 2.8 | zlib 1.4 | zlib 1.4 |
| `tigz` | 0.5.1 | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.4.1 | libdeflate 1.27 | libdeflate 1.27 (1T), rapidgzip 0.16.2 + zlib-ng 2.3.3 (parallel) |
| `bgzip` | htslib 1.25 | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |

`pbgz` was built in Release mode with default options: ISA-L 2.32.1 enabled
except where noted, mimalloc/LTO/native tuning off. The tool-comparison tables
use an ISA-L-disabled build; the
[large-corpus section](#large-corpus-scaling-and-isal) also measures an
otherwise identical ISA-L-enabled build. `tigz` was built in Release mode
without native tuning or LTO. The `bgzip` build statically links the same
libdeflate 1.27 used by the other libdeflate tools. `libdeflate-gzip` was built
from that same 1.27 source; the distribution's 1.26 binary is markedly slower at
levels 9 and 12.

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
| 1 | 2.883× / 270.1 | 2.743× / 125.0 | 2.837× / 258.5 | 2.792× / 293.4 |
| 6 | 3.139× / 128.1 | 3.106× / 36.9 | 3.078× / 129.0 | 3.019× / 137.2 |
| 9 | 3.177× / 65.4 | 3.132× / 15.2 | 3.111× / 61.4 | 3.048× / 73.6 |
| 12 | 3.277× / 12.9 | — | 3.204× / 12.5 | 3.134× / 12.9 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 688.3 | 2.837× / 909.0 | 2.792× / 1620.0 |
| 6 | 3.106× / 211.7 | 3.078× / 479.4 | 3.019× / 735.5 |
| 9 | 3.132× / 88.1 | 3.111× / 231.1 | 3.048× / 399.4 |
| 12 | — | 3.204× / 55.8 | 3.134× / 71.7 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 870.6 | 2.837× / 1232.8 | 2.792× / 1954.1 |
| 6 | 3.106× / 320.3 | 3.078× / 605.3 | 3.019× / 831.3 |
| 9 | 3.132× / 142.8 | 3.111× / 289.0 | 3.048× / 463.8 |
| 12 | — | 3.204× / 75.9 | 3.134× / 89.2 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 831 MB/s, against 605 MB/s for tigz and 320 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 89.2 MB/s and tigz 75.9 MB/s. With
one thread pbgz is level with `libdeflate-gzip` at level 12 (12.9 vs 12.9 MB/s).

## Decompression

These measurements use the same three inputs for every decompressor, rather than
each tool's own output:

- BGZF: pbgz level 6, 70,212,781 bytes.
- gzip: libdeflate-gzip level 6, 67,511,246 bytes.
- Independent-block gzip: `pigz -6 -i`, 69,610,749 bytes.

All three decompress to the same 211,948,032-byte corpus. `libdeflate-gzip` and
pigz decompress single-threaded; their 6- and 12-thread entries are not
applicable. pigz does not parallelize decompression. At one thread pbgz
decompresses BGZF block by block with libdeflate, and generic gzip as a single
whole-file stream with libdeflate up to 256 MiB, falling back to zlib-ng's
`gzread` above that. At multiple threads pbgz detects BGZF and uses a 256 KiB
chunk for it, versus 1 MiB for generic gzip. The pbgz rows use the
ISA-L-disabled build, matching the other tool comparisons.

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1003.4 | — | — |
| pigz | 453.5 | — | — |
| tigz | 1007.5 | 697.6 | 908.9 |
| pbgz | 963.2 | 1285.7 | 1637.6 |
| bgzip | 447.2 | 447.4 | 448.1 |

### Independent-block gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 995.6 | — | — |
| pigz | 432.2 | — | — |
| tigz | 978.3 | 809.4 | 1079.3 |
| pbgz | 943.9 | 1752.3 | 2251.3 |
| bgzip | 446.8 | 439.4 | 439.8 |

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 940.4 | — | — |
| pigz | 435.5 | — | — |
| tigz | 890.8 | 1998.5 | 2505.9 |
| pbgz | 1026.7 | 2511.3 | 3520.2 |
| bgzip | 1018.9 | 5255.2 | 5892.7 |

On BGZF at 6 and 12 threads, bgzip is the fastest decompressor, followed by
pbgz (2511 and 3520 MB/s) and then tigz (1999 and 2506). At one thread pbgz
(1027) is ahead of both tigz (891) and bgzip (1019). On plain gzip, pbgz's
newer rapidgzip is clearly faster than tigz's pinned 0.10.1 at multiple threads
(1638 vs 909 MB/s at 12 threads); single-threaded pbgz reaches 963 MB/s, close
to tigz's 1008 and `libdeflate-gzip`'s 1003. bgzip does not parallelize plain
gzip and stays near 447 MB/s.

`pigz -i` writes independent deflate blocks, which helps every parallel decoder:
pbgz rises from 1638 to 2251 MB/s at 12 threads and tigz from 909 to 1079,
because parallel workers can start at more block boundaries instead of
reconstructing the bitstream ahead of their chunk. pbgz's BGZF path is still
faster than its `pigz -i` path (3520 vs 2251), since 64 KiB BGZF blocks give
rapidgzip finer-grained work. bgzip ignores the independence and remains
single-threaded on generic gzip.

## bgzip vs pbgz

Both write BGZF with 64 KiB blocks and the same libdeflate build. At the
matched levels below, their compressed files were byte-identical (SHA-256), so
the ratios are exactly equal; only speed differs.

`bgzip` exposes levels 0–9 and maps 9 to libdeflate 12. There is no bgzip level
that maps to libdeflate 9.

| libdeflate level | pbgz level | bgzip level | pbgz 1T | bgzip 1T | pbgz 6T | bgzip 6T | pbgz 12T | bgzip 12T |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 1 | 291.4 | 278.7 | 1609.0 | 1458.1 | 1942.5 | 1660.6 |
| 6 | 6 | 5 | 134.1 | 135.3 | 743.5 | 693.4 | 845.7 | 802.4 |
| 12 | 12 | 9 | 13.0 | 13.1 | 71.4 | 71.4 | 89.2 | 89.1 |

Compression speed is nearly identical; pbgz is slightly ahead at level 1,
slightly behind at level 6, and level 12 is a tie.

On the shared BGZF input from the table above:

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 1041.0 | 1022.9 |
| 6 | 2520.8 | 5320.8 |
| 12 | 3544.1 | 5939.2 |

bgzip and pbgz are essentially tied at one thread (1023 vs 1041 MB/s); bgzip is
about 2.1× faster at six threads and 1.7× at twelve. pbgz is the faster
compressor, bgzip the faster multi-threaded BGZF decompressor.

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
overhead. pbgz therefore uses two defaults: 256 KiB when it detects BGZF and
1 MiB otherwise. `-b` overrides both. This is within 5% of the BGZF optimum and
at the gzip optimum; the old single 4 MiB default was well off both (BGZF 1669,
gzip 1423 MB/s at 12 threads).

## Large-corpus scaling and ISA-L

The tool-comparison tables above use one 202 MiB corpus. This section checks how
pbgz behaves as the input grows and what ISA-L adds. Inputs:

- `silesia.tar` repeated 1, 2, 4, 8, 16, and 24 times (202 MiB to 4.74 GiB).
- Random data, 256 MiB and 1 GiB.
- The 12 individual Silesia corpus files.

Everything is BGZF at level 6, decompressed with the default chunk (auto
256 KiB for BGZF). Two otherwise identical builds were used: ISA-L 2.32.1
enabled and disabled. Each process writes to `/dev/null`; wall time and CPU
time come from `wait4`, peak RSS from `ru_maxrss`, and CPU utilisation is
`(user + sys) / wall`. One warm-up plus five measured runs; medians are shown.
All outputs were verified against SHA-256.

### Twelve threads

RSS and CPU are for the ISA-L build.

| Input | Uncompressed | Time | ISA-L MB/s | RSS | CPU | no ISA-L MB/s | Speedup |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 0.048 s | 4453 | 37.5 MiB | 910% | 3454 | 1.29× |
| 2× | 404.3 MiB | 0.091 s | 4646 | 39.8 MiB | 925% | 3703 | 1.25× |
| 4× | 808.5 MiB | 0.179 s | 4746 | 42.9 MiB | 928% | 3800 | 1.25× |
| 8× | 1617.0 MiB | 0.358 s | 4741 | 42.6 MiB | 914% | 3955 | 1.20× |
| 16× | 3234.1 MiB | 0.698 s | 4861 | 45.3 MiB | 932% | 3889 | 1.25× |
| 24× | 4851.1 MiB | 1.041 s | 4888 | 46.2 MiB | 931% | 3916 | 1.25× |
| random 256 MiB | 256.0 MiB | 0.030 s | 8936 | 21.5 MiB | 721% | 7658 | 1.17× |
| random 1 GiB | 1024.0 MiB | 0.099 s | 10794 | 23.7 MiB | 741% | 8887 | 1.21× |

### Thread scaling

ISA-L build. CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 1030 (98%) | 5.0 MiB | 3346 (520%) | 23.3 MiB | 4453 (910%) | 37.5 MiB |
| 2× | 404.3 MiB | 1041 (99%) | 5.1 MiB | 3457 (540%) | 25.8 MiB | 4646 (925%) | 39.8 MiB |
| 4× | 808.5 MiB | 1049 (100%) | 4.9 MiB | 3483 (543%) | 25.8 MiB | 4746 (928%) | 42.9 MiB |
| 8× | 1617.0 MiB | 1054 (100%) | 5.0 MiB | 3491 (545%) | 25.9 MiB | 4741 (914%) | 42.6 MiB |
| 16× | 3234.1 MiB | 1038 (99%) | 5.0 MiB | 3617 (549%) | 27.1 MiB | 4861 (932%) | 45.3 MiB |
| 24× | 4851.1 MiB | 1054 (99%) | 5.0 MiB | 3542 (547%) | 28.3 MiB | 4888 (931%) | 46.2 MiB |
| random 256 MiB | 256.0 MiB | 6140 (98%) | 5.1 MiB | 7882 (478%) | 11.5 MiB | 8936 (721%) | 21.5 MiB |
| random 1 GiB | 1024.0 MiB | 6383 (96%) | 5.0 MiB | 9145 (516%) | 12.1 MiB | 10794 (741%) | 23.7 MiB |

### Individual files

ISA-L build. Aggregate is total bytes divided by the sum of the per-file
times, not an average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 804 | 825 | 801 | 4.8 MiB | 98% |
| mozilla | 48.8 MiB | 792 | 2603 | 2774 | 21.5 MiB | 818% |
| mr | 9.5 MiB | 916 | 939 | 924 | 5.0 MiB | 99% |
| nci | 32.0 MiB | 2411 | 2476 | 2375 | 4.9 MiB | 97% |
| ooffice | 5.9 MiB | 558 | 548 | 558 | 4.9 MiB | 98% |
| osdb | 9.6 MiB | 814 | 1806 | 1715 | 16.9 MiB | 542% |
| reymont | 6.3 MiB | 924 | 985 | 983 | 4.9 MiB | 97% |
| samba | 20.6 MiB | 1159 | 2402 | 2480 | 27.1 MiB | 578% |
| sao | 6.9 MiB | 483 | 1256 | 1349 | 14.5 MiB | 598% |
| webster | 39.5 MiB | 1026 | 2753 | 3108 | 23.9 MiB | 748% |
| xml | 5.1 MiB | 1349 | 1384 | 1380 | 4.9 MiB | 98% |
| x-ray | 8.1 MiB | 482 | 1343 | 1457 | 15.0 MiB | 594% |
| aggregate | 202.1 MiB | 928 | 1770 | 1813 | — | — |

Concatenated throughput rises from 4.5 GB/s at 1× to about 4.9 GB/s from 16×
onward; one thread stays flat near 1.05 GB/s and six threads reach 3.6 GB/s.
The fixed per-file startup and the final partial chunk are amortized as the
input grows.

On Silesia data, CPU utilisation tracks the thread count: about 98–100% at one
thread, 520–550% at six, and 910–930% at twelve. The 12-thread result is below
the 1200% ceiling because of memory bandwidth and SMT. Peak RSS stays small:
about 5 MiB at one thread, 23–28 MiB at six, and 38–46 MiB at twelve across the
whole 202 MiB to 4.7 GiB range. Random data uses 478–516% at six and 721–741%
at twelve, and needs less memory (22–24 MiB at twelve).

ISA-L adds 20–29% on compressible Silesia data and 17–21% on random stored
blocks; it is the maximum-performance configuration. The individual files
aggregate 928 / 1770 / 1813 MB/s at 1/6/12 threads, with twelve threads only
2.4% ahead of six. Files whose compressed size is below `max(4 MiB, 4 × chunk)`
(4 MiB here) stay single-threaded: dickens, mr, nci, ooffice, reymont, and xml.
Small-file and per-file overhead dominate, so many small BGZF files are much
harder to parallelize than one large file.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2–4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and is at least as fast as `libdeflate-gzip` at one thread (with a lower
  ratio because of its BGZF blocks).
- bgzip and pbgz are essentially tied for fastest single-threaded BGZF
  decompression; bgzip stays fastest at 6 and 12 threads, and pbgz's newer
  rapidgzip is clearly faster on plain gzip.
- With ISA-L, pbgz reaches about 4.9 GB/s on large BGZF inputs at 12 threads
  with peak RSS around 46 MiB; throughput saturates once the input exceeds
  roughly 1.6 GiB.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
