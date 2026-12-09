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
| `pbgz` | 0.3.3 | libdeflate 1.27 | rapidgzip 0.16.2 + zlib-ng 2.3.3 |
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
| 1 | 2.883× / 270.1 | 2.743× / 125.0 | 2.837× / 258.5 | 2.792× / 291.8 |
| 6 | 3.139× / 128.1 | 3.106× / 36.9 | 3.078× / 129.0 | 3.019× / 136.3 |
| 9 | 3.177× / 65.4 | 3.132× / 15.2 | 3.111× / 61.4 | 3.048× / 76.0 |
| 12 | 3.277× / 12.9 | — | 3.204× / 12.5 | 3.134× / 13.0 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 688.3 | 2.837× / 909.0 | 2.792× / 1689.9 |
| 6 | 3.106× / 211.7 | 3.078× / 479.4 | 3.019× / 762.4 |
| 9 | 3.132× / 88.1 | 3.111× / 231.1 | 3.048× / 416.6 |
| 12 | — | 3.204× / 55.8 | 3.134× / 72.8 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 870.6 | 2.837× / 1232.8 | 2.792× / 2043.1 |
| 6 | 3.106× / 320.3 | 3.078× / 605.3 | 3.019× / 858.1 |
| 9 | 3.132× / 142.8 | 3.111× / 289.0 | 3.048× / 480.5 |
| 12 | — | 3.204× / 75.9 | 3.134× / 91.5 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 858 MB/s, against 605 MB/s for tigz and 320 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 91.5 MB/s and tigz 75.9 MB/s. With
one thread pbgz is level with `libdeflate-gzip` at level 12 (13.0 vs 12.9 MB/s).

## Decompression

These measurements use the same three inputs for every decompressor, rather than
each tool's own output:

- BGZF: pbgz level 6, 70,212,781 bytes.
- gzip: libdeflate-gzip level 6, 67,511,246 bytes.
- Independent-block gzip: `pigz -6 -i`, 69,610,749 bytes.

All three decompress to the same 211,948,032-byte corpus. `libdeflate-gzip` and
pigz decompress single-threaded; their 6- and 12-thread entries are not
applicable. pigz does not parallelize decompression. pbgz detects BGZF and uses
a 256 KiB chunk for it, versus 1 MiB for generic gzip. The pbgz rows use the
ISA-L-disabled build, matching the other tool comparisons.

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 940.4 | — | — |
| pigz | 435.5 | — | — |
| tigz | 890.8 | 1998.5 | 2505.9 |
| pbgz | 773.1 | 2581.7 | 3512.9 |
| bgzip | 1018.9 | 5255.2 | 5892.7 |

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1003.4 | — | — |
| pigz | 453.5 | — | — |
| tigz | 1007.5 | 697.6 | 908.9 |
| pbgz | 835.8 | 1257.6 | 1635.1 |
| bgzip | 447.2 | 447.4 | 448.1 |

### Independent-block gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 995.6 | — | — |
| pigz | 432.2 | — | — |
| tigz | 978.3 | 809.4 | 1079.3 |
| pbgz | 825.4 | 1704.1 | 2203.8 |
| bgzip | 446.8 | 439.4 | 439.8 |

On BGZF at 6 and 12 threads, bgzip is the fastest decompressor. pbgz is second
(2582 and 3513 MB/s), ahead of tigz (1999 and 2506); at one thread tigz is
somewhat faster (891 vs 773). On plain gzip, pbgz's newer rapidgzip is clearly
faster than tigz's pinned 0.10.1 at multiple threads (1635 vs 909 MB/s at 12
threads), while tigz is ahead single-threaded (1008 vs 836). bgzip does not
parallelize plain gzip and stays near 447 MB/s.

`pigz -i` writes independent deflate blocks, which helps every parallel decoder:
pbgz rises from 1635 to 2204 MB/s at 12 threads and tigz from 909 to 1079,
because parallel workers can start at more block boundaries instead of
reconstructing the bitstream ahead of their chunk. pbgz's BGZF path is still
faster than its `pigz -i` path (3513 vs 2204), since 64 KiB BGZF blocks give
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
| 1 | 1 | 1 | 294.2 | 278.7 | 1652.4 | 1458.1 | 1987.5 | 1660.6 |
| 6 | 6 | 5 | 136.2 | 135.3 | 737.0 | 693.4 | 836.7 | 802.4 |
| 12 | 12 | 9 | 13.1 | 13.1 | 71.2 | 71.4 | 88.5 | 89.1 |

Compression speed is nearly identical; pbgz is slightly ahead at levels 1 and
6, and level 12 is a tie.

On the shared BGZF input from the table above:

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 768.1 | 1022.9 |
| 6 | 2529.9 | 5320.8 |
| 12 | 3520.1 | 5939.2 |

