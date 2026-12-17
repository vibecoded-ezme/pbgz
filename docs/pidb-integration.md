# pidb integration

pbgz keeps its existing BGZF decoder and rapidgzip generic-GZIP path and adds
a pidb path for `pigz -i` independent-mode GZIP files.

## Changes

- `include/pidb.h` is the vendored single-header pidb library (copied from
  `pidb/pidb.h`).
- `src/pidb_impl.cpp` provides the single `PIDB_IMPLEMENTATION` translation
  unit.
- `CMakeLists.txt` adds `src/pidb_impl.cpp` to the `pbgz` executable.
- `include/pbgz_decompressor.hpp`:
  - Adds a libdeflate backend adapter for pidb with per-worker decoder state,
    capacity-aware `inflate_ex` (reporting actual input/output and mapping
    `LIBDEFLATE_INSUFFICIENT_SPACE` to the pidb contract), and optional
    `libdeflate_crc32`.
  - For non-BGZF files up to 512 MiB compressed, probes the first 1 MiB for
    the nine-byte pigz marker as a format hint. If the marker is found, the
    rest of the input is read into memory and `pidb_gzip_decompress_stream()`
    is invoked with the configured worker count. Ordinary GZIP without a
    marker in the probe window skips pidb without a full read or scan
    (independent files with much larger `-b` blocks also fall back to the
    general decoder). The streaming callback writes ordered decoded blocks
    directly to the output descriptor, so no full decompressed buffer is
    allocated. Concatenated independent members stream in order;
    unsupported/ordinary GZIP falls back to the general decoder, discarding
    partial temporary output before fallback.
  - If pidb reports `PIDB_ERR_GZIP_NOT_INDEPENDENT`,
    `PIDB_ERR_GZIP_TRIAL_BUDGET`, or `PIDB_ERR_UNSUPPORTED` and output has not
    irreversibly reached stdout (non-stdout output, or no bytes emitted yet),
    pbgz discards any partial
    output and falls back to the existing rapidgzip / single-threaded gzip
    paths. If partial bytes were already written to stdout, pbgz aborts and
    reports failure rather than duplicating output. CRC32/ISIZE/header
    corruption errors are propagated rather than silently retried.
  - Decoded bytes are written to pbgz's existing secure temporary output
    descriptor with the existing sync/commit/abort handling. BGZF detection
    and decoding, ordinary GZIP fallback, stdin handling, compression, and
    path/security logic are unchanged.
  - Input files larger than 512 MiB skip the in-memory pidb input path and
    remain on the existing rapidgzip streaming path, keeping memory bounded.
    Output exceeding `--max-output-size`/`-M` aborts with the configured limit
    error rather than falling back.
## Selection behavior

| Input | Path |
| --- | --- |
| BGZF | existing native BGZF decoder (unchanged) |
| GZIP with pigz `-i` markers and within pidb memory limits | pidb GZIP adapter |
| ordinary GZIP / pidb-rejected GZIP | rapidgzip parallel path or existing sequential path |
| oversized GZIP | existing rapidgzip/streaming path |

## Verification

- Decoding the 212 MB `silesia.tar` from a `pigz -i -6 -b128` file produces
  byte-identical output to the original file.
- Ordinary multi-block `gzip` input decodes correctly and still matches the
  original after falling back past pidb.
- `tests/fuzz_decompress.py --iterations 100` passes against the pbgz binary.

## Benchmark

Input: `silesia-i6-b128.gz` (69.6 MB compressed, 211.9 MB uncompressed),
output to `/dev/null`, median of 5 runs over threads 1, 2, 3, 4, 6, 8, 10, 12,
Linux x86-64 12 logical CPUs, GCC 16.2.1, both binaries built with the same
local zlib-ng/libdeflate/rapidgzip sources and ISA-L disabled.

| Threads | baseline ms | pbgz ms | Change | baseline MB/s | pbgz MB/s | baseline RSS | pbgz RSS |
| ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 1 | 276.6 | 300.6 | +8.7% | 766.3 | 705.2 | 273.0 MiB | 71.8 MiB |
| 2 | 275.3 | 186.1 | -32.4% | 770.0 | 1138.7 | 273.0 MiB | 71.8 MiB |
| 3 | 276.5 | 148.5 | -46.3% | 766.4 | 1427.2 | 41.6 MiB | 72.2 MiB |
| 4 | 210.5 | 127.8 | -39.3% | 1006.9 | 1658.9 | 45.3 MiB | 72.9 MiB |
| 6 | 155.0 | 109.4 | -29.4% | 1367.8 | 1937.4 | 52.6 MiB | 73.5 MiB |
| 8 | 136.2 | 103.6 | -23.9% | 1556.6 | 2045.8 | 63.0 MiB | 74.3 MiB |
| 10 | 120.4 | 99.4 | -17.4% | 1760.9 | 2132.1 | 69.6 MiB | 74.9 MiB |
| 12 | 116.2 | 100.9 | -13.1% | 1824.7 | 2099.6 | 81.3 MiB | 75.6 MiB |

At 2-12 threads the pidb-backed path is faster than the previous rapidgzip
path; single-thread is slower due to pidb's discovery/copy overhead. Peak RSS
is 72-75 MiB because pbgz holds the compressed input plus pidb's reusable
ordered slot buffers, but streams decoded output directly instead of keeping a
212 MB output vector (previously ~274 MiB). The previous streaming path remains
the fallback for oversized or concatenated files.
