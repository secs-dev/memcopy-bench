#!/usr/bin/env python3
"""Unit tests for environment topology and niceness support."""
import os
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

import run_experiment as rx  # noqa: E402


def base_config(**env):
    cfg = {
        **rx.DEFAULT_CONFIG,
        "name": "test",
        "workload": "PacketScenario",
        "impls": ["Memcpy"],
    }
    cfg["env"] = {**rx.DEFAULT_CONFIG["env"], **env}
    return cfg


class CpuListTests(unittest.TestCase):
    def test_ranges_and_single_cpus(self):
        self.assertEqual(rx.parse_cpu_list("0-3,6,8-9"),
                         [0, 1, 2, 3, 6, 8, 9])
        self.assertEqual(rx.parse_cpu_list("2"), [2])
        self.assertEqual(rx.parse_cpu_list(""), [])
        self.assertEqual(rx.parse_cpu_list("0-2,bad,4"), [0, 1, 2, 4])

    def test_nice_config_bounds(self):
        self.assertEqual(rx.validate_config(base_config(nice=-5)), [])
        self.assertEqual(rx.validate_config(base_config(nice=19)), [])
        self.assertTrue(rx.validate_config(base_config(nice=20)))
        self.assertTrue(rx.validate_config(base_config(nice=-21)))
        self.assertTrue(rx.validate_config(base_config(nice="high")))


class LinuxTopologyTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        root = Path(self.tmp.name)
        cpu = root / "cpu"
        node = root / "node"
        (cpu / "smt").mkdir(parents=True)
        (node / "node0").mkdir(parents=True)
        (cpu / "online").write_text("0-3\n", encoding="utf-8")
        (cpu / "isolated").write_text("3\n", encoding="utf-8")
        (cpu / "smt" / "control").write_text("on\n", encoding="utf-8")
        (node / "node0" / "cpulist").write_text("0-3\n", encoding="utf-8")
        topology = {
            0: (0, [0, 1]),
            1: (0, [0, 1]),
            2: (1, [2, 3]),
            3: (1, [2, 3]),
        }
        for cpu_id, (core_id, siblings) in topology.items():
            topo = cpu / f"cpu{cpu_id}" / "topology"
            topo.mkdir(parents=True)
            (topo / "core_id").write_text(str(core_id), encoding="utf-8")
            (topo / "physical_package_id").write_text("0", encoding="utf-8")
            (topo / "thread_siblings_list").write_text(
                ",".join(str(s) for s in siblings), encoding="utf-8")
        (root / "cmdline").write_text(
            "BOOT_IMAGE=/vmlinuz isolcpus=3\n", encoding="utf-8")

        self.adapter = rx.LinuxEnvironment()
        self.adapter.CPU_BASE = cpu
        self.adapter.NODE_BASE = node
        self.adapter.PROC_CMDLINE = root / "cmdline"
        self.adapter.CGROUP_V2_CPUSET = root / "missing-v2"
        self.adapter.CGROUP_V1_CPUSET = root / "missing-v1"

    def tearDown(self):
        self.tmp.cleanup()

    def test_topology_reports_smt_siblings_and_isolation(self):
        topo = self.adapter.topology_info([1, 2])
        self.assertEqual(topo["requested_cpus"], [1, 2])
        self.assertEqual(topo["online_cpus"], "0-3")
        self.assertEqual(topo["isolated_cpus"], "3")
        self.assertEqual(topo["smt_control"], "on")
        self.assertEqual(topo["thread_siblings_list"], {"1": "0,1", "2": "2,3"})
        self.assertEqual(topo["core_ids"], {"1": 0, "2": 1})
        self.assertEqual(topo["physical_package_ids"], {"1": 0, "2": 0})
        self.assertTrue(any("CPU1 shares a physical core" in w
                            for w in topo["warnings"]))

    def test_topology_detects_co_located_pinned_cpus(self):
        topo = self.adapter.topology_info([0, 1])
        self.assertNotIn("warnings", topo)

    def test_topology_handles_missing_sysfs(self):
        self.adapter.CPU_BASE = Path(self.tmp.name) / "missing"
        topo = self.adapter.topology_info([0])
        self.assertEqual(topo["requested_cpus"], [0])
        self.assertNotIn("online_cpus", topo)
        self.assertNotIn("thread_siblings_list", topo)


