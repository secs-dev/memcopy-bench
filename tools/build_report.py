#!/usr/bin/env python3
"""Assemble one interactive HTML report from a run's statistics and metadata.

The experiment orchestrator writes ``stats.json`` and ``meta.json``. Each
benchmark entry in ``stats.json`` carries generic ``workload``, ``impl``, and
``params`` fields. This tool produces a single self-contained HTML page (loading
Plotly from CDN) with:

* system, experiment, run, and environment characteristics;
* workloads, parameter sweeps, and implementations measured;
* paired comparisons against a baseline implementation;
* one interactive Plotly viewer with vertical switches on the left for every
  varying dimension (X-axis, workload params, quantity, metric, view mode);
* a data table underneath, synced to the currently selected slice.

Example
-------
    python tools/build_report.py \\
        results/demo/20260101T000000Z/stats.json \\
        --meta results/demo/20260101T000000Z/meta.json \\
        --output reports/demo_report.html
"""
from __future__ import annotations

import argparse
import html
import json
import math
import re
import statistics
import sys
from datetime import datetime, timezone
from pathlib import Path

try:
    from scipy.stats import wilcoxon as _scipy_wilcoxon
except ImportError:  # pragma: no cover - optional when run without scipy
    _scipy_wilcoxon = None

PERCENTILE_RE = re.compile(r"^p(\d+(?:\.\d+)?)$")

METRIC_LABELS = {"cpu": "CPU time", "real": "Real time"}
QUANTITY_LABELS = {
    "throughput_gbps": "Throughput",
    "time_ns": "Time",
}
QUANTITY_UNITS = {
    "throughput_gbps": "GB/s",
    "time_ns": "ns",
}

PLOTLY_CDN_URL = "https://cdn.plot.ly/plotly-2.35.2.min.js"

SYSTEM_HIDDEN_KEYS = {"git_sha", "git_commit", "git_revision", "revision"}


# --- Formatting helpers ----------------------------------------------------


def esc(value) -> str:
    return html.escape("" if value is None else str(value))


def fmt(value) -> str:
    if value is None:
        return "—"
    if isinstance(value, bool):
        return "yes" if value else "no"
    if isinstance(value, int):
        return f"{value:,}"
    if isinstance(value, float):
        if not math.isfinite(value):
            return str(value)
        absolute = abs(value)
        if absolute >= 1000:
            return f"{value:,.2f}"
        if absolute >= 1:
            return f"{value:.3f}"
        if absolute == 0:
            return "0"
        return f"{value:.4g}"
    if isinstance(value, (dict, list, tuple)):
        return f"<pre>{esc(json.dumps(value, indent=2, ensure_ascii=False))}</pre>"
    return esc(value)


def kv_table(items: dict) -> str:
    rows = "".join(
        f"<tr><th>{esc(key)}</th><td>{fmt(value)}</td></tr>"
        for key, value in items.items()
    )
    return f'<table class="kv">{rows}</table>'


def data_table(headers: list[str], rows: list[list]) -> str:
    head = "".join(f"<th>{esc(h)}</th>" for h in headers)
    body = "".join(
        "<tr>" + "".join(f"<td>{fmt(cell)}</td>" for cell in row) + "</tr>"
        for row in rows
    )
    return (f'<div class="table-wrap"><table class="data">'
            f"<thead><tr>{head}</tr></thead><tbody>{body}</tbody>"
            f"</table></div>")


def read_json(path: Path) -> dict:
    with path.open(encoding="utf-8") as f:
        return json.load(f)


def percentile_keys(summaries: list[dict]) -> list[str]:
    keys = {
        key for summary in summaries for key in summary
        if PERCENTILE_RE.match(key)
    }
    return sorted(keys, key=lambda key: float(key[1:]))


def _sort_key(value):
    if isinstance(value, (int, float)) and not isinstance(value, bool):
        return (0, float(value), "")
    return (1, 0.0, str(value))


def entry_meta(name: str, entry: dict) -> dict:
    """Return generic ``{workload, impl, params}`` for a stats.json entry."""
    workload = entry.get("workload")
    impl = entry.get("impl")
    params = entry.get("params")
    if not workload or not impl or not isinstance(params, dict):
        raise ValueError(
            f"benchmark {name!r} is missing required generic fields "
            "(workload, impl, params)")
    return {"workload": str(workload), "impl": str(impl), "params": dict(params)}


def build_viewer_payload(stats: dict) -> dict:
    """Pack generic benchmark series and cache info for the Plotly viewer."""
    records = []
    workloads: list[str] = []
    seen_workloads: set[str] = set()
    for name, entry in sorted(stats.get("benchmarks", {}).items()):
        meta = entry_meta(name, entry)
        workload = meta["workload"]
        if workload not in seen_workloads:
            seen_workloads.add(workload)
            workloads.append(workload)
        metrics_out = {}
        for metric, block in (entry.get("metrics") or {}).items():
            if not isinstance(block, dict):
                continue
            metric_data: dict = {}
            for key, value in block.items():
                if key == "per_round_median_ns":
                    continue
                if isinstance(value, dict) and value.get("n") is not None:
                    metric_data[key] = value
                elif isinstance(value, (int, float)) and math.isfinite(value):
                    metric_data[key] = value
            if metric_data:
                metrics_out[metric] = metric_data
        records.append({
            "name": name,
            "workload": workload,
            "impl": meta["impl"],
            "params": meta["params"],
            "bytes": entry.get("bytes"),
            "metrics": metrics_out,
        })

    caches = (stats.get("environment") or {}).get("caches") or []
    return {
        "workloads": workloads,
        "records": records,
        "caches": caches,
        "metricLabels": METRIC_LABELS,
        "quantityLabels": QUANTITY_LABELS,
        "quantityUnits": QUANTITY_UNITS,
    }


