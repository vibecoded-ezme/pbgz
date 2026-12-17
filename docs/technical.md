# Technical notes

## Compression

- Worker threads default to all available cores; `-T 1` forces single-threaded
  operation, and `-T 0` is the explicit form of the default.
- BGZF payload is 65280 bytes, leaving room for the 18-byte header, 8-byte
  footer, and the worst-case stored-block expansion inside the 64 KiB BGZF
  limit.
- libdeflate levels `-0` … `-12` are passed directly. `pbgz -12` is really
  libdeflate level 12, unlike `bgzip -l 9`, which htslib maps to libdeflate
  level 12.
- ISA-L is a compile-time option and is only enabled on x86-64. On other
  architectures, rapidgzip falls back to zlib-ng.
- The libraries select AVX2/AVX-512/PCLMUL/ISA-L paths at runtime.
  `PBGZ_NATIVE` and `PBGZ_LTO` are therefore opt-in.

## Decompression

- BGZF blocks are independent deflate streams (each restarts the window), so
  parallel BGZF decompression is a plain block pipeline: the caller thread
  reads and validates blocks, a pool of workers decodes them with libdeflate
  (one decompressor per worker), and the worker that completes the next block
  in file order writes it. That keeps output ordered for files and pipes
  without a dedicated writer thread, and avoids rapidgzip's marker/window
  reconstruction, which only exists to handle back-references that cross
  chunk boundaries in generic gzip.
- The BGZF pipeline is bounded: a small pool of 64 KiB block buffers and a ring
  of 64 KiB output slots (about 2 x workers x 64 KiB each), so memory does not
  grow with the input.
- With `-T N`, the caller thread reads and N workers decode (N - 1 workers when
  N already covers every logical CPU, so the reader is not oversubscribed).
- Parallel BGZF starts at 1 MiB; smaller BGZF files use the single-thread path
  even when `-T` is greater than 1.
- Generic (non-BGZF) gzip still uses rapidgzip, because arbitrary chunks can
  contain back-references into earlier data. Its chunk size is scaled with the
  input unless `-b` is given:
  `clamp(compressed size / 64, 1 MiB, 16 MiB)`. Large files amortize
  rapidgzip's per-chunk window work this way, while small files keep enough
  chunks to fill the pool. `-b` is capped at 16 MiB so rapidgzip's 20x chunk
  buffer stays bounded.
- Parallel generic gzip is only used with at least 3 threads (`-T 3`); with one
  or two threads the single-thread path is faster because rapidgzip re-decodes
  the start of every chunk to reconstruct its window. It also starts only for
  files of at least `max(4 MiB, 4 x chunk)`.
- Single-threaded generic gzip uses ISA-L streaming when ISA-L is compiled in.
  It has constant memory and no size limit, which removes the old cliff where
  files above 256 MiB fell back to zlib-ng's `gzread`. Without ISA-L, files up
  to 256 MiB use libdeflate on the whole file and larger ones use zlib-ng.
- rapidgzip creates its worker pool per file: the pool is owned by the
  file-bound `GzipChunkFetcher` and there is no public rebind API, even
  upstream. pbgz does not patch the pinned dependency to reuse it.
- With no file arguments pbgz reads stdin and writes stdout. Parallel
  decompression needs a seekable file, so stdin decompression uses one thread.

### pidb (`pigz -i` gzip)

- `include/pidb.h` is the vendored single-header pidb 1.0.0 library (MIT) and
  `src/pidb_impl.cpp` is its single `PIDB_IMPLEMENTATION` translation unit,
  compiled into the `pbgz` target. There is no fetch step, CMake option or
  extra dependency for it.
- pidb is tried for regular, non-BGZF files up to 512 MiB compressed. pbgz
  probes only the first 1 MiB for the nine-byte `pigz -i` sync-flush marker
  (`00 00 ff ff 00 00 00 ff ff`) as a format hint. pigz's default block is
  128 KiB, so the first marker appears within the first ~132 KiB even for
  incompressible data. If the marker is found, the rest of the input is read
  into memory and `pidb_gzip_decompress_stream()` is called with
  `min(threads, 64)` workers. Otherwise the probe buffer is freed and the
  input goes straight to the general gzip path without a full extra read;
  independent-block files with much larger `-b` blocks also take that path.
