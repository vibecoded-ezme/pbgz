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
| Date | 2026-12-07 |

Tools and backends:

| Tool | Version | Compression | Decompression |
| --- | --- | --- | --- |
| `libdeflate-gzip` | 1.27 | libdeflate 1.27 | libdeflate 1.27 |
| `pigz` | 2.8 | zlib 1.4 | zlib 1.4 |
| `tigz` | 0.5.1 | libdeflate 1.27 | rapidgzip 0.10.1 + zlib-ng 2.3.3 |
| `pbgz` | 0.3.1 | libdeflate 1.27 | rapidgzip 0.16.2 + zlib-ng 2.3.3 |
| `bgzip` | htslib 1.22 | libdeflate 1.27 | libdeflate 1.27 (BGZF), zlib 1.4 (gzip) |

`pbgz` was built in Release mode with ISA-L, mimalloc, LTO, and native tuning
disabled. `tigz` was built in Release mode without native tuning or LTO. The
`bgzip` build statically links the same libdeflate 1.27 used by the other
libdeflate tools.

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
and then pbgz. pbgz's default 4 MiB decompression chunk is conservative for
this file; with `-b 128` it reaches 3594 MB/s at 12 threads, close to tigz's
3771 MB/s. On plain gzip, pbgz's newer rapidgzip is substantially faster than
tigz's pinned 0.10.1 (1777 vs 860 MB/s at 12 threads), while the smaller chunk
is a disadvantage (1136 MB/s). tigz does not benefit from more threads on plain
gzip; its 6-thread result was slower than one thread. bgzip does not parallelize
plain gzip and stays near 445 MB/s.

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

| Threads | pbgz | bgzip |
| ---: | ---: | ---: |
| 1 | 771.2 | 992.0 |
| 6 | 2489.9 | 4957.8 |
| 12 | 3009.8 | 5981.1 |

bgzip's decompressor is about 1.3× faster at one thread and about 2× faster at
6 and 12 threads. pbgz is the faster compressor, bgzip the faster BGZF
decompressor.

## Summary

- libdeflate compresses the same data to a better ratio as a single stream than
  as independent BGZF/chunked blocks; the cost at level 12 is about 2–4%.
- pbgz is the fastest parallel compressor in this set at every tested level,
  and is at least as fast as `libdeflate-gzip` at one thread (with a lower
  ratio because of its BGZF blocks).
- bgzip is the fastest BGZF decompressor. pbgz's smaller decompression chunk
  closes most of the gap to tigz, and its newer rapidgzip is clearly faster on
  plain gzip.
- Stock-zlib pigz is the slowest option in both directions and is included only
  as a familiar reference.