def json_for_script_tag(data: dict) -> str:
    return json.dumps(data, ensure_ascii=False).replace("</", "<\\/")


# --- Report sections --------------------------------------------------------


def readable_env(env) -> str:
    if not isinstance(env, dict):
        return fmt(env)
    parts = []
    for key, value in env.items():
        if value is None:
            continue
        if key == "taskset_cpus":
            cpus = value if isinstance(value, (list, tuple)) else [value]
            parts.append("CPUs " + ", ".join(str(cpu) for cpu in cpus))
        elif key == "governor":
            parts.append(f"governor {value}")
        elif key == "no_turbo":
            parts.append("turbo " + ("disabled" if value else "enabled"))
        else:
            parts.append(f"{key}: {value}")
    return "; ".join(parts) if parts else "not set"


def experiment_items(experiment: dict) -> dict:
    items = {}
    for key, value in experiment.items():
        if key == "env":
            items["env"] = readable_env(value)
        else:
            items[key] = value
    return items


def topology_section(topology: dict) -> str:
    if not topology:
        return ""
    parts = []
    if topology.get("warnings"):
        parts.append("<ul>" + "".join(
            f"<li><b>{esc(w)}</b></li>" for w in topology["warnings"]) + "</ul>")

    cpus = topology.get("requested_cpus")
    if cpus:
        parts.append("<p><b>Requested CPUs:</b> "
                     + esc(", ".join(str(c) for c in cpus)) + "</p>")

    siblings = topology.get("thread_siblings_list")
    if siblings:
        rows = [[cpu, sib] for cpu, sib
                in sorted(siblings.items(), key=lambda kv: int(kv[0]))]
        parts.append("<h4>SMT siblings</h4>")
        parts.append(data_table(["CPU", "Thread siblings"], rows))

    core_ids = topology.get("core_ids") or {}
    package_ids = topology.get("physical_package_ids") or {}
    if core_ids or package_ids:
        cpus_sorted = sorted(set(core_ids) | set(package_ids), key=int)
        rows = [[cpu, core_ids.get(cpu), package_ids.get(cpu)]
                for cpu in cpus_sorted]
        parts.append("<h4>Core / package mapping</h4>")
        parts.append(data_table(["CPU", "core_id", "package_id"], rows))

    global_rows = []
    for key in ("isolated_cpus", "online_cpus", "smt_control", "numa_nodes",
                "logical_processors", "physical_cpus", "logical_cpus"):
        if topology.get(key) is not None:
            global_rows.append([key, topology[key]])
    if global_rows:
        parts.append("<h4>Global CPU state</h4>")
        parts.append(data_table(["Parameter", "Value"], global_rows))

    lscpu = topology.get("lscpu")
    if lscpu:
        parts.append("<details><summary>lscpu -J</summary>"
                     f"<pre>{esc(json.dumps(lscpu, indent=2))}</pre>"
                     "</details>")
    return "\n".join(parts)


def system_items(system: dict) -> dict:
    return {key: value for key, value in system.items()
            if key not in SYSTEM_HIDDEN_KEYS}


def system_section(meta: dict | None, stats: dict) -> str:
    parts = []
    if meta:
        for title, key in (
                ("Experiment", "experiment"),
                ("Run", "run"),
                ("System", "system")):
            value = meta.get(key)
            if not value:
                continue
            if key == "experiment":
                value = experiment_items(value)
            elif key == "system":
                value = system_items(value)
            parts.append(f"<h3>{esc(title)}</h3>{kv_table(value)}")

        env = meta.get("environment")
        if env:
            env_main = {k: v for k, v in env.items() if k != "topology"}
            parts.append("<h3>Environment</h3>")
            if env_main:
                parts.append(kv_table(env_main))
            topology = env.get("topology")
            if topology:
                parts.append("<h3>CPU topology</h3>")
                parts.append(topology_section(topology))
    else:
        parts.append('<p class="muted">meta.json was not supplied; only '
                     "statistics-side environment data is shown.</p>")

    environment = stats.get("environment") or {}
    rounds = environment.get("rounds") or {}
    if rounds:
        rd_headers = ["Round", "CPUs", "MHz", "Scaling", "Load avg"]
        rd_rows = []
        for rnd, ctx in sorted(rounds.items(), key=lambda kv: int(kv[0])):
            rd_rows.append([
                rnd, ctx.get("num_cpus"), ctx.get("mhz_per_cpu"),
                ctx.get("cpu_scaling_enabled"), ctx.get("load_avg"),
            ])
        parts.append("<h3>Round contexts</h3>")
        parts.append(data_table(rd_headers, rd_rows))

    caches = environment.get("caches") or []
    if caches:
        rows = [
            [c.get("level"), c.get("type"), c.get("size"),
             c.get("num_sharing")]
            for c in caches
        ]
        parts.append("<h3>Cache hierarchy</h3>")
        parts.append(data_table(
            ["Level", "Type", "Size (bytes)", "Sharing"], rows))
    return "\n".join(parts)


