# Set default recipe to show available commands
default:
    @just --list

# Build all targets in the workspace
build:
    bazel build //...

# Run all unit tests with error logs on failure
test:
    bazel test //... --test_output=errors

# Run AddressSanitizer and UndefinedBehaviorSanitizer checks
sanitizers:
    bazel test --config=asan //... --test_output=errors
    bazel test --config=ubsan //... --test_output=errors

# Run C++ linter (clang-tidy)
lint:
    sh tools/run-clang-tidy.sh

# Run local verification (lint, tests, and sanitizers)
check: lint test sanitizers

# Run benchmarks (optional filter argument: `just bench BM_Memcpy` or `just bench "" results/my_bench.json`)
bench filter="" out="":
    bazel run //benchmarks/memory:memcpy_benchmark -- \
        {{ if filter != "" { "--benchmark_filter=" + filter } else { "" } }} \
        {{ if out != "" { "--benchmark_format=json --benchmark_out=$PWD/" + out } else { "" } }}

# Run packet scenario benchmarks (optional seed, filter, and JSON output path)
bench-scenario seed="" filter="" out="":
    {{ if seed != "" { "MEMCOPY_BENCH_SEED=" + seed + " " } else { "" } }}bazel run //benchmarks/scenarios:packet_scenario_benchmark -- \
        {{ if filter != "" { "--benchmark_filter=" + filter } else { "" } }} \
        {{ if out != "" { "--benchmark_format=json --benchmark_out=$PWD/" + out } else { "" } }}

# Generate interactive Plotly charts from benchmark results (uses active python3)
plot input="results/all_methods_benchmark.json" output="reports":
    python3 plot/plot.py {{ input }} {{ output }}

# Run benchmarks and immediately build plots
bench-plot filter="" out="results/all_methods_benchmark.json" reports="reports":
    just bench "{{ filter }}" "{{ out }}"
    just plot "{{ out }}" "{{ reports }}"

# Run a multi-run experiment described by a JSON config (uses active python3)
experiment config="scenarios/example_scenario.json" results="results" reports="reports":
    python3 tools/run_experiment.py {{ config }} \
        --results-dir {{ results }} --reports-dir {{ reports }}

# Recompute statistics for the latest run of an experiment (uses active python3)
stats config="scenarios/example_scenario.json" results="results":
    python3 tools/run_experiment.py {{ config }} \
        --results-dir {{ results }} --stats-only --skip-plot

# Unit tests for the statistics layer (uses active python3)
stats-test:
    python3 -m unittest discover -s tools/tests -v

# Refresh compile_commands.json for clangd and IDE completion
compile-commands:
    bazel run @hedron_compile_commands//:refresh_all

# Remove local build outputs and symlinks
clean:
    bazel clean

# Wipe the entire local Bazel cache and reset external downloads
clean-all:
    bazel clean --expunge
