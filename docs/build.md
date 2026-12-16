# Building pbgz

## Requirements

- GNU make
- CMake ≥ 3.17
- A C++17 compiler (GCC, Clang, or MinGW-w64)
- pthreads (provided by the platform)
- git, for fetching pinned dependencies
- `nasm` if you want fetched ISA-L on x86-64

## Quick build

```bash
git clone <repo>
cd pbgz
make
```

The binary is `build/pbgz`. `make V=1` shows the full commands and `make help`
lists the targets and variables. `make clean` removes the build directory and
`make distclean` also removes `compile_commands.json`.

Or use CMake directly:

```bash
cmake -S . -B build
cmake --build build -j
```

An in-source build also works:

```bash
cmake .
cmake --build . -j
```

`BUILD_DIR` selects the build directory (default `build`), e.g.
`make BUILD_DIR=out`; the kernel-style `make O=out` is accepted too. `JOBS`
sets the build parallelism (default: the CPU count).

## Install

```bash
make install PREFIX=$HOME/.local
# staging directory for packaging:
make install DESTDIR=/tmp/stage
# or, after a build, through CMake directly:
cmake --install build --prefix /usr/local --component pbgz
```

This installs the `pbgz` binary, README/LICENSE, and these docs under
`share/doc/pbgz`. The `pbgz` component excludes the fetched dependency
libraries. `PREFIX` defaults to `/usr/local`; `DESTDIR` is prepended by CMake
for staging.

## Build options

Set the options as make variables; the matching CMake `-D` option has the same
name when invoking CMake directly. `CMAKE_ARGS="..."` is passed through to
CMake unchanged.

- `PBGZ_WITH_ISAL=ON|OFF` (default ON): use ISA-L on x86-64, both for pbgz's
  own streaming single-thread gzip decoder and for rapidgzip's chunk decoding.
  A system copy is preferred; otherwise it is fetched.
- `PBGZ_FETCH_ISAL=ON|OFF` (default ON): allow fetching ISA-L when no suitable
  system copy exists.
- `PBGZ_NATIVE=ON` (default OFF): compile with `-march=native -mtune=native`.
  Non-portable; opt-in.
- `PBGZ_LTO=ON` (default OFF): enable interprocedural optimization. The
  dependencies are not LTO'd, so the gain is limited.
- `PBGZ_SANITIZE=ON`: AddressSanitizer + UndefinedBehaviorSanitizer.
- `PBGZ_TSAN=ON`: ThreadSanitizer (mutually exclusive with `PBGZ_SANITIZE`).
- `PBGZ_MIMALLOC=ON` (default OFF): link the pinned mimalloc allocator. Fetched
  only when enabled. Recommended for musl; see
  [musl allocator](technical.md#musl-allocator).
- `PBGZ_PGO=generate|use` and `PBGZ_PGO_DIR`: the underlying two-stage PGO
  options; normally driven by `make pgo`, see below.

On GCC/Clang the build uses `-Wall -Wextra -Wpedantic`, stack protector, and
`_GLIBCXX_ASSERTIONS`. Unix-like targets also use RELRO/NOW and PIE; non-Debug
builds add FORTIFY.

## Pinned dependencies

- libdeflate `v1.27`
- zlib-ng `2.3.3` (zlib-compatible mode)
- rapidgzip `rapidgzip-v0.16.2` (headers only)
- mimalloc (optional, pinned commit, fetched only with `PBGZ_MIMALLOC=ON`)

pidb 1.0.0 is vendored in the source tree: `include/pidb.h` is the single
header and `src/pidb_impl.cpp` is its `PIDB_IMPLEMENTATION` translation unit.
It has no fetch step and no CMake option.

CMake fetches the other dependency sources into the build directory; they are
not committed.

ISA-L is optional. CMake first looks for a system ISA-L; if none is found and
`PBGZ_FETCH_ISAL=ON` (default), it fetches rapidgzip's ISA-L fork. Disable it
with `make PBGZ_WITH_ISAL=OFF` (or `-DPBGZ_WITH_ISAL=OFF` for CMake) or prevent
fetching with `PBGZ_FETCH_ISAL=OFF`.

## Profile-guided optimization

```bash
make pgo
```

This builds an instrumented binary, trains zlib-ng on a generated text+random
corpus (or a file given by `PGO_CORPUS=/path`), then rebuilds with
`-fprofile-use`. Only zlib-ng is instrumented; the compression paths are not.
PGO is off by default because it needs two builds and is GCC-only.

## Windows cross-builds

### MinGW-w64 (GCC)

```bash
cmake -S . -B build-win \
  -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-w64.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF
cmake --build build-win -j
```

The result is `build-win/pbgz.exe` with a statically linked runtime, so it
needs no MinGW DLLs. ISA-L is disabled in this example. Override
`-DMINGW_PREFIX=...` if the MinGW sysroot is not
`/usr/x86_64-w64-mingw32`.

### llvm-mingw (Clang)

```bash
cmake -S . -B build-win-clang \
  -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-clang.cmake \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF
cmake --build build-win-clang -j
```

llvm-mingw bundles Clang, libc++, libunwind, and the UCRT MinGW-w64 sysroot,
so no extra runtime flags are needed. Override `-DLLVM_MINGW_ROOT=...` if it is
not installed at `/opt/llvm-mingw`. llvm-mingw is the supported Clang path.

## musl

```bash
CC=x86_64-linux-musl-gcc CXX=x86_64-linux-musl-g++ \
  cmake -S . -B build-musl \
  -DCMAKE_BUILD_TYPE=Release \
  -DPBGZ_WITH_ISAL=OFF \
  -DCMAKE_EXE_LINKER_FLAGS=-static
cmake --build build-musl -j
```

ISA-L is disabled in this example; it can also be built for x86-64 musl.
`musl-gcc` alone is not sufficient because it only provides a C compiler and
links the host libstdc++, which is built against glibc. A musl-targeted C++
toolchain is required.

On musl, enable `-DPBGZ_MIMALLOC=ON` for parallel decompression; see
[musl allocator](technical.md#musl-allocator).

pbgz raises the default pthread stack to 8 MiB when the platform exposes
`pthread_setattr_default_np`. musl defaults to 128 KiB, which is too small for
rapidgzip's decoder workers.

## Termux / Android

The build works on Termux; ISA-L is skipped on AArch64 and zlib-ng is used.

```bash
pkg install make cmake clang git
make
```

Clang is handled explicitly: pbgz uses `-fconstexpr-steps` instead of GCC's
`-fconstexpr-ops-limit`, and only enables `-march=native` when supported.
