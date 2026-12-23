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

# Generate interactive Plotly charts from benchmark results (uses active python3)
plot input="results/all_methods_benchmark.json" output="reports":
    python3 plot/plot.py {{ input }} {{ output }}

# Build a hand-written example binary under //experiments
experiment-build target="memset_quick":
    bazel build //experiments:{{ target }}

# Generate and build a minimal experiment binary under experiments/generated/ (uses active python3)
experiment-gen config="scenarios/example_scenario.json":
    python3 tools/gen_experiment.py {{ config }} --build

# Build and run a multi-run experiment described by a JSON config (uses active python3)
experiment config="scenarios/example_scenario.json" results="results" reports="reports":
    python3 tools/run_experiment.py {{ config }} --build \
        --results-dir {{ results }} --reports-dir {{ reports }}

# Build as current user, then run under sudo (for governor/no_turbo/nice)
experiment-sudo config="scenarios/example_scenario.json" results="results" reports="reports":
    #!/usr/bin/env bash
    set -euo pipefail
    bin="$(python3 tools/gen_experiment.py "{{ config }}" --build)"
    sudo "$(command -v python3)" tools/run_experiment.py "{{ config }}" \
        --binary "$bin" --results-dir "{{ results }}" --reports-dir "{{ reports }}"
    sudo chown -R "$(id -u):$(id -g)" "{{ results }}"

# Recompute statistics for the latest run of an experiment (uses active python3)
stats config="scenarios/example_scenario.json" results="results":
    python3 tools/run_experiment.py {{ config }} \
        --results-dir {{ results }} --stats-only --skip-plot

# Unit tests for experiment tooling (stats, report, environment; uses active python3)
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
