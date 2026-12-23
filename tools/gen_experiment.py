#!/usr/bin/env python3
"""Generic experiment code generator driven entirely by workload.json descriptors.

Reads a scenario JSON (workload, impls, params) plus workloads/<dir>/workload.json
and emits one tiny C++ file per impl under experiments/generated/<stem>/ along
with a BUILD.bazel target. Knows nothing about any specific workload or param name.
"""

import argparse
import itertools
import json
import re
import subprocess
import sys
from pathlib import Path

REPO_ROOT = Path(__file__).resolve().parents[1]
WORKLOADS_DIR = REPO_ROOT / "workloads"
GENERATED_ROOT = REPO_ROOT / "experiments" / "generated"


def find_workload_descriptor(workload_ref):
    """Locate workloads/<dir>/workload.json by directory name or descriptor 'name'."""
    if not workload_ref or not isinstance(workload_ref, str):
        raise ValueError("'workload' must be a non-empty string")
    direct = WORKLOADS_DIR / workload_ref / "workload.json"
    if direct.is_file():
        return json.loads(direct.read_text(encoding="utf-8"))
    for path in sorted(WORKLOADS_DIR.glob("*/workload.json")):
        desc = json.loads(path.read_text(encoding="utf-8"))
        if desc.get("name") == workload_ref:
            return desc
    raise ValueError(
        f"Unknown workload {workload_ref!r}; expected workloads/<name>/workload.json"
    )


def _format_literal(value):
    if isinstance(value, bool):
        return "true" if value else "false"
    if isinstance(value, int):
        return str(value)
    if isinstance(value, str):
        return value
    raise ValueError(f"Unsupported compile-time parameter value: {value!r}")


def _slug(name):
    return re.sub(r"[^A-Za-z0-9_]", "_", name).lower()


def _resolve_param_grid(cfg, desc):
    param_names = desc["params"]
    defaults = desc.get("defaults", {})
    user_params = cfg.get("params") or {}
    lists = []
    for key in param_names:
        values = user_params.get(key, defaults.get(key))
        if not isinstance(values, list) or not values:
            raise ValueError(
                f"Missing or empty param {key!r} for workload {desc.get('name')!r}"
            )
        lists.append([_format_literal(v) for v in values])
    return list(itertools.product(*lists))


def _emit_impl_cpp(desc, impl, tuples):
    ns = desc["namespace"]
    header = desc["header"]
    registry = desc["registry"]

    lines = [
        '#include "harness/register.hpp"',
        f'#include "{header}"',
        f'#include "{registry}"',
        "",
        "namespace {",
        "const bool kRegistered = [] {",
        "  violet_bench::harness::RegisterMany<",
        f"      {ns}::Workload,",
        f"      {ns}::registry::{impl},",
    ]
    for idx, tup in enumerate(tuples):
        comma = "," if idx + 1 < len(tuples) else ""
        args = ", ".join(tup)
        lines.append(f"      {ns}::Params<{args}>{comma}")
    lines += [
        f'  >("{impl}");',
        "  return true;",
        "}();",
        "}  // namespace",
        "",
    ]
    return "\n".join(lines)


def generate_experiment(config_path):
    """Generate experiments/generated/<stem>/ for config_path and return Bazel target info."""
    config_path = Path(config_path)
    cfg = json.loads(config_path.read_text(encoding="utf-8"))
    desc = find_workload_descriptor(cfg.get("workload"))

    impls = cfg.get("impls")
    if not isinstance(impls, list) or not impls:
        raise ValueError("'impls' must be a non-empty list of strings")

    tuples = _resolve_param_grid(cfg, desc)
    stem = _slug(config_path.stem)
    out_dir = GENERATED_ROOT / stem
    out_dir.mkdir(parents=True, exist_ok=True)

    src_names = []
    for impl in impls:
        filename = f"{_slug(impl)}.cpp"
        content = _emit_impl_cpp(desc, impl, tuples)
        target_file = out_dir / filename
        if not target_file.exists() or target_file.read_text(encoding="utf-8") != content:
            target_file.write_text(content, encoding="utf-8")
        src_names.append(filename)

    srcs_bzl = ",\n        ".join(f'"{s}"' for s in src_names)
    build_content = (
        'load("@rules_cc//cc:defs.bzl", "cc_binary")\n\n'
        'package(default_visibility = ["//visibility:public"])\n\n'
        "cc_binary(\n"
        '    name = "bench",\n'
        "    srcs = [\n"
        f"        {srcs_bzl},\n"
        "    ],\n"
        "    deps = [\n"
        '        "//harness",\n'
        '        "//harness:main",\n'
        f'        "{desc["bazel_target"]}",\n'
        "    ],\n"
        ")\n"
    )
    build_file = out_dir / "BUILD.bazel"
    if not build_file.exists() or build_file.read_text(encoding="utf-8") != build_content:
        build_file.write_text(build_content, encoding="utf-8")

    return {
        "target": f"//experiments/generated/{stem}:bench",
        "binary": f"bazel-bin/experiments/generated/{stem}/bench",
        "count": len(impls) * len(tuples),
        "out_dir": out_dir,
    }


def generate_and_build(config_path):
    info = generate_experiment(config_path)
    print(
        f"Building {info['target']} ({info['count']} benchmark instantiations)...",
        file=sys.stderr,
    )
    subprocess.run(
        ["bazel", "build", info["target"]],
        cwd=REPO_ROOT,
        check=True,
    )
    return info["binary"]


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("config", help="Path to scenario JSON config")
    parser.add_argument(
        "--build", action="store_true", help="Also build the generated Bazel target"
    )
    args = parser.parse_args(argv)

    if args.build:
        binary = generate_and_build(args.config)
        print(binary)
    else:
        info = generate_experiment(args.config)
        print(f"{info['target']} -> {info['binary']} ({info['count']} instantiations)")
    return 0


if __name__ == "__main__":
    sys.exit(main())
