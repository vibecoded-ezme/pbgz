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
| Date | 2026-12-17 |
| Variance | repeated runs of the same command vary by several percent; values in different tables are independent runs |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | [1.27](https://github.com/ebiggers/libdeflate/blob/d168ceba9e89e6db03f463dfb0b05e1cf5dd2cf3/programs/gzip.c) | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | [2.8](https://github.com/madler/pigz/tree/fe4894f57739e3039a2ffc2a2a360d35e19bacbe) | zlib 1.4 | zlib 1.4 |
| `bgzip` | [htslib 1.25](https://github.com/samtools/htslib/tree/20b9f2a85371732a10f4ea285b9708ceb2dd41e2) | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |
| `tigz` | [0.5.1](https://github.com/tmaklin/tigz/tree/f4e88b5d1ae2933b672d269fc4b224182d726f70) | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.6.1 | libdeflate 1.27 | libdeflate 1.27 (BGZF and single-thread gzip), pidb 1.0.0 (`pigz -i` gzip), rapidgzip 0.16.2 + zlib-ng 2.3.3 (other parallel gzip) |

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
| 1 | 2.883× / 266.1 | 2.743× / 122.7 | 2.837× / 255.5 | 2.792× / 281.8 |
| 6 | 3.139× / 128.7 | 3.106× / 36.1 | 3.078× / 126.9 | 3.019× / 133.9 |
| 9 | 3.177× / 65.2 | 3.132× / 15.1 | 3.111× / 61.9 | 3.048× / 72.6 |
| 12 | 3.277× / 12.8 | — | 3.204× / 12.4 | 3.134× / 12.9 |

### Six threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 654.2 | 2.837× / 846.6 | 2.792× / 1543.4 |
| 6 | 3.106× / 207.4 | 3.078× / 461.2 | 3.019× / 716.3 |
| 9 | 3.132× / 86.9 | 3.111× / 225.7 | 3.048× / 396.5 |
| 12 | — | 3.204× / 54.6 | 3.134× / 71.5 |

### Twelve threads

| Level | pigz | tigz | pbgz |
| ---: | ---: | ---: | ---: |
| 1 | 2.746× / 849.5 | 2.837× / 1129.0 | 2.792× / 1912.6 |
| 6 | 3.106× / 308.0 | 3.078× / 585.7 | 3.019× / 837.8 |
| 9 | 3.132× / 138.3 | 3.111× / 287.8 | 3.048× / 463.1 |
| 12 | — | 3.204× / 73.5 | 3.134× / 88.6 |

The ratio ceiling is the single-stream libdeflate output: 3.277× at level 12.
Independent blocks cost ratio because each block restarts the deflate state.
At level 12 that is 3.204× for tigz's larger chunks and 3.134× for pbgz's
64 KiB BGZF blocks, about 2.2% and 4.4% below the single-stream result.

pbgz has the best parallel compression scaling here. At level 6 and 12 threads
it reaches 838 MB/s, against 586 MB/s for tigz and 308 MB/s for pigz. At level
12, among the plain-gzip tools, pbgz reaches 88.6 MB/s and tigz 73.5 MB/s. With
one thread pbgz matches or beats libdeflate's own gzip program at every level
(281.8 vs 266.1 MB/s at level 1, 12.9 vs 12.8 at level 12), because it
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
non-BGZF file up to 512 MiB compressed it probes the first 1 MiB for the
nine-byte `pigz -i` marker; if it is present, the file is decoded with pidb, a
block-parallel libdeflate decoder that streams decoded blocks in order.
Otherwise pbgz continues with the general path: rapidgzip at multiple threads
with a chunk that scales with the input size, or a single whole-file libdeflate
stream at one thread up to 256 MiB. Above 256 MiB single-threaded generic gzip,
the ISA-L-disabled build used here falls back to zlib-ng, while ISA-L-enabled
builds stream it with ISA-L (see [ISA-L](#isa-l)).

### gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 1019.2 | — | — |
| pigz | 443.7 | — | — |
| bgzip | 448.1 | — | — |
| tigz | 982.2 | 697.2 | 913.7 |
| pbgz | 970.7 | 1251.0 | 1574.1 |

### Independent-block gzip input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 997.2 | — | — |
| pigz | 434.9 | — | — |
| bgzip | 441.5 | — | — |
| tigz | 989.7 | 816.4 | 1088.0 |
| pbgz | 955.3 | 2991.0 | 3009.6 |

### BGZF input

| Decompressor | 1 thread | 6 threads | 12 threads |
| --- | ---: | ---: | ---: |
| libdeflate-gzip | 973.4 | — | — |
| pigz | 433.7 | — | — |
| bgzip | 1017.4 | 5241.7 | 6349.1 |
| tigz | 912.8 | 2032.6 | 2486.5 |
| pbgz | 1027.5 | 5581.4 | 6276.8 |

pbgz and bgzip are close on BGZF: pbgz leads at one thread (1028 vs 1017 MB/s)
and by about 6% at six (5.58 vs 5.24 GB/s), while bgzip is about 1% ahead at
twelve (6.35 vs 6.28 GB/s). tigz reaches 2.03 and 2.49 GB/s at six and twelve.
The pbgz BGZF path decodes each independent block with one libdeflate call
instead of routing it through rapidgzip's marker/window decoder.

On generic gzip, pbgz reaches 1574 MB/s at twelve threads against tigz's 914
and 1251 vs 697 at six. At one thread pbgz is 971 MB/s, close to tigz's 982 and
`libdeflate-gzip`'s 1019. These are back in line with pbgz 0.5.0 (1.61 GB/s at
twelve threads, 962 MB/s at one): the pidb marker check probes only the first
1 MiB of a non-BGZF input, so ordinary gzip pays a small prefix read instead of
a whole-file pass.

`pigz -i` writes independent deflate blocks, which is exactly what pidb decodes.
This is pbgz's largest lead: 2991 MB/s at six threads and 3010 at twelve,
against 816 and 1088 for tigz and 1728 and 2254 for pbgz's own rapidgzip path
in 0.5.0. Single-thread is 955 MB/s, close to tigz's 990. pidb writes decoded
blocks straight to the output and peaks at 72-76 MiB RSS at every thread count,
against 115-187 MiB for the rapidgzip path on generic gzip. bgzip ignores block
independence and stays single-threaded on both gzip inputs.

## bgzip vs pbgz

Both write BGZF with 64 KiB blocks and the same libdeflate build. At the
matched levels below, their compressed files were byte-identical (SHA-256), so
the ratios are exactly equal; only speed differs.

`bgzip` exposes levels 0-9 and maps 9 to libdeflate 12. There is no bgzip level
that maps to libdeflate 9.

| libdeflate level | bgzip level | pbgz 1T | bgzip 1T | pbgz 6T | bgzip 6T | pbgz 12T | bgzip 12T |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 1 | 286.7 | 275.3 | 1564.0 | 1404.5 | 1909.4 | 1625.3 |
| 6 | 5 | 134.2 | 132.9 | 729.3 | 674.1 | 822.1 | 763.4 |
| 12 | 9 | 12.9 | 13.0 | 71.3 | 71.3 | 88.3 | 88.4 |

Compression speed is nearly identical; pbgz is ahead at levels 1 and 6 (1-17%
depending on level and thread count), and level 12 is a tie.

On the shared BGZF input from the table above:

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 1027.5 | 1017.4 |
| 6 | 5581.4 | 5241.7 |
| 12 | 6276.8 | 6349.1 |

At one and six threads pbgz is ahead by about 1% and 6%; at twelve bgzip is
about 1% ahead in this run. The two are a close draw at every thread count,
with pbgz ahead at the lower thread counts.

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
| 1024 | 1329 | 1747 | 211 MiB |
| 2048 | 1410 | 1815 | 256 MiB |
| 4096 | 1575 | 1959 | 372 MiB |
| 8192 | 1502 | 1917 | 620 MiB |
| 16384 | 1439 | 1699 | 816 MiB |
| auto (4.2 MiB) | 1606 | 2055 | 353 MiB |

The scaled default lands on the optimum here (about 4 MiB). For a 3.2 GiB
stream (above the 512 MiB pidb input limit) it picks the 16 MiB cap, which
gives 2.39 GB/s at 12 threads against 2.39 GB/s for the largest explicit
setting and 2.15 GB/s at 4 MiB. On the 202 MiB corpus it picks about 1 MiB,
which is within 1% of the best chunk size at every thread count. Peak RSS grows
with the chunk size (about 0.8 GiB with 16 MiB chunks at 12 threads); the 1 MiB
pidb probe buffer is small by comparison.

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
| 1× `silesia.tar` | 202.1 MiB | 0.030 s | 7091 | 10.0 MiB | 958% |
| 2× | 404.3 MiB | 0.063 s | 6714 | 10.0 MiB | 897% |
| 4× | 808.5 MiB | 0.113 s | 7538 | 10.0 MiB | 1012% |
| 8× | 1617.0 MiB | 0.240 s | 7068 | 10.0 MiB | 940% |
| 16× | 3234.1 MiB | 0.470 s | 7218 | 10.2 MiB | 959% |
| 24× | 4851.1 MiB | 0.695 s | 7318 | 10.0 MiB | 970% |
| random 256 MiB | 256.0 MiB | 0.033 s | 8149 | 10.0 MiB | 185% |
| random 1 GiB | 1024.0 MiB | 0.113 s | 9475 | 10.0 MiB | 197% |

### Thread scaling

CPU utilisation is in parentheses.

| Input | Size | 1T MB/s | 1T RSS | 6T MB/s | 6T RSS | 12T MB/s | 12T RSS |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1× `silesia.tar` | 202.1 MiB | 1020 (98%) | 10.1 MiB | 5100 (593%) | 10.0 MiB | 7091 (958%) | 10.0 MiB |
| 2× | 404.3 MiB | 1032 (99%) | 10.0 MiB | 5128 (613%) | 10.0 MiB | 6714 (897%) | 10.0 MiB |
| 4× | 808.5 MiB | 1039 (99%) | 10.0 MiB | 5778 (628%) | 10.1 MiB | 7538 (1012%) | 10.0 MiB |
| 8× | 1617.0 MiB | 1053 (100%) | 10.0 MiB | 5897 (633%) | 10.0 MiB | 7068 (940%) | 10.0 MiB |
| 16× | 3234.1 MiB | 1057 (100%) | 10.2 MiB | 5886 (639%) | 10.3 MiB | 7218 (959%) | 10.2 MiB |
| 24× | 4851.1 MiB | 1051 (99%) | 10.0 MiB | 5902 (638%) | 10.0 MiB | 7318 (970%) | 10.0 MiB |
| random 256 MiB | 256.0 MiB | 6346 (98%) | 10.0 MiB | 8854 (192%) | 10.0 MiB | 8149 (185%) | 10.0 MiB |
| random 1 GiB | 1024.0 MiB | 6608 (98%) | 10.0 MiB | 9787 (199%) | 10.0 MiB | 9475 (197%) | 10.0 MiB |

### Individual files

Aggregate is total bytes divided by the sum of the per-file times, not an
average of the per-file rates.

| File | Size | 1T MB/s | 6T MB/s | 12T MB/s | 12T RSS | 12T CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: |
| dickens | 9.7 MiB | 794 | 2352 | 2369 | 9.8 MiB | 452% |
| mozilla | 48.8 MiB | 805 | 3714 | 4782 | 9.8 MiB | 791% |
| mr | 9.5 MiB | 904 | 2501 | 2454 | 9.8 MiB | 422% |
| nci | 32.0 MiB | 2385 | 7252 | 7291 | 9.8 MiB | 472% |
| ooffice | 5.9 MiB | 520 | 1516 | 1466 | 9.8 MiB | 400% |
| osdb | 9.6 MiB | 838 | 2390 | 2313 | 9.8 MiB | 426% |
| reymont | 6.3 MiB | 946 | 1895 | 1865 | 9.8 MiB | 321% |
| samba | 20.6 MiB | 1141 | 3864 | 4053 | 9.8 MiB | 505% |
| sao | 6.9 MiB | 486 | 1512 | 1492 | 9.8 MiB | 447% |
| webster | 39.5 MiB | 1044 | 4479 | 5178 | 9.8 MiB | 686% |
| xml | 5.1 MiB | 1221 | 1240 | 1256 | 10.0 MiB | 100% |
| x-ray | 8.1 MiB | 488 | 1604 | 1670 | 9.8 MiB | 485% |
| aggregate | 202.1 MiB | 930 | 3128 | 3347 | — | — |

Concatenated throughput stays flat at about 7.2-7.5 GB/s from 4× to 24× at
twelve threads; one thread stays near 1.05 GB/s and six threads reach 5.9 GB/s.
The per-file startup and the final partial chunk are amortized as the input
grows.

On Silesia data, CPU utilisation tracks the thread count: about 98-100% at one
thread, 590-640% at six, and 900-1010% at twelve. The 12-thread result is below
the 1200% ceiling because of memory bandwidth and SMT. Random data is limited
elsewhere: stored blocks are mostly a copy, so six and twelve threads sit near
8-10 GB/s and use only about two cores' worth of CPU between them. Peak RSS is
about 10 MiB everywhere, independent of input size and thread count.

Individual files aggregate 930 / 3128 / 3347 MB/s at 1/6/12 threads. Small files
parallelize too: dickens (9.7 MiB) goes from 794 to 2369 MB/s. Files of only a
few megabytes still lose to per-file and thread-startup overhead, which is why
`xml` (5.1 MiB) stays flat at about 1.25 GB/s.

### ISA-L

ISA-L no longer affects BGZF decompression: the per-block decoder is libdeflate
only, and the two builds measure the same within run-to-run variance (6.3-7.0
GB/s across alternating 12-thread runs on the 202 MiB corpus). It still matters
for generic gzip:

| Case | Threads | ISA-L off | ISA-L on |
| --- | ---: | ---: | ---: |
| gzip 202 MiB, libdeflate whole-file | 1 | 968 | 970 |
| gzip 809 MiB, streaming | 1 | 855 | 1008 |
| gzip 202 MiB, rapidgzip | 12 | 1575 | 1854 |
| gzip 809 MiB, rapidgzip | 12 | 2076 | 2856 |

Single-threaded gzip up to 256 MiB is libdeflate in both builds, so ISA-L makes
no difference there. Above 256 MiB, ISA-L streaming replaces zlib-ng's `gzread`
and adds about 18% at one thread; the parallel rapidgzip path gains 18-38% from
ISA-L's Huffman decoding. The pidb path uses the libdeflate backend in both
builds, so its numbers do not depend on ISA-L.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2-4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and matches libdeflate's own gzip program at one thread (with a lower ratio
  because of its BGZF blocks).
- BGZF: pbgz, bgzip, and tigz are all around 0.9-1.0 GB/s at one thread. At six
  threads pbgz leads at 5.6 GB/s against 5.2 for bgzip and 2.0 for tigz; at
  twelve bgzip and pbgz are tied at 6.3 GB/s while tigz reaches 2.5.
- Independent-block `pigz -i` gzip is pbgz's largest lead: 3.0 GB/s at 12
  threads with pidb, versus 1.1 GB/s for tigz and 2.3 GB/s for pbgz's own
  rapidgzip path in 0.5.0.
- Generic gzip is pbgz's closest case: 1.57 GB/s at 12 threads against 0.91 for
  tigz and 1.61 for pbgz 0.5.0. The 1 MiB pigz-marker probe before pidb keeps
  the cost to a prefix read, so generic gzip stays near its 0.5.0 speed.
- Large BGZF inputs decompress at about 7.2-7.5 GB/s with 12 threads and about
  10 MiB of peak RSS; throughput is flat from 4× to 24× (808 MiB to 4.7 GiB).
  ISA-L is not needed for BGZF anymore.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
