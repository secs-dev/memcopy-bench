#!/usr/bin/env python3
"""Unit tests for cold-cache configuration and perf stat integration."""
import json
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import run_experiment as rx  # noqa: E402


def config(**overrides):
    cfg = {**rx.DEFAULT_CONFIG, "name": "cache", "scenarios": ["Memcpy"]}
    cfg["env"] = {**rx.DEFAULT_CONFIG["env"]}
    cfg["cache"] = {**rx.DEFAULT_CONFIG["cache"], **overrides}
    return cfg


class CacheConfigTests(unittest.TestCase):
    def test_defaults_are_hot_and_valid(self):
        cfg = rx.apply_overrides({**rx.DEFAULT_CONFIG, "name": "x",
                                  "scenarios": ["Memcpy"]}, None)
        self.assertEqual(rx.cache_mode(cfg), "hot")
        self.assertEqual(rx.validate_config(cfg), [])

    def test_cold_mode_is_valid(self):
        cfg = config(mode="cold", buffer_bytes=1024, l3_multiplier=2,
                     stride_bytes=128, perf_stat=True)
        self.assertEqual(rx.validate_config(cfg), [])

    def test_invalid_values_are_rejected(self):
        for overrides in (
                {"mode": "warm"},
                {"buffer_bytes": 0},
                {"buffer_bytes": "big"},
                {"l3_multiplier": 0},
                {"stride_bytes": -1},
                {"perf_stat": "yes"},
        ):
            with self.subTest(overrides=overrides):
                self.assertTrue(rx.validate_config(config(**overrides)))

    def test_cache_env_selects_mode_and_overrides(self):
        cfg = config(mode="cold", buffer_bytes=4096, l3_multiplier=3,
                     stride_bytes=256)
        self.assertEqual(rx.cache_env(cfg), {
            "MEMCOPY_CACHE_MODE": "cold",
            "MEMCOPY_CACHE_BUFFER_BYTES": "4096",
            "MEMCOPY_CACHE_L3_MULTIPLIER": "3",
            "MEMCOPY_CACHE_STRIDE_BYTES": "256",
        })

    def test_names_and_filter_include_cold_suffix(self):
        cfg = config(mode="cold")
        cfg.update({"header_sizes": [16], "payload_sizes": [64]})
        available = {("Memcpy", 16, 64), ("Small", 16, 64)}
        self.assertEqual(
            rx.enumerate_benchmarks(cfg, available),
            ["BM_PacketScenario/Memcpy/h16/p64/cold"])
        import re
        self.assertTrue(re.match(
            rx.build_filter(cfg), "BM_PacketScenario/Memcpy/h16/p64/cold"))
        self.assertFalse(re.match(
            rx.build_filter(cfg), "BM_PacketScenario/Memcpy/h16/p64"))


class PerfParsingTests(unittest.TestCase):
    def test_reads_json_lines_and_normalizes_event_names(self):
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "perf.json"
            path.write_text("\n".join([
                json.dumps({"event": "cache-misses",
                            "counter-value": "1,200",
                            "pcnt-running": "100.00"}),
                json.dumps({"event": "LLC-loads:u",
                            "counter-value": "34.0",
                            "pcnt-running": "80.0"}),
                "not json",
            ]), encoding="utf-8")
            parsed = rx.read_perf_stat(path)
        self.assertEqual(parsed["source"], "perf_stat")
        self.assertEqual(parsed["events"]["cache-misses"], 1200.0)
        self.assertEqual(parsed["events"]["LLC-loads"], 34.0)
        self.assertEqual(parsed["running_pct"]["cache-misses"], 100.0)

    def test_missing_or_empty_files(self):
        self.assertIsNone(rx.read_perf_stat(None))
        with tempfile.TemporaryDirectory() as tmp:
            path = Path(tmp) / "perf.json"
            path.write_text("", encoding="utf-8")
            parsed = rx.read_perf_stat(path)
        self.assertIn("error", parsed)

    def test_perf_command_wraps_benchmark(self):
        cmd = rx.perf_command("perf", ["bench", "--flag"], "/tmp/out")
        self.assertEqual(cmd[:2], ["perf", "stat"])
        self.assertIn("-j", cmd)
        self.assertEqual(cmd[-3:], ["--", "bench", "--flag"])


if __name__ == "__main__":
    unittest.main()