def workloads_section(stats: dict) -> str:
    by_workload: dict[str, dict] = {}
    for name, entry in stats.get("benchmarks", {}).items():
        meta = entry_meta(name, entry)
        wl = by_workload.setdefault(
            meta["workload"], {"impls": set(), "count": 0, "params": {}})
        wl["impls"].add(meta["impl"])
        wl["count"] += 1
        for k, v in meta["params"].items():
            wl["params"].setdefault(k, set()).add(v)

    parts = []
    if by_workload:
        rows = []
        for workload, info in sorted(by_workload.items()):
            param_summary = "; ".join(
                f"{k}={sorted(vs, key=_sort_key)}"
                for k, vs in info["params"].items()
            )
            rows.append([
                workload,
                ", ".join(sorted(info["impls"])),
                info["count"],
                param_summary or "—",
            ])
        parts.append(data_table(
            ["Workload", "Implementations", "Benchmarks", "Parameters"], rows))

    totals = stats.get("totals") or {}
    config = stats.get("config") or {}
    summary = {
        "experiment": stats.get("experiment"),
        "observations": totals.get("observations"),
        "warmup observations": totals.get("warmup_observations"),
        "benchmarks": totals.get("benchmarks"),
        "failed launches": totals.get("failed_launches"),
        "runs": config.get("runs"),
        "warmup runs": config.get("warmup_runs"),
        "repetitions": config.get("repetitions"),
        "isolation": config.get("isolation"),
        "seed": config.get("seed"),
        "percentiles": (config.get("stats") or {}).get("percentiles"),
    }
    parts.append("<h3>Run summary</h3>")
    parts.append(kv_table(summary))
    return "\n".join(parts)


def warnings_section(stats: dict) -> str:
    warnings = stats.get("warnings") or []
    gaps = stats.get("gaps") or []
    parts = []
    if warnings:
        parts.append("<ul>" + "".join(
            f"<li>{esc(w)}</li>" for w in warnings) + "</ul>")
    else:
        parts.append('<p class="muted">No warnings.</p>')
    if gaps:
        rows = [[g.get("round"), g.get("name"), g.get("reason")]
                for g in gaps]
        parts.append("<h3>Gaps</h3>")
        parts.append(data_table(["Round", "Benchmark", "Reason"], rows))
    return "\n".join(parts)


# --- Paired comparisons ----------------------------------------------------


def method_jitter(block: dict) -> float:
    round_medians = block.get("per_round_median_ns") or {}
    vals = [float(v) for v in round_medians.values()
            if isinstance(v, (int, float)) and math.isfinite(v) and v > 0]
    if len(vals) >= 2:
        med = statistics.median(vals)
        mad = statistics.median([abs(x - med) for x in vals])
        return (1.4826 * mad / med) if med > 0 else 0.0
    summary = block.get("time_ns") or {}
    med = summary.get("median")
    mad = summary.get("mad")
    if isinstance(med, (int, float)) and isinstance(mad, (int, float)) and med > 0:
        return 1.4826 * float(mad) / float(med)
    return 0.0


def wilcoxon_p_value(row_block: dict, col_block: dict) -> float | None:
    if _scipy_wilcoxon is None:
        return None
    row_rounds = row_block.get("per_round_median_ns") or {}
    col_rounds = col_block.get("per_round_median_ns") or {}
    common = sorted(set(row_rounds) & set(col_rounds))
    if len(common) < 6:
        return None
    diffs = []
    for k in common:
        rv, cv = row_rounds[k], col_rounds[k]
        if (isinstance(rv, (int, float)) and isinstance(cv, (int, float))
                and math.isfinite(rv) and math.isfinite(cv)):
            diffs.append(float(rv) - float(cv))
    if len(diffs) < 6 or all(d == 0.0 for d in diffs):
        return None
    try:
        res = _scipy_wilcoxon(diffs, alternative="two-sided",
                              zero_method="wilcox")
        p = float(res.pvalue)
        return p if math.isfinite(p) else None
    except ValueError:
        return None


def paired_comparison(row_block: dict, col_block: dict,
                      min_delta: float = 0.02,
                      alpha: float = 0.05) -> tuple[str, float, float, float | None]:
    row_med = (row_block.get("time_ns") or {}).get("median")
    col_med = (col_block.get("time_ns") or {}).get("median")
    if not (isinstance(row_med, (int, float)) and isinstance(col_med, (int, float))
            and row_med > 0 and col_med > 0):
        return "TIE", 0.0, min_delta, None
    ratio = float(col_med) / float(row_med)
    diff = ratio - 1.0
    delta = max(1.5 * max(method_jitter(row_block), method_jitter(col_block)),
                min_delta)
    p_val = wilcoxon_p_value(row_block, col_block)
    sig = (p_val is None) or (p_val < alpha)
    if diff > delta and sig:
        verdict = "WIN"
    elif diff < -delta and sig:
        verdict = "LOSS"
    else:
        verdict = "TIE"
    return verdict, diff * 100.0, delta, p_val


def find_baseline_impl(impls: list[str]) -> str | None:
    for candidate in ("Memcpy", "stdmemset", "baseline", "Baseline"):
        if candidate in impls:
            return candidate
    for name in impls:
        if "baseline" in name.lower() or "memcpy" in name.lower():
            return name
    return impls[0] if impls else None


