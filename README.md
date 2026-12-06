# pbgz

Parallel BGZF compression and decompression.

- **Compression:** BGZF blocks (64 KiB uncompressed payload) compressed with
  libdeflate. Levels `-0` … `-12` map directly to libdeflate levels.
- **Decompression:** rapidgzip with zlib-ng. On x86/x86-64, ISA-L is used when
  a system copy is available or when CMake can fetch it. Other architectures,
  including ARM, use zlib-ng only.
- **Output:** standard BGZF/gzip, readable by `bgzip`, `rapidgzip`, `gzip`,
  samtools, etc.

The name is a working name in the style of `pigz`/`pugz`: parallel block gzip.

## Layout

```text
pbgz/
├── cmake/
├── config/
├── include/
├── src/
├── tests/
├── .gitignore
├── build.sh
├── CMakeLists.txt
├── LICENSE
└── README.md
```

The source tree is intentionally small. CMake fetches pinned dependency
sources into its build directory at configure time; they are not committed.

## Build

Requirements: CMake ≥ 3.17, a C++17 compiler, pthreads, git, and `nasm` if you
want fetched ISA-L on x86.

```bash
git clone <repo>
cd pbgz
./build.sh
```

The binary is `build/pbgz`.

Or with CMake directly:

```bash
cmake -S . -B build
cmake --build build -j
```

An in-source build also works:

```bash
cmake .
cmake --build . -j
```

Windows cross-build with MinGW-w64:

```bash
cmake -S . -B build-win \
  -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF
cmake --build build-win -j
```

The result is `build-win/pbgz.exe` with a statically linked runtime, so it
needs no MinGW DLLs. ISA-L is disabled for this target. Override
`-DMINGW_PREFIX=...` if the MinGW sysroot is not `/usr/x86_64-w64-mingw32`.
The binary has been tested under Wine for file and stdin/stdout round-trips,
parallel decompression, `-M`, and `--no-sync`.

Clang uses llvm-mingw via `cmake/mingw-clang.cmake`:

```bash
cmake -S . -B build-win-clang \
  -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-clang.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF
cmake --build build-win-clang -j
```

llvm-mingw bundles Clang, libc++, libunwind, and the UCRT MinGW-w64 sysroot,
so no extra runtime flags are needed. Override `-DLLVM_MINGW_ROOT=...` if it is
not installed at `/opt/llvm-mingw`. The Clang-built binary was also tested
under Wine. Using Clang against the GCC libstdc++ sysroot instead additionally
needs `-pthread` and `-Wl,--allow-multiple-definition`; llvm-mingw is the
supported Clang path.

Musl build with a musl-targeted C++ toolchain (for example musl-cross-make):

```bash
CC=x86_64-linux-musl-gcc CXX=x86_64-linux-musl-g++ \
  cmake -S . -B build-musl \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF \
  -DCMAKE_EXE_LINKER_FLAGS=-static
cmake --build build-musl -j
```

`musl-gcc` alone is not sufficient because it only provides a C compiler and
links the host libstdc++, which is built against glibc. The musl builds have
been tested with musl-cross GCC 11 as static PIE (file/stdin round-trips,
parallel decompression, `-M`, symlink rejection). ISA-L was disabled for that
test; parallel decompression reached about 1.1 GB/s vs 2.5 GB/s for the glibc
build without ISA-L, likely due to musl's allocator and the older compiler.
Single-thread throughput was identical (~610 MB/s).

pbgz raises the default pthread stack to 8 MiB when the platform exposes
`pthread_setattr_default_np`. musl defaults to 128 KiB, which is too small for
rapidgzip's decoder workers and made `-T 2` and above segfault.

Pinned dependencies:

- libdeflate `v1.27`
- zlib-ng `2.3.3` (zlib-compatible mode)
- rapidgzip `rapidgzip-v0.16.2` (headers only)

ISA-L is optional. CMake first looks for a system ISA-L; if none is found and
`PBGZ_FETCH_ISAL=ON` (default), it fetches rapidgzip's ISA-L fork. Disable it
entirely with `-DPBGZ_WITH_ISAL=OFF` or prevent fetching with
`-DPBGZ_FETCH_ISAL=OFF`.

Set `PBGZ_NATIVE=ON ./build.sh` for native tuning, or `PBGZ_LTO=ON` for LTO.
Both are off by default: on this machine LTO was neutral (the hot code is in
libdeflate/zlib-ng/ISA-L, outside the LTO unit) and `-march=native` was mixed
(about −5% to +1%) and would make the binary non-portable. The libraries
already select AVX2/AVX-512/PCLMUL/ISA-L paths at runtime, so pbgz itself has
no SIMD kernels to add. Sanitizer builds are available with
`-DPBGZ_SANITIZE=ON` (AddressSanitizer + UndefinedBehaviorSanitizer) or
`-DPBGZ_TSAN=ON` (ThreadSanitizer).

