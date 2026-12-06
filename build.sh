#!/usr/bin/env bash
# Build pbgz, fetching the pinned dependencies into the build directory.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$ROOT"

JOBS="${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}"
NATIVE="${PBGZ_NATIVE:-OFF}"
LTO="${PBGZ_LTO:-OFF}"
PGO="${PBGZ_PGO:-OFF}"
BUILD_DIR="${PBGZ_BUILD_DIR:-build}"

configure() {
  cmake -S . -B "$BUILD_DIR" \
    -DCMAKE_BUILD_TYPE=Release \
    -DPBGZ_NATIVE="$NATIVE" \
    -DPBGZ_LTO="$LTO" \
    "$@"
}

case "$PGO" in
  OFF|off|0)
    configure
    ;;
  ON|on|1)
    PGO_DIR="$ROOT/$BUILD_DIR/pgo"
    configure -DPBGZ_PGO=generate -DPBGZ_PGO_DIR="$PGO_DIR"
    cmake --build "$BUILD_DIR" -j "$JOBS"

    CORPUS="${PBGZ_PGO_CORPUS:-}"
    if [ -z "$CORPUS" ]; then
      CORPUS="$ROOT/$BUILD_DIR/pgo-corpus.bin"
      echo "pbgz: generating PGO corpus: $CORPUS"
      {
        yes 'The quick brown fox jumps over the lazy dog. 0123456789' \
          | head -c 33554432 || true
        head -c 33554432 /dev/urandom
      } > "$CORPUS"
    fi

    echo "pbgz: training PGO profile on $CORPUS"
    TRAIN="$ROOT/$BUILD_DIR/pgo-train.gz"
    # Only zlib-ng is instrumented, so training needs one compressed input and
    # a few decompression configurations (thread count and chunk size).
    "$ROOT/$BUILD_DIR/pbgz" -T "$JOBS" -6 -c "$CORPUS" > "$TRAIN"
    for chunk in 1024 4096 16384; do
      "$ROOT/$BUILD_DIR/pbgz" -d -c -T "$JOBS" -b "$chunk" "$TRAIN" > /dev/null
    done
    "$ROOT/$BUILD_DIR/pbgz" -d -c -T 1 "$TRAIN" > /dev/null
    rm -f "$TRAIN"

    configure -DPBGZ_PGO=use -DPBGZ_PGO_DIR="$PGO_DIR"
    ;;
  *)
    echo "pbgz: PBGZ_PGO must be OFF or ON" >&2
    exit 1
    ;;
esac

cmake --build "$BUILD_DIR" -j "$JOBS"

if [ "${PBGZ_INSTALL:-OFF}" = "ON" ]; then
  if [ -n "${PREFIX:-}" ]; then
    cmake --install "$BUILD_DIR" --prefix "$PREFIX" --component pbgz
  else
    cmake --install "$BUILD_DIR" --component pbgz
  fi
fi

echo
echo "Built: $ROOT/$BUILD_DIR/pbgz"
"$ROOT/$BUILD_DIR/pbgz" --version
