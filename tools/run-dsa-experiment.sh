#!/usr/bin/env bash
set -euo pipefail

usage() {
  cat <<'EOF'
Usage: tools/run-dsa-experiment.sh [--repo URL] [--ref REF] [--out DIRECTORY]
                                   [--wq /dev/dsa/wqN.N]

Clone and build the requested revision, then record libc memcpy and DSA results.
By default URL and REF come from this checkout's origin and HEAD. The revision
must be reachable from the remote. DIRECTORY must not already exist.
EOF
}

repo=""
ref=""
out=""
wq=${MEMCOPY_DSA_WQ:-}
while (($#)); do
  case $1 in
    --repo|--ref|--out|--wq)
      (($# >= 2)) || { usage >&2; exit 2; }
      case $1 in
        --repo) repo=$2 ;;
        --ref) ref=$2 ;;
        --out) out=$2 ;;
        --wq) wq=$2 ;;
      esac
      shift 2 ;;
    --help) usage; exit 0 ;;
    *) usage >&2; exit 2 ;;
  esac
done

script_root=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
repo=${repo:-$(git -C "$script_root" remote get-url origin)}
ref=${ref:-$(git -C "$script_root" rev-parse HEAD)}
out=${out:-"$PWD/dsa-results-$(date -u +%Y%m%dT%H%M%SZ)"}
[[ ! -e $out ]] || { echo "Output already exists: $out" >&2; exit 1; }
mkdir -p -- "$out"
out=$(cd -- "$out" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT

# Keep a record even when a later clone, build, or benchmark step fails.
{
  printf 'UTC: '; date -u --iso-8601=seconds
  printf 'requested ref: %s\n' "$ref"
  printf 'kernel: '; uname -a
  printf '\nOS:\n'; cat /etc/os-release
  printf '\nCPU:\n'; lscpu
  printf '\nPCI devices:\n'; lspci -nn 2>&1 || true
  printf '\nDSA devices:\n'; ls -la /dev/dsa /sys/bus/dsa/devices 2>&1 || true
  printf '\nDSA configuration:\n'; accel-config list -i 2>&1 || true
  printf '\nCompiler:\n'; clang --version 2>&1 || true
  printf '\nCMake:\n'; cmake --version 2>&1 || true
  printf '\nBazelisk:\n'; bazel version 2>&1 || true
} >"$out/system.txt"

git clone --no-checkout -- "$repo" "$tmp/source" >"$out/clone.log" 2>&1 || {
  echo "Clone failed; see $out/clone.log" >&2; exit 1;
}
git -C "$tmp/source" checkout --detach "$ref" -- >>"$out/clone.log" 2>&1 || {
  echo "Revision $ref is not available from the remote; push it or pass --ref. See $out/clone.log" >&2; exit 1;
}
git -C "$tmp/source" rev-parse HEAD >"$out/revision.txt"
git -C "$tmp/source" show -s --format=fuller HEAD >"$out/commit.txt"
git -C "$tmp/source" archive --format=tar.gz -o "$out/source.tar.gz" HEAD
cp "$tmp/source/.bazelversion" "$out/bazel-version.txt"

if ! grep -qw enqcmd /proc/cpuinfo; then
  echo 'CPU or guest does not expose ENQCMD; DSA user queue submission is unavailable.' | tee "$out/preflight.txt" >&2
  exit 1
fi
if [[ -z $wq ]]; then
  for candidate in /dev/dsa/wq*; do
    [[ -c $candidate && -r $candidate && -w $candidate ]] || continue
    name=${candidate##*/}
    [[ $(cat "/sys/bus/dsa/devices/$name/mode" 2>/dev/null || true) == shared ]] || continue
    [[ $(cat "/sys/bus/dsa/devices/$name/block_on_fault" 2>/dev/null || true) == 1 ]] || continue
    wq=$candidate
    break
  done
fi
[[ $wq =~ ^/dev/dsa/wq[0-9]+\.[0-9]+$ && -c $wq && -r $wq && -w $wq ]] || {
  echo 'No accessible DSA work queue. Configure a shared user queue with block-on-fault enabled or pass --wq.' | tee "$out/preflight.txt" >&2; exit 1;
}
name=${wq##*/}
queue_sys=/sys/bus/dsa/devices/$name
[[ $(cat "$queue_sys/mode" 2>/dev/null || true) == shared && $(cat "$queue_sys/block_on_fault" 2>/dev/null || true) == 1 ]] || {
  echo "$wq must be a shared queue with block-on-fault enabled." | tee "$out/preflight.txt" >&2; exit 1;
}
{
  printf 'Selected work queue: %s\n' "$wq"
  for attr in state mode type block_on_fault size threshold max_transfer_size; do
    printf '%s: ' "$attr"; cat "$queue_sys/$attr" 2>/dev/null || true
  done
} >"$out/preflight.txt"
max_transfer=$(cat "$queue_sys/max_transfer_size")
[[ $max_transfer =~ ^[0-9]+$ && $max_transfer -ge 67108864 ]] || {
  echo "$wq must support transfers of at least 64 MiB." | tee -a "$out/preflight.txt" >&2; exit 1;
}

cd "$tmp/source"
if ! env -u LD_PRELOAD bazel build --repo_env=CC=clang --repo_env=CXX=clang++ //benchmarks/memory:memcpy_benchmark //benchmarks/memory:dsa_benchmark >"$out/build.log" 2>&1; then
  echo "Build failed; see $out/build.log" >&2; exit 1
fi
cp -L bazel-bin/benchmarks/memory/{memcpy_benchmark,dsa_benchmark} "$out/"
cp -L bazel-bin/third_party/dto/dto_explicit/lib/libdto_explicit.so "$out/"

# The baseline must resolve libc memcpy without DTO or another interposer.
baseline_status=0
env -u LD_PRELOAD timeout 15m "$out/memcpy_benchmark" \
  --benchmark_filter='^BM_Memcpy/' --benchmark_min_time=0.5s --benchmark_repetitions=3 \
  --benchmark_out="$out/memcpy.json" --benchmark_out_format=json >"$out/memcpy.log" 2>&1 || baseline_status=$?
dsa_status=0
env -u LD_PRELOAD -u DTO_LOG_FILE DTO_WQ_LIST="$name" DTO_USESTDC_CALLS=0 \
  DTO_LOG_LEVEL=0 DTO_WAIT_METHOD=busypoll LD_LIBRARY_PATH="$out:${LD_LIBRARY_PATH:-}" \
  timeout 15m "$out/dsa_benchmark" \
  --benchmark_filter='^BM_DsaCopy/' --benchmark_min_time=0.5s --benchmark_repetitions=3 \
  --benchmark_out="$out/dsa.json" --benchmark_out_format=json >"$out/dsa.log" 2>&1 || dsa_status=$?

if ((baseline_status != 0 || dsa_status != 0)); then
  echo "Benchmark exited with status $baseline_status (memcpy), $dsa_status (DSA); see logs in $out" >&2
  exit 1
fi
# Google Benchmark can return success even if a case was skipped with an error.
python3 - "$out" <<'PY'
import json
import pathlib
import re
import sys

out = pathlib.Path(sys.argv[1])
for filename, prefix in (("memcpy.json", "BM_Memcpy"), ("dsa.json", "BM_DsaCopy")):
    try:
        rows = json.loads((out / filename).read_text())["benchmarks"]
        if not rows or any(row.get("error_occurred") for row in rows):
            raise ValueError("no measurements or a benchmark case reported an error")
        actual = {int(match.group(1)) for row in rows
                  if (match := re.match(r"^" + prefix + r"/(\d+)(?:/|$)", row["name"]))}
        expected = {64 * 4**i for i in range(11)}
        if actual != expected:
            raise ValueError(f"expected sizes {sorted(expected)}, got {sorted(actual)}")
    except (OSError, ValueError, KeyError) as exc:
        print(f"Invalid {filename}: {exc}; inspect the corresponding log", file=sys.stderr)
        sys.exit(1)
print(f"Results saved in {out}")
PY