def paired_comparisons_section(stats: dict) -> str:
    by_workload: dict[str, dict[tuple, dict[str, dict]]] = {}
    impls_by_wl: dict[str, set[str]] = {}
    for name, entry in stats.get("benchmarks", {}).items():
        meta = entry_meta(name, entry)
        metrics = entry.get("metrics") or {}
        block = metrics.get("cpu") or metrics.get("real") or {}
        if not (block.get("time_ns") or {}).get("median"):
            continue
        param_key = tuple(sorted(
            (k, v) for k, v in meta["params"].items()
        ))
        wl = meta["workload"]
        impls_by_wl.setdefault(wl, set()).add(meta["impl"])
        by_workload.setdefault(wl, {}).setdefault(
            param_key, {})[meta["impl"]] = block

    if not by_workload:
        return '<p class="muted">No benchmarks available for comparison.</p>'

    blocks = []
    for wl in sorted(by_workload):
        groups = by_workload[wl]
        baseline = find_baseline_impl(sorted(impls_by_wl.get(wl, set())))
        if baseline is None:
            continue
        eligible = [
            (pkey, impl_map) for pkey, impl_map in sorted(
                groups.items(),
                key=lambda kv: tuple(_sort_key(v) for _, v in kv[0]))
            if baseline in impl_map and len(impl_map) >= 2
        ]
        if not eligible:
            continue
        others = sorted({
            m for _, impl_map in eligible for m in impl_map if m != baseline
        })
        blocks.append(
            f"<h3>{esc(wl)} — speedup vs <strong>{esc(baseline)}</strong></h3>"
            '<p class="muted"><code>Δ = max(1.5 × 1.4826 × MAD / median, 2.0%)</code> '
            'from per-round CPU medians. <strong>WIN</strong> = faster by &gt; Δ; '
            '<strong>LOSS</strong> = slower by &gt; Δ; '
            '<strong>TIE</strong> = within ±Δ.</p>'
        )
        head_cells = (f"<th>Parameters</th><th>{esc(baseline)} (ns)</th>"
                      + "".join(f"<th>{esc(m)}</th>" for m in others))
        rows_html = []
        for pkey, impl_map in eligible:
            param_label = ", ".join(f"{k}={v}" for k, v in pkey) or "default"
            base_block = impl_map[baseline]
            base_med = base_block["time_ns"]["median"]
            cells = [f"<td>{esc(param_label)}</td>", f"<td>{fmt(base_med)}</td>"]
            for m in others:
                if m not in impl_map:
                    cells.append('<td class="cmp-diag">—</td>')
                    continue
                verdict, pct, delta, p_val = paired_comparison(
                    impl_map[m], base_block)
                cls = {"WIN": "cmp-win", "TIE": "cmp-tie",
                       "LOSS": "cmp-loss"}[verdict]
                cand_med = impl_map[m]["time_ns"]["median"]
                p_str = f"p={p_val:.3g}" if p_val is not None else "p=n/a"
                tip = (f"Δ={delta * 100:.1f}%, {p_str}, "
                       f"{m}={fmt(cand_med)} ns, "
                       f"{baseline}={fmt(base_med)} ns")
                p_badge = (f' <span class="muted">({p_str})</span>'
                           if p_val is not None else "")
                cells.append(
                    f'<td class="{cls}" title="{esc(tip)}">'
                    f"{verdict} {pct:+.1f}%{p_badge}</td>")
            rows_html.append("<tr>" + "".join(cells) + "</tr>")
        blocks.append(
            f'<div class="table-wrap"><table class="data cmp-matrix">'
            f"<thead><tr>{head_cells}</tr></thead>"
            f"<tbody>{''.join(rows_html)}</tbody></table></div>")

    return "\n".join(blocks) or (
        '<p class="muted">Need a baseline and at least one other '
        "implementation per parameter point for comparisons.</p>")


# --- CSS & JS --------------------------------------------------------------


CSS = """
:root { color-scheme: light; }
* { box-sizing: border-box; }
body { margin: 0; padding: 24px 32px 64px; font: 14px/1.5 system-ui,
       -apple-system, "Segoe UI", sans-serif; color: #172033;
       background: #f6f7f9; }
header { margin-bottom: 18px; }
h1 { margin: 0 0 4px; font-size: 28px; }
h2 { margin: 0 0 12px; font-size: 21px; border-bottom: 2px solid #d9dee7;
     padding-bottom: 6px; }
h3 { margin: 22px 0 8px; font-size: 16px; }
a { color: #0b5cad; text-decoration: none; }
a:hover { text-decoration: underline; }
.muted { color: #5d6b82; }
section { background: #fff; border: 1px solid #dfe4ec; border-radius: 10px;
          padding: 18px 22px; margin: 18px 0; box-shadow: 0 1px 2px
          rgba(16, 24, 40, .04); }
nav { display: flex; flex-wrap: wrap; gap: 8px 18px; margin: 10px 0 0; }
nav a { font-weight: 600; }
.table-wrap { overflow-x: auto; margin: 10px 0 20px; }
table { border-collapse: collapse; width: 100%; background: #fff; }
table.kv { max-width: 980px; }
table.kv th { width: 220px; text-align: left; vertical-align: top; }
th, td { border: 1px solid #dce2ea; padding: 6px 9px; text-align: left;
         vertical-align: top; }
table.data th { background: #eef2f7; position: sticky; top: 0; }
table.data tbody tr:nth-child(even) { background: #fafbfd; }
table.kv th { background: #f4f6f9; }
pre { margin: 0; white-space: pre-wrap; font-size: 12px; }
ul { margin: 8px 0; padding-left: 22px; }
table.cmp-matrix td, table.cmp-matrix th { text-align: center; font-size: 13px; }
td.cmp-win { background: #e8f5e9; color: #1b5e20; font-weight: 600; }
td.cmp-tie { background: #f4f6f9; color: #5d6b82; }
td.cmp-loss { background: #ffebee; color: #b71c1c; font-weight: 600; }
td.cmp-diag { background: #eef2f7; color: #8c98ab; }

.viewer { display: flex; gap: 18px; align-items: flex-start; margin-top: 10px; }
aside.controls { width: 196px; flex: 0 0 196px; display: flex;
                 flex-direction: column; gap: 14px; }
fieldset.switch-group { border: 1px solid #dce2ea; border-radius: 8px;
                        padding: 8px; margin: 0; background: #fafbfd; }
fieldset.switch-group legend { font-size: 11px; font-weight: 700;
                               text-transform: uppercase; letter-spacing: .04em;
                               color: #41506a; padding: 0 4px; }
.switch-list { display: flex; flex-direction: column; gap: 4px; margin-top: 2px; }
label.switch-opt { display: block; cursor: pointer; position: relative; }
label.switch-opt input { position: absolute; opacity: 0; pointer-events: none; }
label.switch-opt span { display: block; padding: 5px 10px; border-radius: 6px;
                        border: 1px solid transparent; font-size: 13px;
                        color: #24324a; background: transparent;
                        transition: background .12s, color .12s, border-color .12s; }
label.switch-opt:hover span { background: #e9eef6; }
label.switch-opt input:checked + span { background: #0b5cad; color: #fff;
                                        font-weight: 600; }
label.switch-opt input:focus-visible + span { outline: 2px solid #0b5cad;
                                              outline-offset: 2px; }
.fixed-params { font-size: 12px; color: #5d6b82; padding: 6px 8px;
                border: 1px dashed #dce2ea; border-radius: 8px; }
.viewer-main { flex: 1 1 auto; min-width: 0; }
#plotly-chart { width: 100%; height: 560px; border: 1px solid #dce2ea;
                border-radius: 8px; background: #fff; }
.chart-meta { margin: 6px 0 0; font-size: 12px; color: #5d6b82; }
@media (max-width: 820px) {
  .viewer { flex-direction: column; }
  aside.controls { width: 100%; flex: none; flex-direction: row; flex-wrap: wrap; }
  fieldset.switch-group { min-width: 140px; flex: 1 1 140px; }
}
"""

