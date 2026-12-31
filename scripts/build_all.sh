#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

if ! command -v blood >/dev/null 2>&1 && [ -d "$HOME/.blood/bin" ]; then
  export PATH="$HOME/.blood/bin:$PATH"
fi
mkdir -p bench/out

case "$(uname -s)" in
  Darwin) LIB_EXT="dylib"; CPU_FLAG="-mcpu=native" ;;
  Linux)
    LIB_EXT="so"
    case "$(uname -m)" in
      aarch64|arm64) CPU_FLAG="-mcpu=native" ;;
      *)             CPU_FLAG="-march=native" ;;
    esac
    ;;
  *)      LIB_EXT="dll";   CPU_FLAG="-march=native" ;;
esac

echo "[1/4] Fetching Blood dependencies..."
blood pkg fetch

echo "[2/4] Building Blood release (--lto thin) binaries & cdylib..."
blood build bench_rtree --release --lto thin -o bench/out/bench_rtree
blood build bench_rtree_par --release --lto thin -o bench/out/bench_rtree_par
blood build bench_algos --release --lto thin -o bench/out/bench_algos
blood build bench_wave4 --release --lto thin -o bench/out/bench_wave4
blood build blood_algos.ffi --release --lto thin --emit cdylib \
  --emit-header=ffi_spike/blood_algos_ffi.h \
  -o "ffi_spike/libblood_algos_ffi.${LIB_EXT}"

if command -v clang >/dev/null 2>&1; then
  echo "[3/4] Building C (-O3 ${CPU_FLAG} -flto=thin) peers..."
  clang -O3 ${CPU_FLAG} -flto=thin bench/c/rtree_bench.c -lm -o bench/c/rtree_bench_soa4
  clang -O3 ${CPU_FLAG} -flto=thin bench/c/algos_bench.c -lm -o bench/c/algos_bench
  clang -O3 ${CPU_FLAG} -flto=thin bench/c/wave4_bench.c -lm -o bench/c/wave4_bench
else
  echo "[3/4] Skipping C peers (clang not found)"
fi

if command -v rustc >/dev/null 2>&1; then
  echo "[4/4] Building Rust (-O -C panic=abort, unchecked & checked) peers..."
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort \
    bench/rust/main.rs -o bench/rust/rtree_rust_soa4
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort -C overflow-checks=yes --cfg 'feature="chk"' \
    bench/rust/main.rs -o bench/rust/rtree_rust_soa4_chk
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort \
    bench/rust/algos_main.rs -o bench/rust/algos_rust
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort -C overflow-checks=yes --cfg 'feature="chk"' \
    bench/rust/algos_main.rs -o bench/rust/algos_rust_chk
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort \
    bench/rust/wave4_main.rs -o bench/rust/wave4_rust
  rustc -O -C opt-level=3 -C target-cpu=native -C lto=thin -C codegen-units=1 -C panic=abort -C overflow-checks=yes --cfg 'feature="chk"' \
    bench/rust/wave4_main.rs -o bench/rust/wave4_rust_chk
else
  echo "[4/4] Skipping Rust peers (rustc not found)"
fi

echo "Done."