bgzip's decompressor is about 1.3× faster at one thread, 2.1× at six, and 1.7×
at twelve. pbgz is the faster compressor, bgzip the faster BGZF decompressor.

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
| 1× `silesia.tar` | 202.1 MiB | 0.048 s | 4372 | 38.2 MiB | 901% | 3387 | 1.29× |
| 2× | 404.3 MiB | 0.090 s | 4702 | 40.5 MiB | 945% | 3768 | 1.25× |
| 4× | 808.5 MiB | 0.185 s | 4574 | 42.8 MiB | 900% | 3748 | 1.22× |
| 8× | 1617.0 MiB | 0.343 s | 4942 | 43.1 MiB | 958% | 3938 | 1.25× |
| 16× | 3234.1 MiB | 0.679 s | 4995 | 44.3 MiB | 955% | 3976 | 1.26× |
| 24× | 4851.1 MiB | 1.007 s | 5052 | 46.0 MiB | 954% | 3991 | 1.27× |
| random 256 MiB | 256.0 MiB | 0.028 s | 9568 | 21.8 MiB | 723% | 7660 | 1.25× |
| random 1 GiB | 1024.0 MiB | 0.095 s | 11350 | 23.2 MiB | 740% | 9536 | 1.19× |

### Thread scaling

ISA-L build. CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 775 (99%) | 14.8 MiB | 3165 (522%) | 24.9 MiB | 4372 (901%) | 38.2 MiB |
| 2× | 404.3 MiB | 773 (98%) | 14.8 MiB | 3273 (528%) | 24.7 MiB | 4702 (945%) | 40.5 MiB |
| 4× | 808.5 MiB | 784 (99%) | 14.8 MiB | 3511 (537%) | 26.1 MiB | 4574 (900%) | 42.8 MiB |
| 8× | 1617.0 MiB | 784 (99%) | 14.8 MiB | 3535 (546%) | 26.1 MiB | 4942 (958%) | 43.1 MiB |
| 16× | 3234.1 MiB | 792 (99%) | 14.8 MiB | 3688 (550%) | 27.7 MiB | 4995 (955%) | 44.3 MiB |
| 24× | 4851.1 MiB | 794 (99%) | 14.8 MiB | 3757 (552%) | 28.0 MiB | 5052 (954%) | 46.0 MiB |
| random 256 MiB | 256.0 MiB | 6112 (99%) | 14.8 MiB | 7963 (485%) | 11.2 MiB | 9568 (723%) | 21.8 MiB |
| random 1 GiB | 1024.0 MiB | 6642 (99%) | 14.8 MiB | 9531 (506%) | 12.3 MiB | 11350 (740%) | 23.2 MiB |

### Individual files

ISA-L build. Aggregate is total bytes divided by the sum of the per-file
times, not an average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 528 | 550 | 546 | 14.7 MiB | 97% |
| mozilla | 48.8 MiB | 642 | 2454 | 2582 | 21.4 MiB | 784% |
| mr | 9.5 MiB | 633 | 620 | 637 | 14.8 MiB | 98% |
| nci | 32.0 MiB | 1601 | 1647 | 1713 | 14.8 MiB | 99% |
| ooffice | 5.9 MiB | 406 | 412 | 416 | 14.8 MiB | 99% |
| osdb | 9.6 MiB | 617 | 1797 | 1759 | 17.7 MiB | 506% |
| reymont | 6.3 MiB | 652 | 651 | 670 | 14.8 MiB | 98% |
| samba | 20.6 MiB | 848 | 2498 | 2258 | 23.4 MiB | 633% |
| sao | 6.9 MiB | 410 | 1264 | 1243 | 14.9 MiB | 545% |
| webster | 39.5 MiB | 743 | 2973 | 3268 | 22.8 MiB | 786% |
| xml | 5.1 MiB | 885 | 936 | 997 | 14.8 MiB | 99% |
| x-ray | 8.1 MiB | 370 | 1387 | 1515 | 15.1 MiB | 656% |
| aggregate | 202.1 MiB | 694 | 1444 | 1480 | — | — |

Concatenated throughput rises from 4.4 GB/s at 1× to about 5 GB/s by 8× and
5.1 GB/s at 24×; one thread stays flat near 780 MB/s and six threads reach
3.8 GB/s. The fixed per-file startup and the final partial chunk are amortized
as the input grows.

On Silesia data, CPU utilisation tracks the thread count: about 99% at one
thread, 520–560% at six, and 900–970% at twelve. The 12-thread result is below
the 1200% ceiling because of memory bandwidth and SMT. Peak RSS stays small:
14.8 MiB at one thread, 25–28 MiB at six, and 38–46 MiB at twelve across the
whole 202 MiB to 4.7 GiB range. Random data uses 485–510% at six and 720–740%
at twelve, and needs less memory (22–23 MiB at twelve).

ISA-L adds 22–29% on compressible Silesia data and 19–25% on random stored
blocks; it is the maximum-performance configuration. The individual files
aggregate 694 / 1444 / 1480 MB/s at 1/6/12 threads, with twelve threads only
2.5% ahead of six. Files whose compressed size is below `max(4 MiB, 4 × chunk)`
(4 MiB here) stay single-threaded: dickens, mr, nci, ooffice, reymont, and xml.
Small-file and per-file overhead dominate, so many small BGZF files are much
harder to parallelize than one large file.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2–4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and is at least as fast as `libdeflate-gzip` at one thread (with a lower
  ratio because of its BGZF blocks).
- bgzip is the fastest BGZF decompressor. pbgz is second at multiple threads,
  ahead of tigz, and its newer rapidgzip is clearly faster on plain gzip.
- With ISA-L, pbgz reaches about 5.1 GB/s on large BGZF inputs at 12 threads
  with peak RSS around 46 MiB; throughput saturates once the input exceeds
  roughly 1.6 GiB.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