VIEWER_JS = r"""
(function () {
  "use strict";
  const DATA = JSON.parse(document.getElementById("report-data").textContent);
  const PALETTE = [
    "#1f77b4", "#ff7f0e", "#2ca02c", "#d62728", "#9467bd", "#8c564b",
    "#e377c2", "#7f7f7f", "#bcbd22", "#17becf", "#3366cc", "#dc3912",
    "#109618", "#990099", "#0099c6", "#dd4477"
  ];
  const SIZE_PARAMS = new Set(["payload", "size", "bytes", "len", "length", "buffer_size"]);
  const VIEW_OPTIONS = [
    { value: "mean_std", label: "mean ± std" },
    { value: "median_percentiles", label: "median + percentiles" }
  ];

  const controlsEl = document.getElementById("viewer-controls");
  const chartEl = document.getElementById("plotly-chart");
  const metaEl = document.getElementById("chart-meta");
  const tableEl = document.getElementById("plot-table");

  if (!DATA.records.length) {
    chartEl.innerHTML = '<p class="muted" style="padding:16px">No benchmarks in stats.json.</p>';
    return;
  }

  function sortValues(vals) {
    const allNum = vals.every(v => typeof v === "number" && Number.isFinite(v));
    if (allNum) return vals.slice().sort((a, b) => a - b);
    return vals.slice().sort((a, b) => String(a).localeCompare(String(b)));
  }

  function fmtNum(v) {
    if (v === null || v === undefined) return "—";
    if (typeof v === "number") {
      if (!Number.isFinite(v)) return String(v);
      const a = Math.abs(v);
      if (Number.isInteger(v)) return v.toLocaleString();
      if (a >= 1000) return v.toLocaleString(undefined, { maximumFractionDigits: 2 });
      if (a >= 1) return v.toFixed(3);
      if (a === 0) return "0";
      return v.toPrecision(4);
    }
    return String(v);
  }

  function fmtBytes(n) {
    if (n >= 1048576) return Math.round(n / 1048576) + " MB";
    if (n >= 1024) return Math.round(n / 1024) + " KB";
    return n + " B";
  }

  function escHtml(s) {
    return String(s).replace(/&/g, "&amp;").replace(/</g, "&lt;")
                    .replace(/>/g, "&gt;").replace(/"/g, "&quot;");
  }

  function workloadInfo(wl) {
    const recs = DATA.records.filter(r => r.workload === wl);
    const paramKeys = [];
    const paramVals = new Map();
    const metricsSet = new Set();
    const quantitiesSet = new Set();
    const implsSet = new Set();

    for (const r of recs) {
      implsSet.add(r.impl);
      for (const [k, v] of Object.entries(r.params || {})) {
        if (!paramVals.has(k)) {
          paramKeys.push(k);
          paramVals.set(k, new Map());
        }
        paramVals.get(k).set(String(v), v);
      }
      for (const [m, block] of Object.entries(r.metrics || {})) {
        metricsSet.add(m);
        for (const [q, val] of Object.entries(block || {})) {
          if (val && typeof val === "object" && val.n !== undefined) {
            quantitiesSet.add(q);
          }
        }
      }
    }

    const params = {};
    for (const k of paramKeys) {
      params[k] = sortValues(Array.from(paramVals.get(k).values()));
    }
    const impls = Array.from(implsSet).sort();
    const colorMap = {};
    impls.forEach((im, i) => { colorMap[im] = PALETTE[i % PALETTE.length]; });

    return {
      records: recs,
      paramKeys,
      params,
      metrics: Array.from(metricsSet).sort(),
      quantities: Array.from(quantitiesSet).sort((a, b) => {
        if (a === "throughput_gbps") return -1;
        if (b === "throughput_gbps") return 1;
        return a.localeCompare(b);
      }),
      impls,
      colorMap
    };
  }

  function defaultXParam(info) {
    const cands = info.paramKeys.filter(k => info.params[k].length > 1);
    if (!cands.length) return info.paramKeys[0] || null;
    if (cands.includes("payload")) return "payload";
    if (cands.includes("size")) return "size";
    let best = cands[0];
    let bestCount = -1;
    for (const k of cands) {
      const vals = info.params[k];
      const allNum = vals.every(v => typeof v === "number");
      const score = vals.length + (allNum ? 0.5 : 0);
      if (score > bestCount) { best = k; bestCount = score; }
    }
    return best;
  }

  const state = {
    workload: DATA.workloads[0],
    xParam: null,
    selected: {},
    quantity: null,
    metric: null,
    view: "mean_std"
  };

  function ensureValidState(info) {
    const xCands = info.paramKeys.filter(k => info.params[k].length > 1);
    if (!state.xParam || !xCands.includes(state.xParam)) {
      state.xParam = defaultXParam(info);
    }
    for (const k of info.paramKeys) {
      const vals = info.params[k];
      const cur = state.selected[k];
      if (cur === undefined || !vals.some(v => String(v) === String(cur))) {
        state.selected[k] = vals[0];
      }
    }
    if (!state.metric || !info.metrics.includes(state.metric)) {
      state.metric = info.metrics[0] || null;
    }
    if (!state.quantity || !info.quantities.includes(state.quantity)) {
      state.quantity = info.quantities[0] || null;
    }
  }

  function renderSwitchGroup(legend, name, options, currentValue, onChange) {
    const fs = document.createElement("fieldset");
    fs.className = "switch-group";
    const lg = document.createElement("legend");
    lg.textContent = legend;
    fs.appendChild(lg);
    const list = document.createElement("div");
    list.className = "switch-list";
    for (const opt of options) {
      const lbl = document.createElement("label");
      lbl.className = "switch-opt";
      const input = document.createElement("input");
      input.type = "radio";
      input.name = name;
      input.value = String(opt.value);
      input.checked = String(opt.value) === String(currentValue);
      input.addEventListener("change", () => {
        if (input.checked) onChange(opt.value);
      });
      const span = document.createElement("span");
      span.textContent = opt.label;
      lbl.appendChild(input);
      lbl.appendChild(span);
      list.appendChild(lbl);
    }
    fs.appendChild(list);
    return fs;
  }

  function renderControls(info) {
    controlsEl.innerHTML = "";
    if (DATA.workloads.length > 1) {
      controlsEl.appendChild(renderSwitchGroup(
        "Workload", "ctrl-workload",
        DATA.workloads.map(w => ({ value: w, label: w })),
        state.workload,
        val => { state.workload = val; state.xParam = null; state.selected = {}; update(); }
      ));
    }

    const xCands = info.paramKeys.filter(k => info.params[k].length > 1);
    if (xCands.length > 1) {
      controlsEl.appendChild(renderSwitchGroup(
        "X-axis", "ctrl-xaxis",
        xCands.map(k => ({ value: k, label: k })),
        state.xParam,
        val => { state.xParam = val; update(); }
      ));
    }

    for (const k of info.paramKeys) {
      if (k === state.xParam) continue;
      if (info.params[k].length <= 1) continue;
      controlsEl.appendChild(renderSwitchGroup(
        k, "ctrl-param-" + k,
        info.params[k].map(v => ({ value: v, label: String(v) })),
        state.selected[k],
        val => { state.selected[k] = val; update(); }
      ));
    }

    if (info.quantities.length > 1) {
      controlsEl.appendChild(renderSwitchGroup(
        "Quantity", "ctrl-quantity",
        info.quantities.map(q => ({
          value: q,
          label: DATA.quantityLabels[q] || q
        })),
        state.quantity,
        val => { state.quantity = val; update(); }
      ));
    }

    if (info.metrics.length > 1) {
      controlsEl.appendChild(renderSwitchGroup(
        "Metric", "ctrl-metric",
        info.metrics.map(m => ({
          value: m,
          label: DATA.metricLabels[m] || m
        })),
        state.metric,
        val => { state.metric = val; update(); }
      ));
    }

    controlsEl.appendChild(renderSwitchGroup(
      "View", "ctrl-view",
      VIEW_OPTIONS,
      state.view,
      val => { state.view = val; update(); }
    ));

    const fixed = info.paramKeys.filter(k => info.params[k].length === 1);
    if (fixed.length) {
      const box = document.createElement("div");
      box.className = "fixed-params";
      box.innerHTML = "<strong>Fixed</strong><br>" + fixed
        .map(k => escHtml(k) + " = " + escHtml(info.params[k][0]))
        .join("<br>");
      controlsEl.appendChild(box);
    }
  }

  function filteredRecords(info) {
    return info.records.filter(r => {
      for (const k of info.paramKeys) {
        if (k === state.xParam) continue;
        if (String(r.params[k]) !== String(state.selected[k])) return false;
      }
      return true;
    });
  }

  function percentileKeys(summaries) {
    const keys = new Set();
    for (const s of summaries) {
      for (const k of Object.keys(s || {})) {
        if (/^p\d+(?:\.\d+)?$/.test(k)) keys.add(k);
      }
    }
    return Array.from(keys).sort((a, b) => parseFloat(a.slice(1)) - parseFloat(b.slice(1)));
  }

  function isLogAxis(vals) {
    if (vals.length < 2) return false;
    if (!vals.every(v => typeof v === "number" && v > 0)) return false;
    const min = Math.min(...vals);
    const max = Math.max(...vals);
    return max / min >= 8;
  }

  function renderChart(info, rows) {
    const q = state.quantity;
    const m = state.metric;
    const xParam = state.xParam;
    const qLabel = DATA.quantityLabels[q] || q;
    const qUnit = DATA.quantityUnits[q] || "";
    const mLabel = DATA.metricLabels[m] || m;
    const yTitle = qUnit ? `${qLabel} (${qUnit})` : qLabel;
    const yLog = q === "time_ns";

    const byImpl = new Map();
    const allX = [];
    for (const r of rows) {
      const block = (r.metrics || {})[m] || {};
      const summary = block[q];
      if (!summary) continue;
      const xVal = xParam ? r.params[xParam] : "default";
      allX.push(xVal);
      if (!byImpl.has(r.impl)) byImpl.set(r.impl, []);
      byImpl.get(r.impl).push({ x: xVal, s: summary });
    }

    const uniqueX = sortValues(Array.from(new Set(allX.map(String))).map(s => {
      const match = allX.find(v => String(v) === s);
      return match;
    }));
    const xLog = isLogAxis(uniqueX);

    const traces = [];
    for (const impl of info.impls) {
      const pts = byImpl.get(impl);
      if (!pts || !pts.length) continue;
      pts.sort((a, b) => {
        if (typeof a.x === "number" && typeof b.x === "number") return a.x - b.x;
        return String(a.x).localeCompare(String(b.x));
      });
      const color = info.colorMap[impl];
      const xs = pts.map(p => p.x);

      if (state.view === "mean_std") {
        const means = pts.map(p => p.s.mean);
        const upper = pts.map(p => p.s.std || 0);
        const lower = pts.map((p, i) => {
          const std = p.s.std || 0;
          const mean = means[i];
          if (mean === null || mean === undefined) return 0;
          const maxLower = yLog ? mean * (1 - 1e-6) : mean;
          return Math.max(0, Math.min(std, maxLower));
        });
        traces.push({
          type: "scatter",
          mode: "lines+markers",
          name: impl,
          x: xs,
          y: means,
          line: { color, width: 2 },
          marker: { color, size: 6 },
          error_y: {
            type: "data",
            symmetric: false,
            array: upper,
            arrayminus: lower,
            color,
            thickness: 1.5,
            width: 4
          },
          hovertemplate: `${impl} mean: %{y:.4g}<extra></extra>`
        });
      } else {
        const pkeys = percentileKeys(pts.map(p => p.s));
        const wx = [], wy = [];
        for (const p of pts) {
          const lo = p.s.min !== undefined ? p.s.min : (pkeys.length ? p.s[pkeys[0]] : null);
          const hi = p.s.max !== undefined ? p.s.max : (pkeys.length ? p.s[pkeys[pkeys.length - 1]] : null);
          if (lo !== null && lo !== undefined && hi !== null && hi !== undefined) {
            wx.push(p.x, p.x, null);
            wy.push(lo, hi, null);
          }
        }
        if (wx.length) {
          traces.push({
            type: "scatter",
            mode: "lines",
            x: wx,
            y: wy,
            line: { color, width: 1.3 },
            opacity: 0.65,
            hoverinfo: "skip",
            showlegend: false
          });
        }
        for (const pk of pkeys) {
          const level = parseFloat(pk.slice(1));
          if (Math.abs(level - 50) < 1e-9) continue;
          const tx = [], ty = [];
          for (const p of pts) {
            if (p.s[pk] !== null && p.s[pk] !== undefined) {
              tx.push(p.x);
              ty.push(p.s[pk]);
            }
          }
          if (tx.length) {
            traces.push({
              type: "scatter",
              mode: "markers",
              x: tx,
              y: ty,
              marker: { symbol: "line-ew", size: 11, color, line: { width: 1.5, color } },
              opacity: 0.85,
              hovertemplate: `${impl} ${pk}: %{y:.4g}<extra></extra>`,
              showlegend: false
            });
          }
        }
        traces.push({
          type: "scatter",
          mode: "lines+markers",
          name: impl,
          x: xs,
          y: pts.map(p => p.s.median),
          line: { color, width: 2 },
          marker: { color, size: 6 },
          hovertemplate: `${impl} median: %{y:.4g}<extra></extra>`
        });
      }
    }

    const shapes = [];
    const annotations = [];
    if (xParam && SIZE_PARAMS.has(xParam) && DATA.caches.length) {
      const seen = new Set();
      for (const c of DATA.caches) {
        if ((c.type === "Data" || c.type === "Unified") && !seen.has(c.level)) {
          seen.add(c.level);
          shapes.push({
            type: "line",
            x0: c.size, x1: c.size, y0: 0, y1: 1, yref: "paper",
            line: { color: "#444", width: 1.3, dash: "dash" }
          });
          annotations.push({
            x: xLog ? Math.log10(c.size) : c.size,
            y: 1, yref: "paper", yanchor: "top", xanchor: "left",
            text: `<b>L${c.level} (${fmtBytes(c.size)})</b>`,
            showarrow: false,
            bgcolor: "rgba(255,255,255,0.92)",
            bordercolor: "#444", borderwidth: 1, borderpad: 3,
            font: { size: 11, color: "#111" }
          });
        }
      }
    }

    const sliceParts = info.paramKeys
      .filter(k => k !== xParam)
      .map(k => `${k}=${state.selected[k]}`);
    const titleSuffix = sliceParts.length ? ` (${sliceParts.join(", ")})` : "";
    const viewLabel = state.view === "mean_std" ? "mean ± std" : "median + percentiles";
    const layout = {
      title: `${state.workload}: ${qLabel} vs ${xParam || "point"}${titleSuffix} — ${viewLabel} [${mLabel}]`,
      xaxis: { title: xParam || "Point", type: xLog ? "log" : "linear" },
      yaxis: { title: yTitle, type: yLog ? "log" : "linear" },
      template: "plotly_white",
      margin: { l: 70, r: 30, t: 60, b: 60 },
      shapes,
      annotations
    };

    if (window.Plotly) {
      window.Plotly.react(chartEl, traces, layout, { responsive: true });
    } else {
      chartEl.innerHTML = '<p class="muted" style="padding:16px">Plotly failed to load from CDN.</p>';
    }
    metaEl.textContent = sliceParts.length
      ? `Slice: ${state.workload} · ${sliceParts.join(" · ")} · ${rows.length} points`
      : `Slice: ${state.workload} · ${rows.length} points`;
  }

  function renderTable(info, rows) {
    const q = state.quantity;
    const m = state.metric;
    const xParam = state.xParam;
    const items = [];
    for (const r of rows) {
      const block = (r.metrics || {})[m] || {};
      const s = block[q];
      if (!s) continue;
      items.push({ r, block, s });
    }
    items.sort((a, b) => {
      const ci = a.r.impl.localeCompare(b.r.impl);
      if (ci !== 0) return ci;
      const ax = xParam ? a.r.params[xParam] : "";
      const bx = xParam ? b.r.params[xParam] : "";
      if (typeof ax === "number" && typeof bx === "number") return ax - bx;
      return String(ax).localeCompare(String(bx));
    });
    if (!items.length) {
      tableEl.innerHTML = '<p class="muted">No matching rows.</p>';
      return;
    }
    const pkeys = percentileKeys(items.map(it => it.s));
    const headers = ["Impl", xParam || "Point", "Bytes", "n", "mean", "std", "median", "min", "max", "cv", "CI95", ...pkeys];
    if (q === "time_ns") headers.push("σ within", "σ between");

    const bodyRows = items.map(({ r, block, s }) => {
      const ci = s.ci95_mean;
      const cells = [
        r.impl,
        xParam ? r.params[xParam] : "—",
        r.bytes,
        s.n,
        s.mean,
        s.std,
        s.median,
        s.min,
        s.max,
        s.cv,
        ci ? `${fmtNum(ci[0])} … ${fmtNum(ci[1])}` : "—",
        ...pkeys.map(k => s[k])
      ];
      if (q === "time_ns") cells.push(block.sigma_within_ns, block.sigma_between_ns);
      return "<tr>" + cells.map(c => `<td>${escHtml(fmtNum(c))}</td>`).join("") + "</tr>";
    }).join("");

    const unit = DATA.quantityUnits[q] || "";
    tableEl.innerHTML =
      `<p class="muted">${unit ? "Values in " + escHtml(unit) + ". " : ""}${items.length} rows.</p>` +
      `<div class="table-wrap"><table class="data"><thead><tr>` +
      headers.map(h => `<th>${escHtml(h)}</th>`).join("") +
      `</tr></thead><tbody>${bodyRows}</tbody></table></div>`;
  }

  function update() {
    const info = workloadInfo(state.workload);
    ensureValidState(info);
    renderControls(info);
    const rows = filteredRecords(info);
    renderChart(info, rows);
    renderTable(info, rows);
  }

  update();
})();
"""


