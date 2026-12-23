# memcopy-bench

A C/C++ research framework for evaluating data movement and frame-processing
techniques in Telecom L2 scenarios. The initial focus is PDCP and GTP-U frame
processing on x86, while reusable library code avoids unnecessary
architecture-specific assumptions.

## Layout

- `lib/` — reusable frame, memory, transport, and scenario implementations.
  Libraries do not depend on benchmarking or reporting infrastructure.
  `lib/test/` is reserved for shared test-only support; component unit tests
  remain colocated with their implementations.
- `harness/` — shared Google Benchmark registration helpers (`register.hpp`)
  and `BENCHMARK_MAIN()` (`main.cpp`).
- `workloads/` — benchmark workload definitions (`packet_copy/`, `memset/`),
  each with `workload.hpp`, `registry.hpp`, and a `workload.json` descriptor
  used by `tools/gen_experiment.py`.
- `experiments/` — generated experiment binaries under
  `experiments/generated/<stem>/` (gitignored, created by
  `tools/gen_experiment.py`), plus one hand-written example (`memset_quick.cpp`).
- `scenarios/` — JSON experiment configs consumed by `tools/gen_experiment.py`
  and `tools/run_experiment.py`.
- `plot/` — Plotly chart generation script (`plot.py`).
- `tools/` — experiment generation, execution, statistics, and reporting
  utilities.
- `results/` — raw benchmark output, experiment metadata, statistics, and
  per-run HTML reports.
- `reports/` — research findings and standalone charts/analysis.

## Prerequisites

Install [Bazelisk](https://github.com/bazelbuild/bazelisk). It selects the
Bazel version pinned in `.bazelversion`. Commands are run from the repository
root. Optimized mode is enabled by default in `.bazelrc`.

## C++ editor tooling

Generate Bazel-aware compile commands for `clangd` and `clang-tidy` after
changing C++ sources, targets, dependencies, or compile settings:

```bash
bazel run @hedron_compile_commands//:refresh_all
```

The generated root-level `compile_commands.json` is intentionally ignored by
Git. Restart the editor language server after refreshing it if it does not
reload the database automatically.

## Build, lint, and test

```bash
bazel build //...
bazel test //...

# Fast non-benchmark build profile for quick compile/test iteration:
bazel build --config=fast //...
```

Run the same C++ lint check used by CI (requires `clang-tidy` on `PATH`):

```bash
sh tools/run-clang-tidy.sh
```

Run tests with the supported sanitizers:

```bash
bazel test --config=asan //... --test_output=errors
bazel test --config=ubsan //... --test_output=errors
```

For example, the initial reusable algorithm and its colocated test are:

```bash
bazel build //lib/memory:memcpy
bazel test //lib/memory:memcpy_test
```

## Run a benchmark

Generate and build a minimal binary containing only the implementations and
parameters listed in a scenario JSON config:

```bash
python3 tools/gen_experiment.py scenarios/violet_quick_scenario.json --build
# or
just experiment-gen scenarios/violet_quick_scenario.json

# Run the generated binary directly (Google Benchmark options work as usual):
./bazel-bin/experiments/generated/violet_quick_scenario/bench \
  --benchmark_filter='BM_PacketScenario/Memcpy/h8/a0/p4096/pad0' \
  --benchmark_format=json \
  --benchmark_out=results/memcpy-4096.json

# Specify packet scenario benchmark seed using an environment variable:
MEMCOPY_BENCH_SEED=228337 ./bazel-bin/experiments/generated/violet_quick_scenario/bench
```

To see how to wire a benchmark binary by hand (the same pattern
`tools/gen_experiment.py` emits), see `experiments/memset_quick.cpp`:

```bash
bazel run //experiments:memset_quick
# or build only:
just experiment-build memset_quick
```

Store matching experiment metadata alongside raw output in `results/`. Use
`reports/` for derived analysis.

## Multi-run experiments and statistics

`tools/run_experiment.py` repeats a selected set of scenarios and computes
descriptive statistics over the repetitions. The full reference for config
keys, CLI flags, isolation modes and the output layout is in
[`tools/README.md`](tools/README.md).

Install the Python dependencies once in a virtual environment (numpy and scipy
are required by the statistics layer), then activate it before running `just`
recipes that call `python3`:

```bash
python3 -m venv .venv
source .venv/bin/activate
pip install -r tools/requirements.txt
```

Run an experiment and generate its statistics, charts, and report:

```bash
python3 tools/run_experiment.py scenarios/stability_scenario.json --build
# or
just experiment scenarios/stability_scenario.json
```

Passing `--build` invokes `tools/gen_experiment.py` to generate and build a
minimal binary for the config's `workload`, `impls`, and `params`. Without
`--build`, `run_experiment.py` requires an explicit `binary` path in the JSON
config.

An experiment runs `runs` measured rounds plus an optional number of
discarded `warmup_runs`. Each launch performs `repetitions` in-process Google
Benchmark repetitions, so one benchmark yields `runs * repetitions`
independent observations. `isolation` controls process granularity:

- `batch` — one process per round runs every selected benchmark;
- `per-benchmark` — one process per benchmark in a seeded shuffled order.
  Slower, but removes ordering and drift effects.

Every observation is appended to `measurements.jsonl` immediately. If a run is
interrupted, continue it with `--resume`; `--stats-only` recomputes statistics
from existing measurements without launching anything:

```bash
python3 tools/run_experiment.py scenarios/stability_scenario.json --resume
python3 tools/run_experiment.py scenarios/stability_scenario.json --stats-only
python3 tools/run_experiment.py scenarios/stability_scenario.json --dry-run
```

Results are written to `results/<name>/<UTC timestamp>/`:

- `measurements.jsonl` — one line per observation (raw data);
- `raw/round-NNN.json` — raw Google Benchmark JSON (batch isolation);
- `meta.json` — config, environment changes, system information;
- `stats.json` / `stats.csv` — medians, percentiles, CV, confidence intervals,
  per-round medians, and within/between-round dispersion for both CPU time and
  real time.

`results/<name>/latest` points at the most recent run. Warm-up rounds are kept
in `measurements.jsonl` but excluded from statistics. Outliers are never
dropped silently: with `stats.trim` set to `iqr` or `mad`, removed values are
listed under `discarded`.

Plots are generated from `stats.json`: each series is a median line with a
mean ± standard-deviation band and whiskers for every configured percentile,
separately for CPU time and real time. Raw single-run JSON files are still
accepted by `plot/plot.py` and keep the original chart names.
`tools/build_report.py` combines the statistics and system metadata into a
self-contained interactive HTML report at
`results/<name>/<UTC timestamp>/report.html`.

## Development workflow

1. Add an algorithm or explicit frame-processing scenario under `lib/`.
2. Add colocated functional tests and run `bazel test`.
3. Add or extend a workload under `workloads/` (`workload.hpp`, `registry.hpp`,
   `workload.json`), a target under `experiments/`, or a config under
   `scenarios/`.
4. Run controlled experiments with `just experiment <config>` (or
   `tools/run_experiment.py <config> --build`).
5. Analyze results in `results/<name>/<UTC timestamp>/report.html` and
   `reports/`.

A scenario describes *what* happens to a frame; algorithms describe *how* an
individual operation is performed. Keep those concerns separate so algorithms
can be compared across independent research cases.