- pidb runs even at `-T 1` and `-T 2` (with one or two workers); the
  single-thread fallback for other generic gzip does not apply to it.
  Concatenated independent gzip members are accepted and streamed in order.
- The backend is libdeflate: each pidb worker owns one libdeflate decompressor
  (`pidb_worker_init`/`pidb_worker_free`), pidb's `inflate_ex` callback
  decodes raw deflate blocks with `libdeflate_deflate_decompress_ex`
  (`LIBDEFLATE_INSUFFICIENT_SPACE` is reported back as
  `PIDB_BACKEND_INSUFFICIENT_OUTPUT`), and CRC32 uses `libdeflate_crc32`.
  pidb itself parses the gzip headers and trailers and verifies CRC32 and
  ISIZE.
- Decoded blocks are streamed: pidb invokes the callback with each block in
  file order and pbgz writes it straight to the output descriptor (the secure
  temporary file or stdout) without allocating a full output buffer.
  `-M`/`--max-output-size` is checked per chunk before writing.
- Fallback: if pidb reports `PIDB_ERR_GZIP_NOT_INDEPENDENT`,
  `PIDB_ERR_GZIP_TRIAL_BUDGET` or `PIDB_ERR_UNSUPPORTED`, the temporary output
  is discarded and the general gzip path runs (rapidgzip for parallel
  decompression, otherwise the single-thread path). If the output is stdout
  and bytes have already been written, pbgz aborts instead of duplicating
  output. Header, CRC32, ISIZE and backend errors are reported, not retried;
  exceeding `-M` aborts with the limit error.
- Memory: the compressed input copy plus pidb's reusable ordered slot buffers
  (about 72-76 MiB RSS on the 69.6 MB Silesia `pigz -i` file). Ordinary gzip
  only holds the 1 MiB probe buffer before falling back. Inputs over 512 MiB
  compressed and stdin skip pidb and stay on the existing paths with bounded
  memory.

## musl allocator

musl's default allocator limits rapidgzip's parallel decompression. Build musl
targets with `-DPBGZ_MIMALLOC=ON` to link the pinned mimalloc. mimalloc is
fetched only when enabled and is off by default. No other allocator is part of
the build.

pbgz raises the default pthread stack to 8 MiB when the platform exposes
`pthread_setattr_default_np`. musl defaults to 128 KiB, which is too small for
rapidgzip's decoder workers.

## I/O and safety

- Inputs are opened without following symlinks (`O_NOFOLLOW` on POSIX,
  `FILE_FLAG_OPEN_REPARSE_POINT` on Windows), bound to the descriptor, and
  verified as a regular file by the platform (`fstat` on POSIX,
  `GetFileInformationByHandle` on Windows); symlinks, directories, and other
  non-regular files are rejected. The path is never reopened, so the check
  cannot be raced.
- Output files are written to a securely created temporary file in the same
  directory and atomically committed on success (`link` for no-replace,
  `rename` for `-f`; `MoveFileEx` on Windows). The file and its parent
  directory are synced, and the temporary file is removed on errors and, on
  POSIX, on `SIGINT`, `SIGTERM`, and `SIGHUP`. On filesystems without hardlink
  support, use `-f` so the commit can use `rename` instead of `link`.
- `--no-sync` skips the file and parent-directory fsyncs. It is faster for bulk
  jobs, at the cost of losing the last write on a power failure.
- If an input changes size, inode, or timestamps while it is being read, pbgz
  fails and leaves the input in place instead of committing a truncated
  result. The input is only deleted if it is unchanged; on POSIX the path is
  also re-checked against the recorded inode.
- Decompression inputs must actually be gzip/BGZF data; transparent copying
  of arbitrary non-gzip files is rejected.
- Decompressed output can be strictly bounded with `-M/--max-output-size`
  (bytes, `0` = unlimited) to avoid filling a filesystem with a gzip bomb.
- Compression thread counts are reduced automatically if the requested workers
  would exceed the currently available memory (relevant for `-T 64 -12`).
