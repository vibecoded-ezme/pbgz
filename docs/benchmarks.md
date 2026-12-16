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
| Date | 2026-12-16 |
| Variance | repeated runs of the same command vary by several percent; values in different tables are independent runs |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | [1.27](https://github.com/ebiggers/libdeflate/blob/d168ceba9e89e6db03f463dfb0b05e1cf5dd2cf3/programs/gzip.c) | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | [2.8](https://github.com/madler/pigz/tree/fe4894f57739e3039a2ffc2a2a360d35e19bacbe) | zlib 1.4 | zlib 1.4 |
| `bgzip` | [htslib 1.25](https://github.com/samtools/htslib/tree/20b9f2a85371732a10f4ea285b9708ceb2dd41e2) | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |
| `tigz` | [0.5.1](https://github.com/tmaklin/tigz/tree/f4e88b5d1ae2933b672d269fc4b224182d726f70) | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.6.0 | libdeflate 1.27 | libdeflate 1.27 (BGZF and single-thread gzip), pidb 1.0.0 (`pigz -i` gzip), rapidgzip 0.16.2 + zlib-ng 2.3.3 (other parallel gzip) |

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
  pbgz decodes each 64 KiB BGZF block directly with libdeflate, decodes
  independent-block `pigz -i` gzip with pidb (same libdeflate backend), and
  falls back to rapidgzip only for other generic gzip; tigz uses rapidgzip
  0.10.1 for all gzip. Their independent-block sizes also differ: pbgz writes
  64 KiB BGZF blocks, tigz uses 128 KiB chunks by default.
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
| 1 | 2.883× / 261.0 | 2.743× / 120.4 | 2.837× / 252.0 | 2.792× / 288.1 |
| 6 | 3.139× / 123.7 | 3.106× / 36.5 | 3.078× / 127.7 | 3.019× / 135.9 |
| 9 | 3.177× / 65.3 | 3.132× / 15.1 | 3.111× / 61.1 | 3.048× / 73.9 |
| 12 | 3.277× / 12.9 | — | 3.204× / 12.3 | 3.134× / 12.8 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 664.3 | 2.837× / 845.6 | 2.792× / 1538.7 |
| 6 | 3.106× / 207.9 | 3.078× / 466.7 | 3.019× / 716.6 |
| 9 | 3.132× / 86.8 | 3.111× / 225.2 | 3.048× / 387.5 |
| 12 | — | 3.204× / 53.8 | 3.134× / 71.4 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 834.2 | 2.837× / 1121.4 | 2.792× / 1918.4 |
| 6 | 3.106× / 308.4 | 3.078× / 578.3 | 3.019× / 821.4 |
| 9 | 3.132× / 136.9 | 3.111× / 289.7 | 3.048× / 453.8 |
| 12 | — | 3.204× / 72.3 | 3.134× / 88.2 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 821 MB/s, against 578 MB/s for tigz and 308 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 88.2 MB/s and tigz 72.3 MB/s. With
one thread pbgz matches or beats libdeflate's own gzip program at every level
(288.1 vs 261.0 MB/s at level 1, 12.8 vs 12.9 at level 12), because it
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
directly with libdeflate, one call per block across the worker pool. For every
non-BGZF file up to 512 MiB compressed it first reads the input and scans for
the nine-byte `pigz -i` marker; if it is present, the file is decoded with pidb,
a block-parallel libdeflate decoder that streams decoded blocks in order.
Otherwise pbgz continues with the general path: rapidgzip at multiple threads
with a chunk that scales with the input size, or a single whole-file libdeflate
stream at one thread up to 256 MiB. Above 256 MiB single-threaded generic gzip,
the ISA-L-disabled build used here falls back to zlib-ng, while ISA-L-enabled
builds stream it with ISA-L (see [ISA-L](#isa-l)).

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1006.4 | — | — |
| pigz | 443.0 | — | — |
| bgzip | 448.5 | — | — |
| tigz | 992.8 | 691.1 | 884.2 |
| pbgz | 859.5 | 1058.6 | 1299.1 |

### Independent-block gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 993.9 | — | — |
| pigz | 442.6 | — | — |
| bgzip | 446.4 | — | — |
| tigz | 970.6 | 817.1 | 1067.0 |
| pbgz | 961.9 | 2966.0 | 3301.7 |

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 938.7 | — | — |
| pigz | 432.7 | — | — |
| bgzip | 1022.6 | 5462.7 | 6364.0 |
| tigz | 894.8 | 1988.4 | 2573.8 |
| pbgz | 1022.8 | 5387.7 | 6870.9 |

pbgz and bgzip are close on BGZF: 1023 MB/s each at one thread, bgzip 1% ahead
at six (5.46 vs 5.39 GB/s), and pbgz 8% ahead at twelve (6.87 vs 6.36 GB/s).
tigz reaches 1.99 and 2.57 GB/s at six and twelve. The pbgz BGZF path decodes
each independent block with one libdeflate call instead of routing it through
rapidgzip's marker/window decoder.

Generic gzip is pbgz's weakest case relative to its own `pigz -i` path: pbgz
reaches 1299 MB/s at twelve threads against tigz's 884, while at one thread
tigz (993) and `libdeflate-gzip` (1006) lead pbgz's 860. The marker scan reads
every non-BGZF input of up to 512 MiB once before decoding starts, which adds a
full extra pass over the compressed file; on this 67.5 MB input that pass is
about 30 ms. Without it the rapidgzip path reached 1.6 GB/s at twelve threads,
as measured for 0.5.0.

`pigz -i` writes independent deflate blocks, which is exactly what pidb decodes.
This is pbgz's largest lead: 2966 MB/s at six threads and 3302 at twelve,
against 817 and 1067 for tigz and 1728 and 2254 for pbgz's own rapidgzip path
in 0.5.0. Single-thread is 962 MB/s, level with tigz's 971. pidb writes decoded
blocks straight to the output and peaks at 72-76 MiB RSS at every thread count,
against 103-170 MiB for the rapidgzip path on generic gzip. bgzip ignores block
independence and stays single-threaded on both gzip inputs.

## bgzip vs pbgz

Both write BGZF with 64 KiB blocks and the same libdeflate build. At the
matched levels below, their compressed files were byte-identical (SHA-256), so
the ratios are exactly equal; only speed differs.

`bgzip` exposes levels 0-9 and maps 9 to libdeflate 12. There is no bgzip level
that maps to libdeflate 9.

| libdeflate level | bgzip level | pbgz 1T | bgzip 1T | pbgz 6T | bgzip 6T | pbgz 12T | bgzip 12T |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 285.0 | 273.2 | 1541.1 | 1385.9 | 1852.0 | 1578.0 |
| 6 | 5 | 135.6 | 132.2 | 715.9 | 662.8 | 811.3 | 782.9 |
| 12 | 9 | 12.9 | 13.0 | 71.2 | 71.1 | 88.1 | 88.4 |

Compression speed is nearly identical; pbgz is ahead at levels 1 and 6 (2-17%
depending on level and thread count), and level 12 is a tie.

On the shared BGZF input from the table above:

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 1022.8 | 1022.6 |
| 6 | 5387.7 | 5462.7 |
| 12 | 6870.9 | 6364.0 |

At one thread they are equal, at six bgzip is about 1% ahead, and at twelve pbgz
is about 8% ahead. pbgz is the faster compressor; the decompression race is
close to a draw, with pbgz ahead at high thread counts.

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
| 1024 | 1114 | 1398 | 262 MiB |
| 2048 | 1167 | 1436 | 300 MiB |
| 4096 | 1280 | 1537 | 348 MiB |
| 8192 | 1250 | 1460 | 593 MiB |
| 16384 | 1184 | 1373 | 830 MiB |
| auto (4.2 MiB) | 1297 | 1581 | 334 MiB |

The scaled default lands on the optimum here (about 4 MiB). For a 3.2 GiB
stream (above the 512 MiB scan limit) it picks the 16 MiB cap, which gives
2.38 GB/s at 12 threads against 2.41 GB/s for the largest explicit setting and
2.15 GB/s at 4 MiB. On the 202 MiB corpus it picks about 1 MiB, which is within
1% of the best chunk size at every thread count. Peak RSS grows with the chunk
size (about 0.8 GiB with 16 MiB chunks at 12 threads), on top of the
compressed-input copy made for the pidb marker scan (about 262 MiB for this
270 MB input).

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
| 1× `silesia.tar` | 202.1 MiB | 0.030 s | 7015 | 9.9 MiB | 944% |
| 2× | 404.3 MiB | 0.065 s | 6496 | 9.9 MiB | 867% |
| 4× | 808.5 MiB | 0.114 s | 7418 | 10.0 MiB | 989% |
| 8× | 1617.0 MiB | 0.226 s | 7494 | 10.1 MiB | 1001% |
| 16× | 3234.1 MiB | 0.470 s | 7212 | 10.3 MiB | 955% |
| 24× | 4851.1 MiB | 0.696 s | 7309 | 10.0 MiB | 967% |
| random 256 MiB | 256.0 MiB | 0.031 s | 8640 | 10.0 MiB | 189% |
| random 1 GiB | 1024.0 MiB | 0.114 s | 9430 | 10.0 MiB | 195% |

### Thread scaling

CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 1016 (98%) | 9.9 MiB | 5425 (601%) | 9.9 MiB | 7015 (944%) | 9.9 MiB |
| 2× | 404.3 MiB | 1036 (99%) | 9.9 MiB | 5661 (611%) | 10.0 MiB | 6496 (867%) | 9.9 MiB |
| 4× | 808.5 MiB | 1048 (99%) | 10.0 MiB | 5855 (630%) | 10.0 MiB | 7418 (989%) | 10.0 MiB |
| 8× | 1617.0 MiB | 1043 (99%) | 10.0 MiB | 5779 (633%) | 10.0 MiB | 7494 (1001%) | 10.1 MiB |
| 16× | 3234.1 MiB | 1045 (99%) | 10.2 MiB | 5890 (638%) | 10.2 MiB | 7212 (955%) | 10.3 MiB |
| 24× | 4851.1 MiB | 1043 (99%) | 10.0 MiB | 5907 (639%) | 10.0 MiB | 7309 (967%) | 10.0 MiB |
| random 256 MiB | 256.0 MiB | 6511 (100%) | 10.0 MiB | 9255 (193%) | 10.0 MiB | 8640 (189%) | 10.0 MiB |
| random 1 GiB | 1024.0 MiB | 6514 (96%) | 10.0 MiB | 9423 (194%) | 10.0 MiB | 9430 (195%) | 10.0 MiB |

### Individual files

Aggregate is total bytes divided by the sum of the per-file times, not an
average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 806 | 2295 | 2336 | 10.0 MiB | 437% |
| mozilla | 48.8 MiB | 808 | 3834 | 4271 | 10.0 MiB | 702% |
| mr | 9.5 MiB | 898 | 2476 | 2421 | 10.0 MiB | 431% |
| nci | 32.0 MiB | 2348 | 7251 | 7637 | 10.0 MiB | 493% |
| ooffice | 5.9 MiB | 516 | 1478 | 1445 | 10.0 MiB | 397% |
| osdb | 9.6 MiB | 813 | 2428 | 2241 | 10.1 MiB | 402% |
| reymont | 6.3 MiB | 923 | 1983 | 1885 | 10.0 MiB | 318% |
| samba | 20.6 MiB | 1150 | 4009 | 4204 | 10.0 MiB | 540% |
| sao | 6.9 MiB | 471 | 1542 | 1583 | 10.1 MiB | 485% |
| webster | 39.5 MiB | 1069 | 4617 | 5038 | 10.0 MiB | 676% |
| xml | 5.1 MiB | 1268 | 1269 | 1239 | 10.2 MiB | 100% |
| x-ray | 8.1 MiB | 480 | 1483 | 1720 | 10.0 MiB | 517% |
| aggregate | 202.1 MiB | 930 | 3158 | 3294 | — | — |

Concatenated throughput stays flat at about 7.4 GB/s from 4× to 24× at twelve
threads; one thread stays near 1.04 GB/s and six threads reach 5.9 GB/s. The
per-file startup and the final partial chunk are amortized as the input grows.

On Silesia data, CPU utilisation tracks the thread count: about 98-100% at one
thread, 600-640% at six, and 870-1000% at twelve. The 12-thread result is below
the 1200% ceiling because of memory bandwidth and SMT. Random data is limited
elsewhere: stored blocks are mostly a copy, so six and twelve threads both sit
near 9 GB/s and use only about two cores' worth of CPU between them. Peak RSS
is about 10 MiB everywhere, independent of input size and thread count.

Individual files aggregate 930 / 3158 / 3294 MB/s at 1/6/12 threads. Small files
parallelize too: dickens (9.7 MiB) goes from 806 to 2336 MB/s. Files of only a
few megabytes still lose to per-file and thread-startup overhead, which is why
`xml` (5.1 MiB) stays flat at about 1.25 GB/s.

### ISA-L

ISA-L no longer affects BGZF decompression: the per-block decoder is libdeflate
only, and the two builds measure the same within run-to-run variance (6.3-7.0
GB/s across alternating 12-thread runs on the 202 MiB corpus). It still matters
for generic gzip:

| Case | Threads | ISA-L off | ISA-L on |
| --- | ---: | ---: | ---: |
| gzip 202 MiB, libdeflate whole-file | 1 | 873 | 869 |
| gzip 809 MiB, streaming | 1 | 769 | 832 |
| gzip 202 MiB, rapidgzip | 12 | 1316 | 1514 |
| gzip 809 MiB, rapidgzip | 12 | 1595 | 2058 |

Single-threaded gzip up to 256 MiB is libdeflate in both builds, so ISA-L makes
no difference there. Above 256 MiB, ISA-L streaming replaces zlib-ng's `gzread`
and adds about 8% at one thread; the parallel rapidgzip path gains 15-29% from
ISA-L's Huffman decoding. The pidb path uses the libdeflate backend in both
builds, so its numbers do not depend on ISA-L.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2-4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and matches libdeflate's own gzip program at one thread (with a lower ratio
  because of its BGZF blocks).
- On BGZF, pbgz, bgzip, and tigz are all around 0.9-1.0 GB/s at one thread. At
  six threads pbgz and bgzip reach 5.4-5.5 GB/s while tigz reaches 2.0, and at
  twelve pbgz leads at 6.9 GB/s against 6.4 for bgzip and 2.6 for tigz.
- Independent-block `pigz -i` gzip is pbgz's largest lead: 3.3 GB/s at 12
  threads with pidb, versus 1.1 GB/s for tigz and 2.3 GB/s for pbgz's own
  rapidgzip path in 0.5.0.
- Generic gzip is pbgz's weakest case: 1.30 GB/s at 12 threads against 0.88 for
  tigz and 1.61 for pbgz before the 0.6.0 marker scan, which reads non-BGZF
  inputs up to 512 MiB once before decoding.
- Large BGZF inputs decompress at about 7.3 GB/s with 12 threads and about
  10 MiB of peak RSS; throughput is flat from 4× to 24× (808 MiB to 4.7 GiB).
  ISA-L is not needed for BGZF anymore.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