def build_report(stats: dict, meta: dict | None, output: Path, title: str,
                 stats_path: Path | None = None,
                 meta_path: Path | None = None) -> None:
    generated = datetime.now(timezone.utc).isoformat(timespec="seconds")
    payload = build_viewer_payload(stats)
    sources = {
        "stats.json": str(stats_path) if stats_path else stats.get("experiment"),
        "meta.json": str(meta_path) if meta_path else "not supplied",
        "generated_at": generated,
    }
    document = f"""<!doctype html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{esc(title)}</title>
<style>{CSS}</style>
<script src="{PLOTLY_CDN_URL}"></script>
</head>
<body>
<header>
  <h1>{esc(title)}</h1>
  <p class="muted">Generated {esc(generated)} from {esc(stats.get('experiment') or 'benchmark')} statistics.</p>
  <nav>
    <a href="#overview">Overview</a>
    <a href="#plots">Interactive Explorer</a>
    <a href="#comparisons">Comparisons</a>
    <a href="#workloads">Workloads</a>
    <a href="#system">System</a>
    <a href="#warnings">Warnings</a>
  </nav>
</header>

<section id="overview">
  <h2>Overview</h2>
  {kv_table(sources)}
</section>

<section id="plots">
  <h2>Interactive explorer</h2>
  <div class="viewer">
    <aside class="controls" id="viewer-controls" aria-label="Plot controls"></aside>
    <div class="viewer-main">
      <div id="plotly-chart"></div>
      <p class="chart-meta" id="chart-meta"></p>
    </div>
  </div>
  <h3>Data table</h3>
  <div id="plot-table"></div>
</section>

<section id="comparisons">
  <h2>Paired comparisons (MAD-jitter Δ)</h2>
  {paired_comparisons_section(stats)}
</section>

<section id="workloads">
  <h2>Workloads and measurements</h2>
  {workloads_section(stats)}
</section>

<section id="system">
  <h2>System and environment</h2>
  {system_section(meta, stats)}
</section>

<section id="warnings">
  <h2>Warnings and gaps</h2>
  {warnings_section(stats)}
</section>

<script type="application/json" id="report-data">{json_for_script_tag(payload)}</script>
<script>{VIEWER_JS}</script>
</body>
</html>
"""
    output.parent.mkdir(parents=True, exist_ok=True)
    output.write_text(document, encoding="utf-8")


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("stats", help="path to stats.json")
    parser.add_argument("--meta", help="path to meta.json")
    parser.add_argument("-o", "--output",
                        help="output HTML (default: <stats_dir>/<name>_report.html)")
    parser.add_argument("--title", help="report title")
    args = parser.parse_args(argv)

    stats_path = Path(args.stats)
    if not stats_path.exists():
        print(f"stats not found: {stats_path}", file=sys.stderr)
        return 2

    stats = read_json(stats_path)
    if "schema" not in stats or not isinstance(stats.get("benchmarks"), dict):
        print("input is not a memcopy-bench stats.json", file=sys.stderr)
        return 2

    name = stats.get("experiment") or stats_path.parent.name
    safe_name = re.sub(r"[^A-Za-z0-9._-]+", "_", str(name)).strip("_")
    output = Path(args.output) if args.output else (
        stats_path.parent / f"{safe_name or 'report'}_report.html")
    meta = None
    meta_path = Path(args.meta) if args.meta else None
    if meta_path:
        if meta_path.exists():
            meta = read_json(meta_path)
        else:
            print(f"warning: meta not found: {meta_path}", file=sys.stderr)

    title = args.title or f"{name} benchmark report"
    try:
        build_report(stats, meta, output, title,
                     stats_path=stats_path, meta_path=meta_path)
    except ValueError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2
    print(f"[ok] report: {output}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
