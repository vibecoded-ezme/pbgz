# Benchmarks

Single-machine measurements of pbgz against other gzip/BGZF tools. Treat the
absolute numbers as indicative; the relative behavior is the useful part.

## Setup

| Item | Value |
| --- | --- |
| CPU | AMD Ryzen 5 5600, 6 cores / 12 threads |
| Memory | 31 GiB |
| OS | Arch Linux, kernel 7.3.8-zen1 |
| Compiler | GCC 16.2.1 |
| Corpus | Silesia tar, 211,948,032 bytes (202.1 MiB) |
| Storage | tmpfs (`/tmp`), so the timings exclude disk I/O |
| Repetitions | one warm-up plus five measured runs; median reported |
| Date | 2026-12-13 |
| Variance | repeated runs of the same command vary by several percent; values in different tables are independent runs |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | [1.27](https://github.com/ebiggers/libdeflate/blob/d168ceba9e89e6db03f463dfb0b05e1cf5dd2cf3/programs/gzip.c) | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | [2.8](https://github.com/madler/pigz/tree/fe4894f57739e3039a2ffc2a2a360d35e19bacbe) | zlib 1.4 | zlib 1.4 |
| `bgzip` | [htslib 1.25](https://github.com/samtools/htslib/tree/20b9f2a85371732a10f4ea285b9708ceb2dd41e2) | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |
| `tigz` | [0.5.1](https://github.com/tmaklin/tigz/tree/f4e88b5d1ae2933b672d269fc4b224182d726f70) | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.5.0 | libdeflate 1.27 | libdeflate 1.27 (BGZF and single-thread gzip), rapidgzip 0.16.2 + zlib-ng 2.3.3 (parallel gzip) |

`pbgz` was built in Release mode with default options: ISA-L 2.32.1 enabled
except where noted, mimalloc/LTO/native tuning off. The tool-comparison tables
use an ISA-L-disabled build; the
[ISA-L](#isa-l) section also measures an otherwise identical ISA-L-enabled
build. `tigz` was built in Release mode without native tuning or LTO. The
`bgzip` build statically links the same libdeflate 1.27 used by the other
libdeflate tools. `libdeflate-gzip` was built from that same 1.27 source; the
distribution's 1.26 binary is markedly slower at levels 9 and 12.

### Fairness notes

- GNU gzip and pigz cannot use libdeflate: gzip has its own deflate
  implementation, and pigz uses the streaming zlib API that libdeflate does not
  provide. The gzip row therefore uses `libdeflate-gzip`, libdeflate's own
  gzip-compatible program. `pigz` is included as a stock-zlib reference and is
  not part of the libdeflate comparison.
- `tigz` and `pbgz` both compress with libdeflate. They decompress differently:
  pbgz decodes each 64 KiB BGZF block directly with libdeflate and uses
  rapidgzip only for generic gzip, while tigz uses rapidgzip 0.10.1 for both.
  Their independent-block sizes also differ: pbgz writes 64 KiB BGZF blocks,
  tigz uses 128 KiB chunks by default.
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
| 1 | 2.883× / 257.9 | 2.743× / 122.7 | 2.837× / 252.8 | 2.792× / 288.6 |
| 6 | 3.139× / 128.0 | 3.106× / 36.4 | 3.078× / 129.1 | 3.019× / 131.8 |
| 9 | 3.177× / 64.6 | 3.132× / 15.1 | 3.111× / 62.1 | 3.048× / 72.5 |
| 12 | 3.277× / 12.8 | — | 3.204× / 12.4 | 3.134× / 12.8 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 654.7 | 2.837× / 852.5 | 2.792× / 1555.2 |
| 6 | 3.106× / 207.9 | 3.078× / 455.4 | 3.019× / 721.4 |
| 9 | 3.132× / 86.9 | 3.111× / 233.5 | 3.048× / 396.6 |
| 12 | — | 3.204× / 54.6 | 3.134× / 71.7 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 827.4 | 2.837× / 1135.6 | 2.792× / 1844.1 |
| 6 | 3.106× / 307.0 | 3.078× / 585.4 | 3.019× / 836.0 |
| 9 | 3.132× / 138.3 | 3.111× / 291.7 | 3.048× / 464.3 |
| 12 | — | 3.204× / 73.1 | 3.134× / 88.8 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 836 MB/s, against 585 MB/s for tigz and 307 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 88.8 MB/s and tigz 73.1 MB/s. With
one thread pbgz is at least level with libdeflate's own gzip program at every
level (288.6 vs 257.9 MB/s at level 1, 12.8 vs 12.8 at level 12), because it
compresses independent 64 KiB blocks with a small window instead of one 202 MiB
stream.

## Decompression

These measurements use the same three inputs for every decompressor, rather than
each tool's own output:

- BGZF: pbgz level 6, 70,212,781 bytes.
- gzip: libdeflate-gzip level 6, 67,511,246 bytes.
- Independent-block gzip: `pigz -6 -i`, 69,610,749 bytes.

All three decompress to the same 211,948,032-byte corpus. `libdeflate-gzip` and
pigz decompress single-threaded; their 6- and 12-thread entries are not
applicable. pigz does not parallelize decompression. pbgz decodes BGZF blocks
directly with libdeflate, one call per block across the worker pool, and uses
rapidgzip for generic gzip with a chunk that scales with the input size. At one
thread it decodes generic gzip as a single whole-file stream with libdeflate up
to 256 MiB; above that, the ISA-L-disabled build used here falls back to
zlib-ng, while ISA-L-enabled builds stream it with ISA-L (see [ISA-L](#isa-l)).

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1013.9 | — | — |
| pigz | 449.1 | — | — |
| bgzip | 444.9 | — | — |
| tigz | 979.5 | 711.0 | 899.5 |
| pbgz | 962.4 | 1269.0 | 1612.5 |

### Independent-block gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 977.0 | — | — |
| pigz | 443.7 | — | — |
| bgzip | 447.4 | — | — |
| tigz | 971.6 | 818.8 | 1103.5 |
| pbgz | 958.2 | 1728.2 | 2253.9 |

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 973.7 | — | — |
| pigz | 433.9 | — | — |
| bgzip | 1022.0 | 5303.0 | 6192.0 |
| tigz | 899.0 | 2044.9 | 2558.9 |
| pbgz | 1010.0 | 5534.0 | 7014.0 |

pbgz and bgzip are close on BGZF: 1010 vs 1022 MB/s at one thread and 5.53 vs
5.30 GB/s at six; at twelve pbgz pulls ahead, 7.01 vs 6.19 GB/s. tigz reaches
2.04 and 2.56 GB/s at six and twelve. The gain over pbgz 0.4.1's rapidgzip path
comes from decoding each independent BGZF block with one libdeflate call
instead of routing it through rapidgzip's marker/window decoder.

On plain gzip, pbgz's newer rapidgzip is clearly faster than tigz's pinned
0.10.1 at multiple threads (1613 vs 900 MB/s at 12 threads), and single-threaded
pbgz reaches 962 MB/s, close to tigz's 980 and `libdeflate-gzip`'s 1014. bgzip
does not parallelize plain gzip and stays near 445 MB/s.

`pigz -i` writes independent deflate blocks, which helps every parallel decoder:
pbgz rises from 1613 to 2254 MB/s at 12 threads and tigz from 900 to 1104,
because parallel workers can start at more block boundaries instead of
reconstructing the bitstream ahead of their chunk. bgzip ignores the
independence and remains single-threaded on generic gzip.

## bgzip vs pbgz

Both write BGZF with 64 KiB blocks and the same libdeflate build. At the
matched levels below, their compressed files were byte-identical (SHA-256), so
the ratios are exactly equal; only speed differs.

`bgzip` exposes levels 0-9 and maps 9 to libdeflate 12. There is no bgzip level
that maps to libdeflate 9.

| libdeflate level | bgzip level | pbgz 1T | bgzip 1T | pbgz 6T | bgzip 6T | pbgz 12T | bgzip 12T |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 288.6 | 273.8 | 1555.2 | 1379.1 | 1844.1 | 1590.8 |
| 6 | 5 | 131.8 | 134.0 | 721.4 | 669.9 | 836.0 | 762.5 |
| 12 | 9 | 12.8 | 13.1 | 71.7 | 71.5 | 88.8 | 88.8 |

Compression speed is nearly identical; pbgz is slightly ahead at level 1,
slightly behind at level 6, and level 12 is a tie.

On the shared BGZF input from the table above:

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 1010.0 | 1022.0 |
| 6 | 5534.0 | 5303.0 |
| 12 | 7014.0 | 6192.0 |

At one thread bgzip is marginally ahead (1%), at six threads pbgz is about 4%
ahead, and at twelve it is about 13% ahead. pbgz is the faster compressor; the
decompression race is now close to a draw, with pbgz ahead at high thread
counts.

## Decompression chunk size

`-b` only affects generic gzip. BGZF blocks are dispatched individually
regardless of `-b`. For generic gzip the default chunk is scaled with the
compressed input, `clamp(compressed size / 64, 1 MiB, 16 MiB)`: rapidgzip's
per-chunk window work dominates on large files, while small files still need
enough chunks to fill the pool.

Sweep over a 809 MiB concatenated gzip stream (270 MB compressed), output to
`/dev/null`, median of five runs:

| `-b` KiB | 6T MB/s | 12T MB/s | 12T RSS |
| ---: | ---: | ---: | ---: |
| 1024 | 1329 | 1759 | 192 MiB |
| 2048 | 1432 | 1837 | 263 MiB |
| 4096 | 1605 | 2017 | 356 MiB |
| 8192 | 1541 | 1926 | 597 MiB |
| 16384 | 1444 | 1685 | 819 MiB |
| auto (4.2 MiB) | 1622 | 2042 | 357 MiB |

The scaled default lands on the optimum here (about 4 MiB). For a 3.2 GiB
stream it picks the 16 MiB cap, which gives 2.42 GB/s at 12 threads against
2.46 GB/s for the largest explicit setting and 2.17 GB/s at 4 MiB. On the
202 MiB corpus it picks about 1 MiB, which is within 1% of the best chunk size
at every thread count. Peak RSS grows with the chunk size (about 1.1 GiB with
16 MiB chunks at 12 threads), which is why the cap stays at 16 MiB.

## Large-corpus scaling

Everything here is BGZF at level 6, decompressed with the default settings.
Each process writes to `/dev/null`; wall time and CPU time come from `wait4`,
peak RSS from `ru_maxrss`, and CPU utilisation is `(user + sys) / wall`. One
warm-up plus five measured runs; medians are shown. All outputs were verified
against SHA-256. Inputs:

- `silesia.tar` repeated 1, 2, 4, 8, 16, and 24 times (202 MiB to 4.74 GiB).
- Random data, 256 MiB and 1 GiB.
- The 12 individual Silesia corpus files.

### Twelve threads

| Input | Uncompressed | Time | MB/s | RSS | CPU |
| --- | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 0.031 s | 6808 | 10.0 MiB | 910% |
| 2× | 404.3 MiB | 0.063 s | 6762 | 10.1 MiB | 893% |
| 4× | 808.5 MiB | 0.111 s | 7667 | 10.0 MiB | 1016% |
| 8× | 1617.0 MiB | 0.228 s | 7443 | 10.0 MiB | 981% |
| 16× | 3234.1 MiB | 0.460 s | 7367 | 10.2 MiB | 968% |
| 24× | 4851.1 MiB | 0.690 s | 7369 | 10.0 MiB | 970% |
| random 256 MiB | 256.0 MiB | 0.032 s | 8411 | 10.0 MiB | 188% |
| random 1 GiB | 1024.0 MiB | 0.116 s | 9296 | 9.6 MiB | 192% |

### Thread scaling

CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 1023 (99%) | 10.0 MiB | 5190 (588%) | 10.0 MiB | 6808 (910%) | 10.0 MiB |
| 2× | 404.3 MiB | 1030 (99%) | 10.0 MiB | 5647 (616%) | 10.0 MiB | 6762 (893%) | 10.1 MiB |
| 4× | 808.5 MiB | 1043 (99%) | 10.0 MiB | 5800 (631%) | 10.0 MiB | 7667 (1016%) | 10.0 MiB |
| 8× | 1617.0 MiB | 1042 (99%) | 10.0 MiB | 5838 (634%) | 10.0 MiB | 7443 (981%) | 10.0 MiB |
| 16× | 3234.1 MiB | 1041 (98%) | 10.2 MiB | 5839 (637%) | 10.2 MiB | 7367 (968%) | 10.2 MiB |
| 24× | 4851.1 MiB | 1033 (98%) | 10.0 MiB | 5855 (637%) | 10.0 MiB | 7369 (970%) | 10.0 MiB |
| random 256 MiB | 256.0 MiB | 6448 (98%) | 10.0 MiB | 9193 (192%) | 10.0 MiB | 8411 (188%) | 10.0 MiB |
| random 1 GiB | 1024.0 MiB | 6589 (98%) | 9.6 MiB | 9540 (197%) | 9.6 MiB | 9296 (192%) | 9.6 MiB |

### Individual files

Aggregate is total bytes divided by the sum of the per-file times, not an
average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 786 | 2213 | 2289 | 9.6 MiB | 435% |
| mozilla | 48.8 MiB | 798 | 3721 | 4471 | 9.6 MiB | 730% |
| mr | 9.5 MiB | 909 | 2448 | 2483 | 9.8 MiB | 417% |
| nci | 32.0 MiB | 2276 | 7071 | 7486 | 9.6 MiB | 491% |
| ooffice | 5.9 MiB | 532 | 1478 | 1422 | 9.6 MiB | 385% |
| osdb | 9.6 MiB | 821 | 2407 | 2394 | 9.6 MiB | 423% |
| reymont | 6.3 MiB | 939 | 2016 | 1873 | 9.6 MiB | 317% |
| samba | 20.6 MiB | 1144 | 3997 | 4225 | 9.6 MiB | 526% |
| sao | 6.9 MiB | 484 | 1539 | 1525 | 9.6 MiB | 456% |
| webster | 39.5 MiB | 1054 | 4633 | 5220 | 9.6 MiB | 687% |
| xml | 5.1 MiB | 1221 | 1233 | 1212 | 9.9 MiB | 100% |
| x-ray | 8.1 MiB | 484 | 1593 | 1728 | 9.6 MiB | 507% |
| aggregate | 202.1 MiB | 926 | 3137 | 3332 | — | — |

Concatenated throughput stays flat at about 7.4 GB/s from 4× to 24× at twelve
threads; one thread stays near 1.03 GB/s and six threads reach 5.9 GB/s. The
per-file startup and the final partial chunk are amortized as the input grows.

On Silesia data, CPU utilisation tracks the thread count: about 98-100% at one
thread, 590-640% at six, and 890-1020% at twelve. The 12-thread result is below
the 1200% ceiling because of memory bandwidth and SMT. Random data is limited
elsewhere: stored blocks are mostly a copy, so six and twelve threads both sit
near 9 GB/s and use only about two cores' worth of CPU between them. Peak RSS
is now about 10 MiB everywhere, independent of input size and thread count, down
from 38-46 MiB in 0.4.1.

Individual files aggregate 926 / 3137 / 3332 MB/s at 1/6/12 threads. The 4 MiB
single-thread threshold is gone for BGZF, so small files parallelize too:
dickens (9.7 MiB) goes from 786 to 2289 MB/s. Files of only a few megabytes
still lose to per-file and thread-startup overhead, which is why `xml`
(5.1 MB) stays flat at about 1.2 GB/s.

### ISA-L

ISA-L no longer affects BGZF decompression: the per-block decoder is libdeflate
only, and ISA-L-enabled and ISA-L-disabled builds measure the same within
run-to-run variance (both about 7.3 GB/s on the 16× input at 12 threads). It
still matters for generic gzip:

| Case | Threads | ISA-L off | ISA-L on |
| --- | ---: | ---: | ---: |
| gzip 202 MiB, libdeflate whole-file | 1 | 965 | 971 |
| gzip 809 MiB, streaming | 1 | 860 | 953 |
| gzip 202 MiB, rapidgzip | 12 | 1600 | 1892 |
| gzip 809 MiB, rapidgzip | 12 | 2058 | 2876 |

Single-threaded gzip up to 256 MiB is libdeflate in both builds, so ISA-L makes
no difference there. Above 256 MiB, ISA-L streaming replaces zlib-ng's `gzread`
and adds about 11% at one thread; the parallel rapidgzip path gains 18-40% from
ISA-L's Huffman decoding.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2-4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and matches or beats libdeflate's own gzip program at one thread (with a
  lower ratio because of its BGZF blocks).
- On BGZF, pbgz, bgzip, and tigz are all around 0.9-1.0 GB/s at one thread. At
  six threads pbgz and bgzip reach 5.3-5.5 GB/s while tigz reaches 2.0, and at
  twelve pbgz leads at 7.0 GB/s against 6.2 for bgzip and 2.6 for tigz.
- Parallel generic gzip is pbgz's remaining lead: 1.61 GB/s at 12 threads on the
  202 MiB corpus, versus 0.90 GB/s for tigz.
- Large BGZF inputs decompress at about 7.4 GB/s with 12 threads and about
  10 MiB of peak RSS; throughput is flat from 4× to 24× (808 MiB to 4.7 GiB).
  ISA-L is not needed for BGZF anymore.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
