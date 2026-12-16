# pbgz

Parallel BGZF compression and decompression.

- **Compression:** [BGZF](https://en.wikipedia.org/wiki/BGZF) blocks (64 KiB uncompressed payload) compressed with
  [libdeflate](https://github.com/ebiggers/libdeflate). Levels `-0` … `-12` map directly to libdeflate levels.
- **Decompression:** BGZF blocks are independent, so they are decoded one
  libdeflate call per block across all threads. Independent-block gzip written
  by `pigz -i` is decoded with the vendored pidb library using the same
  libdeflate backend. Generic gzip uses [rapidgzip](https://github.com/mxmlnkn/rapidgzip);
  single-threaded gzip uses [ISA-L](https://github.com/intel/isa-l) streaming when available, else libdeflate or
  [zlib-ng](https://github.com/zlib-ng/zlib-ng).
- **Output:** standard BGZF/gzip, readable by `bgzip`, `rapidgzip`, `gzip`,
  samtools, etc.

## Quick start

Requirements: GNU make, CMake ≥ 3.17, a C++17 compiler, pthreads, and git.
`nasm` is needed only for fetched ISA-L on x86-64.

```bash
git clone <repo>
cd pbgz
make
```

The binary is `build/pbgz`. Install it with:

```bash
make install PREFIX=$HOME/.local
```

Cross-compilation, PGO, sanitizer, allocator, and dependency details are in
the [build guide](docs/build.md).

## Usage

```text
pbgz [options] [files]

-0 … -12        Compression level, directly libdeflate's level (default -6)
-d, --decompress
-z, --compress  Compress (default)
-c, --stdout    Write to stdout, keep input
-k, --keep      Keep input files
-f, --force     Overwrite output files
-T, --threads N Worker threads, 0..64, 0 = all cores (default)
-b, --block-size N
                Generic gzip chunk size in KiB (default auto, max 16384)
-M, --max-output-size N
                Maximum decompressed bytes (0 = unlimited)
    --no-sync   Skip fsync of the output and its directory (faster, less durable)
-h, --help
-V, --version
```

Examples:

```bash
pbgz -9 -k input.tar                # -> input.tar.gz (BGZF), all cores
pbgz -d -c input.tar.gz > out.tar   # decompress, all cores
pbgz -T 1 -12 -c input.tar > in.gz  # force one thread, level 12
```

With no file arguments pbgz reads stdin and writes stdout. Parallel
decompression needs a seekable file, so stdin decompression uses one thread.

## Layout

```text
pbgz/
├── cmake/
├── config/
├── docs/
├── include/
├── src/
├── tests/
├── .gitignore
├── Makefile
├── CMakeLists.txt
├── LICENSE
└── README.md
```

The source tree is intentionally small. CMake fetches pinned dependency
sources into its build directory at configure time; they are not committed.

## Documentation

- [Build guide](docs/build.md): requirements, CMake options, Windows and musl
  cross-builds, PGO, mimalloc, Termux.
- [Technical notes](docs/technical.md): format details, decompression
  behavior, musl allocator, I/O and safety guarantees.
- [Benchmarks](docs/benchmarks.md): compression ratio and speed against
  libdeflate-gzip, pigz, tigz, and bgzip.
- [pidb integration](docs/pidb-integration.md): how the vendored `pidb.h`
  decodes `pigz -i` independent-block gzip, its fallback rules and benchmarks.

## License

MIT; see `LICENSE`.
