#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if ! command -v blood >/dev/null 2>&1 && [ -d "$HOME/.blood/bin" ]; then
  export PATH="$HOME/.blood/bin:$PATH"
fi

echo "[1/6] blood pkg fetch && blood check"
blood pkg fetch
blood check

echo "[2/6] blood lint (all 13 packages — strict 0 findings)"
LINT_OUT="$(blood lint core grids spatial spatial_par search graph geo bench_rtree bench_rtree_par bench_algos bench_wave4 verify_suite ffi_spike 2>&1)"
echo "$LINT_OUT"
if ! printf '%s\n' "$LINT_OUT" | grep -q 'ok: 0 lint findings'; then
  echo "FAIL: blood lint reported findings!" >&2
  exit 1
fi

echo "[3/6] Safe-tier & capability-boundary invariant check (0 std.Unsafe; caps: [] on pure packages)"
if grep -rnE --include='*.blood' 'std\.Unsafe|\bUnsafe\b' core grids spatial spatial_par search graph geo ffi_spike verify_suite bench_rtree bench_rtree_par bench_algos bench_wave4; then
  echo "FAIL: std.Unsafe reference found!" >&2
  exit 1
fi
for pkg in core grids spatial search graph geo verify_suite ffi_spike; do
  if ! grep -Eq '^[[:space:]]*caps:[[:space:]]*\[\][[:space:]]*$' "${pkg}/package.blood"; then
    echo "FAIL: ${pkg}/package.blood does not declare caps: []" >&2
    exit 1
  fi
done
if ! grep -Eq '^[[:space:]]*caps:[[:space:]]*\[\.Scheduler\][[:space:]]*$' spatial_par/package.blood; then
  echo "FAIL: spatial_par/package.blood must declare caps: [.Scheduler]" >&2
  exit 1
fi

echo "[4/6] blood test --release (BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1)"
BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1 blood test --release

echo "[5/6] blood test --release (--guard, --asan, --ubsan, --tsan spatial_par)"
blood test --release --guard
if [ "$(uname -s)" = "Linux" ] && [ -z "${LSAN_OPTIONS:-}" ] && blood --version 2>&1 | grep -qE '(^|[[:space:]]|v)0\.0\.20([^0-9]|$)'; then
  # Blood 0.0.20's process-lifetime std.rt scheduler worker-slot ring buffers
  # (pool_start_init_body / pool_init_slot_with) are retained until exit and
  # flagged by Linux LSan under --asan; fixed upstream in Blood 0.0.24 (which
  # runs full unsuppressed LSan). All repository allocations remain checked.
  LSAN_SUPP="${TMP_DIR}/blood-0.0.20-lsan.supp"
  printf 'leak:std.rt.pool_start_init_body\nleak:std.rt.pool_init_slot_with\n' > "$LSAN_SUPP"
  LSAN_OPTIONS="suppressions=${LSAN_SUPP}" blood test --release --asan
else
  blood test --release --asan
fi
blood test --release --ubsan
blood test --release --tsan spatial_par

if command -v bun >/dev/null 2>&1; then
  echo "[6/6] bun:ffi cdylib parity, C header drift, & trap isolation check"
  case "$(uname -s)" in
    Darwin) LIB_EXT="dylib" ;;
    Linux)  LIB_EXT="so" ;;
    *)      LIB_EXT="dll" ;;
  esac
  TMP_HDR="${TMP_DIR}/blood_algos_ffi.h"
  blood build ffi_spike --release --lto thin --emit cdylib \
    --emit-header="$TMP_HDR" \
    -o "ffi_spike/libblood_algos_ffi.${LIB_EXT}" >/dev/null
  if ! cmp -s "$TMP_HDR" ffi_spike/blood_algos_ffi.h; then
    echo "FAIL: generated C header differs from tracked ffi_spike/blood_algos_ffi.h!" >&2
    diff -u ffi_spike/blood_algos_ffi.h "$TMP_HDR" || true
    exit 1
  fi
  bun ffi_spike/bun_ffi_test.ts --verify-only
elif [ "${REQUIRE_BUN:-0}" = "1" ]; then
  echo "FAIL: bun is required (REQUIRE_BUN=1) but was not found on PATH" >&2
  exit 1
else
  echo "[6/6] Skipping bun:ffi check (bun not found; set REQUIRE_BUN=1 to fail closed)"
fi

echo "ALL CHECKS PASSED."
