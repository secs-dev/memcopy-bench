#!/usr/bin/env python3
"""Unit tests for tools/build_report.py (stdlib unittest)."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import build_report as br  # noqa: E402


def summary(median=2.0, n=3):
    return {
        "n": n,
        "mean": median * 1.01,
        "median": median,
        "std": median * 0.05,
        "mad": median * 0.02,
        "min": median * 0.9,
        "max": median * 1.1,
        "cv": 0.05,
        "ci95_mean": [median * 0.95, median * 1.05],
        "p05": median * 0.9,
        "p25": median * 0.97,
        "p75": median * 1.03,
        "p95": median * 1.1,
    }


def stats_fixture():
    return {
        "schema": "memcopy-bench/stats/v1",
        "experiment": "demo",
        "config": {
            "runs": 1, "warmup_runs": 0, "repetitions": 3,
            "isolation": "batch", "seed": 0,
            "stats": {"percentiles": [5, 25, 50, 75, 95]},
        },
        "totals": {
            "observations": 6, "warmup_observations": 0,
            "benchmarks": 2, "failed_launches": 0,
        },
        "environment": {
            "rounds": {"0": {
                "num_cpus": 8, "mhz_per_cpu": 4200,
                "cpu_scaling_enabled": False, "load_avg": [0.1, 0.2, 0.3],
            }},
            "caches": [{"level": 1, "type": "Data", "size": 32768,
                        "num_sharing": 2}],
            "num_cpus": 8,
        },
        "benchmarks": {
            "BM_Memset/stdmemset/size=64/align=64/padding=0/value=0": {
                "workload": "Memset",
                "impl": "stdmemset",
                "params": {"size": 64, "align": 64, "padding": 0, "value": 0},
                "bytes": 64,
                "n": 3,
                "metrics": {
                    "cpu": {
                        "time_ns": summary(2.0),
                        "throughput_gbps": summary(32.0),
                        "sigma_within_ns": 0.05,
                        "sigma_between_ns": 0.02,
                        "per_round_median_ns": {str(i): 1.99 + 0.002 * i for i in range(6)},
                    },
                },
                "discarded": [],
            },
            "BM_Memset/byteloop/size=64/align=64/padding=0/value=0": {
                "workload": "Memset",
                "impl": "byteloop",
                "params": {"size": 64, "align": 64, "padding": 0, "value": 0},
                "bytes": 64,
                "n": 3,
                "metrics": {
                    "cpu": {
                        "time_ns": summary(1.5),
                        "throughput_gbps": summary(42.7),
                        "sigma_within_ns": 0.04,
                        "sigma_between_ns": 0.01,
                        "per_round_median_ns": {str(i): 1.49 + 0.002 * i for i in range(6)},
                    },
                },
                "discarded": [],
            },
        },
        "warnings": ["demo warning"],
        "gaps": [],
    }


class BuildReportTest(unittest.TestCase):
    def test_percentile_keys_are_sorted_numerically(self):
        keys = br.percentile_keys([{"p95": 1, "p5": 2, "p25": 3, "name": 4}])
        self.assertEqual(keys, ["p5", "p25", "p95"])

    def test_entry_meta_requires_generic_fields(self):
        meta = br.entry_meta(
            "BM_Memset/stdmemset/size=64",
            {"workload": "Memset", "impl": "stdmemset", "params": {"size": 64}},
        )
        self.assertEqual(meta["workload"], "Memset")
        self.assertEqual(meta["impl"], "stdmemset")
        self.assertEqual(meta["params"], {"size": 64})

        with self.assertRaises(ValueError):
            br.entry_meta("BM_PacketScenario/Memcpy/h8/p64",
                          {"scenario": "Memcpy", "header": 8, "payload": 64})

    def test_end_to_end_report_contains_interactive_viewer_payload(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            stats_path = base / "stats.json"
            meta_path = base / "meta.json"
            output = base / "report.html"

            stats_path.write_text(json.dumps(stats_fixture()), encoding="utf-8")
            meta_path.write_text(json.dumps({
                "experiment": {
                    "name": "demo", "runs": 1,
                    "min_time": "0.05s",
                    "env": {
                        "taskset_cpus": [2],
                        "governor": "performance",
                        "no_turbo": True,
                    },
                },
                "run": {"benchmarks": 2},
                "system": {
                    "platform": "Linux", "machine": "x86_64",
                    "git_sha": "deadbeef",
                },
                "environment": {"applied": {"taskset_cpus": [2]}},
            }), encoding="utf-8")

            code = br.main([
                str(stats_path),
                "--meta", str(meta_path),
                "--output", str(output),
            ])
            self.assertEqual(code, 0)
            report = output.read_text(encoding="utf-8")
            self.assertIn('id="viewer-controls"', report)
            self.assertIn('id="plotly-chart"', report)
            self.assertIn('id="report-data"', report)
            self.assertIn("Plotly.react", report)
            self.assertIn('"workload": "Memset"', report)
            self.assertIn('"impl": "byteloop"', report)
            self.assertIn('"padding": 0', report)
            self.assertNotIn("srcdoc=", report)
            self.assertIn("System and environment", report)
            self.assertIn("Workloads and measurements", report)
            self.assertIn("CPUs 2", report)
            self.assertIn("governor performance", report)
            self.assertIn("turbo disabled", report)
            self.assertIn("demo warning", report)
            self.assertIn("min_time", report)
            self.assertNotIn("deadbeef", report)

    def test_main_rejects_legacy_stats_without_generic_fields(self):
        with tempfile.TemporaryDirectory() as tmp:
            base = Path(tmp)
            stats_path = base / "stats.json"
            output = base / "report.html"
            legacy = stats_fixture()
            legacy["benchmarks"] = {
                "BM_PacketScenario/Memcpy/h8/p64": {
                    "scenario": "Memcpy", "header": 8, "payload": 64,
                    "bytes": 72, "n": 3,
                    "metrics": {"cpu": {"time_ns": summary()}},
                }
            }
            stats_path.write_text(json.dumps(legacy), encoding="utf-8")
            code = br.main([str(stats_path), "--output", str(output)])
            self.assertEqual(code, 2)

    def test_paired_comparisons_matrix_uses_generic_params(self):
        html_out = br.paired_comparisons_section(stats_fixture())
        self.assertIn("Memset — speedup vs <strong>stdmemset</strong>", html_out)
        self.assertIn("align=64, padding=0, size=64, value=0", html_out)
        self.assertIn("WIN +33.3%", html_out)
        self.assertIn("p=0.0312", html_out)
        self.assertNotIn("LOSS -25.0%", html_out)


if __name__ == "__main__":
    unittest.main()
