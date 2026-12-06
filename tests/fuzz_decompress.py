#!/usr/bin/env python3
"""Small smoke-fuzzer for pbgz decompression.

Generates random/corrupt gzip-like inputs and verifies that pbgz exits
normally (success or controlled error) instead of crashing or hanging.
Run it against a sanitizer build for useful coverage.
"""

import argparse
import os
import random
import shutil
import subprocess
import tempfile
from pathlib import Path

MAGIC = b"\x1f\x8b\x08\x04\x00\x00\x00\x00\x00\xff"


def make_input(rng: random.Random) -> bytes:
    kind = rng.randrange(4)
    if kind == 0:
        return os.urandom(rng.randrange(0, 4096))
    if kind == 1:
        return MAGIC + os.urandom(rng.randrange(0, 4096))
    if kind == 2:
        return MAGIC + b"\x06\x00BC\x02\x00" + os.urandom(rng.randrange(0, 4096))
    data = bytearray(MAGIC)
    data.extend(os.urandom(rng.randrange(0, 2048)))
    for _ in range(rng.randrange(0, 16)):
        pos = rng.randrange(len(data))
        data[pos] ^= 1 << rng.randrange(8)
    return bytes(data)


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--exe", default="build-asan/pbgz")
    parser.add_argument("--iterations", type=int, default=1000)
    parser.add_argument("--seed", type=int, default=1)
    args = parser.parse_args()

    exe = str(Path(args.exe).resolve())
    if not Path(exe).exists():
        raise SystemExit(f"missing executable: {exe}")

    rng = random.Random(args.seed)
    base = Path(os.environ.get("TMPDIR", "/tmp"))
    work = Path(tempfile.mkdtemp(prefix="pbgz-fuzz-", dir=base))
    image = work / "input.gz"
    env = dict(os.environ)
    env.setdefault("ASAN_OPTIONS", "detect_leaks=0:abort_on_error=1")
    env.setdefault("UBSAN_OPTIONS", "halt_on_error=1")

    failures = 0
    try:
        for index in range(args.iterations):
            image.write_bytes(make_input(rng))
            try:
                proc = subprocess.run(
                    [exe, "-d", "-c", "-k", str(image)],
                    stdout=subprocess.DEVNULL,
                    stderr=subprocess.DEVNULL,
                    timeout=5,
                    env=env,
                )
            except subprocess.TimeoutExpired:
                print(f"timeout at iteration {index}")
                failures += 1
                continue
            if proc.returncode < 0:
                print(f"signal {proc.returncode} at iteration {index}")
                failures += 1
            elif proc.returncode not in (0, 1):
                print(f"unexpected exit {proc.returncode} at iteration {index}")
                failures += 1
    finally:
        shutil.rmtree(work, ignore_errors=True)

    if failures:
        print(f"{failures} failure(s) in {args.iterations} iterations")
        return 1
    print(f"OK: {args.iterations} iterations")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