class NiceTests(unittest.TestCase):
    def test_command_wraps_with_nice_when_applied(self):
        adapter = rx.LinuxEnvironment()
        adapter._applied_nice = 5
        self.assertEqual(
            adapter.command("bench", ["--flag"], [2]),
            ["nice", "-n", "5", "taskset", "-c", "2", "bench", "--flag"],
        )

    def test_child_inherits_requested_nice(self):
        if os.name != "posix" or not hasattr(os, "nice"):
            self.skipTest("POSIX niceness is unavailable")
        parent = os.nice(0)
        expected = min(parent + 5, 19)
        with tempfile.TemporaryDirectory() as tmp:
            target = Path(tmp) / "nice.txt"
            code = (
                "import os, pathlib; "
                f"pathlib.Path({str(target)!r}).write_text(str(os.nice(0)))"
            )
            adapter = rx.LinuxEnvironment()
            adapter.apply({"nice": 5})
            cmd = adapter.command(sys.executable, ["-c", code], [])
            adapter.run(cmd, [])
            self.assertEqual(target.read_text(encoding="utf-8"), str(expected))

    def test_nice_is_recorded_in_applied_environment(self):
        if os.name != "posix" or not hasattr(os, "nice"):
            self.skipTest("POSIX niceness is unavailable")
        result = rx.LinuxEnvironment().apply({"nice": 5})
        self.assertEqual(result["applied"]["nice"], "nice 5")
        self.assertNotIn("nice", result["skipped"])

    def test_launch_reports_start_failures(self):
        class FailingAdapter(rx.EnvironmentAdapter):
            def run(self, cmd, cpus, timeout=None):
                raise subprocess.SubprocessError("preexec failed")

        with tempfile.TemporaryDirectory() as tmp:
            out = Path(tmp) / "out.json"
            cfg = base_config(nice=-20)
            ok, reason = rx.launch(FailingAdapter(), "bench", cfg, out, None)
            self.assertFalse(ok)
            self.assertIn("failed to start", reason)


class EnvWarningTests(unittest.TestCase):
    def test_warn_env_issues_prints_plain_when_not_tty(self):
        import io
        buf = io.StringIO()
        env_meta = {
            "skipped": {"governor": "cpupower missing", "no_turbo": "EACCES"},
            "topology": {"warnings": ["CPU2 shares a physical core with CPU8"]},
        }
        rx.warn_env_issues(env_meta, stream=buf)
        out = buf.getvalue()
        self.assertIn("[env] WARNING governor not applied: cpupower missing", out)
        self.assertIn("[env] WARNING no_turbo not applied: EACCES", out)
        self.assertIn("[env] WARNING CPU2 shares a physical core with CPU8", out)
        self.assertNotIn("\033[", out)

    def test_warn_line_uses_yellow_ansi_on_tty_unless_no_color(self):
        import io

        class TtyStringIO(io.StringIO):
            def isatty(self):
                return True

        old_no_color = os.environ.pop("NO_COLOR", None)
        try:
            tty = TtyStringIO()
            rx.warn_line("[env] WARNING test", stream=tty)
            self.assertEqual(tty.getvalue(), "\033[33m[env] WARNING test\033[0m\n")

            os.environ["NO_COLOR"] = "1"
            tty_nc = TtyStringIO()
            rx.warn_line("[env] WARNING test", stream=tty_nc)
            self.assertEqual(tty_nc.getvalue(), "[env] WARNING test\n")
        finally:
            os.environ.pop("NO_COLOR", None)
            if old_no_color is not None:
                os.environ["NO_COLOR"] = old_no_color


if __name__ == "__main__":
    unittest.main()
