#!/usr/bin/env bash
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"

TMP_DIR="$(mktemp -d)"
trap 'rm -rf "$TMP_DIR"' EXIT

if ! command -v blood >/dev/null 2>&1 && [ -d "$HOME/.blood/bin" ]; then
  export PATH="$HOME/.blood/bin:$PATH"
fi

echo "[1/7] blood pkg fetch && blood check"
blood pkg fetch
blood check

echo "[2/7] blood lint (all 13 packages — strict 0 findings)"
LINT_OUT="$(blood lint blood_algos.core blood_algos.grids blood_algos.spatial blood_algos.spatial_par blood_algos.search blood_algos.graph blood_algos.geo bench_rtree bench_rtree_par bench_algos bench_wave4 verify_suite blood_algos.ffi 2>&1)"
echo "$LINT_OUT"
if ! printf '%s\n' "$LINT_OUT" | grep -q 'ok: 0 lint findings'; then
  echo "FAIL: blood lint reported findings!" >&2
  exit 1
fi

echo "[3/7] Safe-tier & capability-boundary invariant check (0 std.Unsafe; caps: [] on pure packages)"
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

echo "[4/7] blood test --release (BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1)"
BLOOD_RT_SCRUB=1 BLOOD_RT_NOCACHE=1 blood test --release

echo "[5/7] blood test --release (--guard, --asan, --ubsan, --tsan blood_algos.spatial_par)"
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
blood test --release --tsan blood_algos.spatial_par

if command -v bun >/dev/null 2>&1; then
  echo "[6/7] bun:ffi cdylib parity, C header drift, & trap isolation check"
  case "$(uname -s)" in
    Darwin) LIB_EXT="dylib" ;;
    Linux)  LIB_EXT="so" ;;
    *)      LIB_EXT="dll" ;;
  esac
  TMP_HDR="${TMP_DIR}/blood_algos_ffi.h"
  blood build blood_algos.ffi --release --lto thin --emit cdylib \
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
  echo "[6/7] Skipping bun:ffi check (bun not found; set REQUIRE_BUN=1 to fail closed)"
fi

echo "[7/7] External consumer blood pkg lock & test check (pure caps: [] + opt-in spatial_par)"
SNAP_REPO="${TMP_DIR}/snap_repo"
mkdir -p "$SNAP_REPO"
cp workspace.blood "$SNAP_REPO/"
for dir in core grids spatial spatial_par search graph geo; do
  mkdir -p "${SNAP_REPO}/${dir}"
  cp "${dir}"/*.blood "${SNAP_REPO}/${dir}/"
done
git -C "$SNAP_REPO" init -q
git -C "$SNAP_REPO" -c user.name=verify -c user.email=verify@local add .
git -C "$SNAP_REPO" -c user.name=verify -c user.email=verify@local commit -q -m snapshot
git -C "$SNAP_REPO" tag v0.1.0

CONS_DIR="${TMP_DIR}/consumer"
CONS_CACHE="${TMP_DIR}/pkg_cache"
mkdir -p "$CONS_DIR" "$CONS_CACHE"
cat > "${CONS_DIR}/package.blood" <<EOF
Package {
    name: "external_consumer"
    caps: [.Scheduler]
    deps: [
        Dep { name: "blood_algos.grids", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "grids" } }
        Dep { name: "blood_algos.spatial", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "spatial" } }
        Dep { name: "blood_algos.spatial_par", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "spatial_par" }, caps: [.Scheduler] }
        Dep { name: "blood_algos.search", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "search" } }
        Dep { name: "blood_algos.graph", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "graph" } }
        Dep { name: "blood_algos.geo", source: .Git { url: "file://${SNAP_REPO}", tag: "v0.1.0", path: "geo" } }
    ]
}
EOF
cat > "${CONS_DIR}/main.blood" <<'EOF'
namespace external_consumer

test "external consumer exercises all blood_algos library packages" {
    // spatial + core (transitive)
    let boxes: Vec<f64> = [0.0, 0.0, 1.0, 1.0, 10.0, 10.0, 11.0, 11.0]
    let tree = blood_algos.spatial.FlatRTree.build_from_flat(boxes.view_of(), 2u64, 16u64)?
    let out: Vec<i32> = Vec.filled<i32>(1u64, -1i32)
    let found = tree.neighbors_into(0.2, 0.2, 100.0, mut out.view_of_mut())
    assert found == 1u64 && out[0u64] == 0i32

    // spatial_par (opt-in .Scheduler)
    provide { std.tasks.PoolTasks } {
        let ptree = blood_algos.spatial_par.build_from_flat_par(boxes.view_of(), 2u64, 16u64)?
        assert ptree.num_items == 2u64 && ptree.neighbors_into(0.2, 0.2, 100.0, mut out.view_of_mut()) == 1u64 && out[0u64] == 0i32
    }

    // grids
    let blk: Vec<u8> = [1u8, 0u8, 0u8, 0u8]
    let edt = blood_algos.grids.euclidean_distance_transform_sq(blk.view_of(), 2u64, 2u64)
    assert edt.len() == 4u64 && edt[0u64] == 0.0 && edt[3u64] == 2.0

    // search
    let astar = blood_algos.search.GridAStar.new(3u64, 3u64)
    let open: Vec<u8> = Vec.filled<u8>(9u64, 0u8)
    let path: Vec<i32> = Vec.filled<i32>(9u64, -1i32)
    assert astar.find_4_radix(open.view_of(), 0u64, 0u64, 2u64, 2u64, mut path.view_of_mut()) == 5u64

    // graph
    let uf = blood_algos.graph.UnionFind.new(4u64)
    assert uf.union(0u64, 1u64) && uf.connected(0u64, 1u64) && uf.count() == 3u64

    // geo
    let pts: Vec<f64> = [0.0, 0.0, 4.0, 0.0, 2.0, 3.0, 2.0, 1.0]
    let mesh = blood_algos.geo.delaunay_triangulate(pts.view_of())
    assert blood_algos.geo.verify_delaunay_mesh(pts.view_of(), mesh)
}
EOF
(
  cd "$CONS_DIR"
  BLOOD_PKG_ALLOW_LOCAL=1 BLOOD_PKG_CACHE="$CONS_CACHE" blood pkg lock
  BLOOD_PKG_ALLOW_LOCAL=1 BLOOD_PKG_CACHE="$CONS_CACHE" blood check
  set +e
  CONS_OUT="$(BLOOD_PKG_ALLOW_LOCAL=1 BLOOD_PKG_CACHE="$CONS_CACHE" blood test 2>&1)"
  CONS_RC=$?
  set -e
  echo "$CONS_OUT"
  if [ "$CONS_RC" -ne 0 ] || ! printf '%s\n' "$CONS_OUT" | grep -q 'passed=1 failed=0 skipped=0 refused=0'; then
    echo "FAIL: external consumer test did not pass cleanly (rc=${CONS_RC})!" >&2
    exit 1
  fi
)

echo "ALL CHECKS PASSED."
