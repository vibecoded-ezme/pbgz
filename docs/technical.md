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

- The parallel decompressor uses rapidgzip's C++ API. BGZF's block markers let
  it parallelize much better than generic concatenated gzip members.
- The default chunk is 1 MiB (auto-selected to 256 KiB for BGZF inputs unless
  `-b` is given). `-b` is capped at 16 MiB so rapidgzip's 20x chunk buffer
  stays bounded. A 1 MiB chunk balances BGZF and generic gzip: BGZF decompresses
  better with smaller chunks, while generic gzip prefers somewhat larger ones.
- Parallel decompression is only used for files larger than
  `max(4 MiB, 4 x -b)`; smaller files use the single-thread path even when
  `-T` is greater than 1.
- rapidgzip creates its worker pool per file: the pool is owned by the
  file-bound `GzipChunkFetcher` and there is no public rebind API, even
  upstream. pbgz does not patch the pinned dependency to reuse it.
- With no file arguments pbgz reads stdin and writes stdout. Parallel
  decompression needs a seekable file, so stdin decompression uses one thread.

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