Profile-guided optimization is available with `PBGZ_PGO=ON ./build.sh`
(GCC only). It builds an instrumented binary, trains zlib-ng on a generated
text+random corpus (or a file given by `PBGZ_PGO_CORPUS=/path`), then rebuilds
with `-fprofile-use`. Profiling libdeflate or pbgz itself regressed compression
here, so only zlib-ng is instrumented. The result is roughly +4% single-thread
decompression and neutral parallel decompression; compression is unchanged.
PGO is off by default because it needs two builds and the gain is modest.
`PBGZ_BUILD_DIR` selects the build directory (default `build`).

## Usage

```text
pbgz [options] [files]

-0 … -12        Compression level, directly libdeflate's level (default -6)
-d, --decompress
-c, --stdout    Write to stdout, keep input
-k, --keep      Keep input files
-f, --force     Overwrite output files
-T, --threads N Worker threads, 0 = all cores (default 1)
-b, --block-size N
                Decompression chunk size in KiB (default 4096, max 16384)
-M, --max-output-size N
                Maximum decompressed bytes (0 = unlimited)
    --no-sync   Skip fsync of the output and its directory (faster, less durable)
-h, --help
-V, --version
```

Examples:

```bash
pbgz -T 12 -9 -k input.tar          # -> input.tar.gz (BGZF)
pbgz -d -T 12 -c input.tar.gz > out.tar
pbgz -T 0 -12 -c input.tar > input.tar.gz
```

With no file arguments pbgz reads stdin and writes stdout. Parallel
decompression needs a seekable file, so stdin decompression uses one thread.

## Termux / Android

The build works on Termux; ISA-L is skipped on AArch64 and zlib-ng is used.

```bash
pkg install cmake clang git
./build.sh
```

Clang is handled explicitly: pbgz uses `-fconstexpr-steps` instead of GCC's
`-fconstexpr-ops-limit`, and only enables `-march=native` when supported.

## Notes

- The BGZF payload is 65280 bytes, leaving room for the 18-byte header,
  8-byte footer, and the worst-case stored-block expansion inside the 64 KiB
  BGZF limit.
- `pbgz -12` really is libdeflate level 12, unlike `bgzip -l 9`, which htslib
  maps to libdeflate level 12.
- ISA-L is a compile-time option and is only enabled on x86-64. On ARM,
  rapidgzip falls back to zlib-ng.
- The parallel decompressor uses rapidgzip's C++ API. BGZF's block markers let
  it parallelize much better than generic concatenated gzip members.
- The default decompression chunk is 4 MiB: on a 12-core machine it measured
  about 3% faster than 1 MiB on a 2.5 GB file and remained best at 4 threads.
  `-b` is capped at 16 MiB so rapidgzip's 20x chunk buffer stays bounded.
- Parallel decompression is only used for files larger than
  `max(4 MiB, 4 x -b)`; smaller files use the single-thread path even when
  `-T` is greater than 1.
- rapidgzip creates its worker pool per file: the pool is owned by the
  file-bound `GzipChunkFetcher` and there is no public rebind API, even
  upstream. The measured pool start-up is under 1 ms per file; most of the
  per-file parallel cost is chunk scheduling, not thread creation, so pbgz
  does not patch the pinned dependency to reuse the pool.
- `--no-sync` skips the file and parent-directory fsyncs. It is faster for
  bulk jobs, at the cost of losing the last write on a power failure.
- Parallel decompression gets better as inputs grow: on a 12-core machine the
  same build reached about 3.7 GB/s for a 0.2 GB file and 4.5–4.6 GB/s for
  2.5–5 GB files, because thread start-up and block-finder overhead are
  amortized. Compression throughput is essentially flat from 0.2 GB upward.
- Inputs are opened with `O_NOFOLLOW`, bound to the descriptor, and checked
  with `fstat`; symlinks, directories, and other non-regular files are
  rejected. The path is never reopened, so the check cannot be raced.
- Output files are written to a securely created temporary file in the same
  directory and atomically committed on success (`link` for no-replace,
  `rename` for `-f`). The file and its parent directory are synced, and the
  temporary file is removed on errors, `SIGINT`, `SIGTERM`, and `SIGHUP`.
  On filesystems without hardlink support, use `-f` so the commit can use
  `rename` instead of `link`.
- If an input changes size, inode, or timestamps while it is being read, pbgz
  fails and leaves the input in place instead of committing a truncated
  result. The input is only deleted if it is unchanged and the path still
  refers to the same inode.
- Inputs must actually be gzip/BGZF data; transparent copying of arbitrary
  non-gzip files is rejected.
- Decompressed output can be strictly bounded with `-M/--max-output-size`
  (bytes, `0` = unlimited) to avoid filling a filesystem with a gzip bomb.
- Thread counts are reduced automatically if the requested workers would
  exceed the currently available memory (relevant for `-T 64 -12`).

## License

MIT; see `LICENSE`.
