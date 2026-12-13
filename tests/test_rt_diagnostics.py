"""Regression coverage for the optional RT client-to-session diagnostic channel."""
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = shutil.which("c++") or shutil.which("clang++")


class RtDiagnosticsTests(unittest.TestCase):
    @unittest.skipUnless(COMPILER, "requires a host C++ compiler")
    def test_routing_and_optional_sink(self):
        with tempfile.TemporaryDirectory() as tmp:
            exe = Path(tmp) / "test_rt_diagnostics"
            subprocess.run([
                COMPILER, "-std=c++20", "-Wall", "-Wextra", "-Werror",
                f"-I{ROOT / 'source/include'}",
                str(ROOT / "tests/test_rt_diagnostics.cpp"), "-o", str(exe),
            ], check=True)
            subprocess.run([str(exe)], check=True)

    def test_no_unique_stamp_sample_is_bounded(self):
        inputs = (ROOT / "source/client/hsin_inputs.cpp").read_text()
        sample = inputs.split('RT-ID-SYNTH-DIAG guid=', 1)[1].split(
            'return fail(WWMI_RT_IDENTIFY_RAW_SUBVIEW)', 1)[0]
        self.assertIn('else if(author_snapshot)', sample)
        self.assertIn('std::uint64_t{1}<<state', sample)
        self.assertIn('unsigned(ambiguous)<<5', sample)
        self.assertRegex(sample, r'if\s*\(!\(raw_miss_states_&bit\)\)\s*\{\s*raw_miss_states_\|=bit;')
        self.assertIn('RT-ID-SYNTH-DIAG sample=no_live_blas_subview', sample)
        self.assertIn('ambiguous?"ambiguous":"missing"', sample)
        self.assertEqual(sample.count('log_rt_diagnostic('), 2)

    def test_rt_handoff_does_not_report_fault_or_global_disable(self):
        addon = ROOT / "source/main/reshade_addon"
        pin = (addon / "instrumentation/removal_pin.cpp").read_text()
        tracker = (addon / "hooks/resource_tracker.cpp").read_text()
        handoff = pin.split('static void RtBlockWithoutModule()', 1)[1].split('}', 1)[0]
        self.assertIn('logger::report("RT HANDOFF:', handoff)
        self.assertIn('bypassing the non-RT path', handoff)
        self.assertIn('rt_blocked && !faulted ? "RT HANDOFF: non-RT path disabled"'
                      ' : "A1: addon DISABLED"', tracker)

    def test_client_and_session_wiring(self):
        runtime = (ROOT / "source/client/hsin_runtime.cpp").read_text()
        inputs = (ROOT / "source/client/hsin_inputs.cpp").read_text()
        log = (ROOT / "source/main/src/log.cpp").read_text()
        gate = (ROOT / "source/main/reshade_addon/rt/rt_raster_gate.cpp").read_text()
        export = "WWMI_RtLogDiagnostic_v1"
        self.assertIn(f'GetProcAddress(main,"{export}")', runtime)
        self.assertIn(f'__declspec(dllexport) void {export}(', log)
        self.assertIn("route(line, logger::enabled(1))", log)
        self.assertIn("reshade::log::message(level,text)", runtime)
        self.assertIn("provider?provider->diagnostic:nullptr", runtime)
        self.assertIn('logger::event("RT-NATIVE-DISCOVERY %.*s"', log)
        self.assertIn('logger::event("RT Mod %.*s"', log)
        self.assertIn('logger::event("%.*s", int(bytes), data)', log)
        for source, tag, level in [
            (runtime, "RT-NATIVE-DISCOVERY capability", "info"),
            (runtime, "RT-NATIVE-DISCOVERY published", "info"),
            (runtime, "RT-NATIVE-DISCOVERY summary", "info"),
            (runtime, "RT-NATIVE-DISCOVERY probe_reject", "warning"),
            (inputs, "RT-NATIVE-DISCOVERY blas_near_miss", "info"),
            (inputs, "RT-SKIN-CLASSIFY", "info"),
            (inputs, "RT-ID-SYNTH-DIAG", "info"),
        ]:
            with self.subTest(tag=tag):
                after_format = source.split('"' + tag + " ", 1)[1].split(";", 1)[1]
                self.assertTrue(after_format.lstrip().startswith(
                    f"log_rt_diagnostic(reshade::log::level::{level},"))
        self.assertIn('log_rt_diagnostic(reshade::log::level::info,("RT Mod "', runtime)
        self.assertIn("id_reasons=" + ",".join(["%llu"] * 12), gate)
        self.assertIn("id_misses=%s", gate)
        self.assertIn("describe_misses(misses)", gate)


if __name__ == "__main__":
    unittest.main()
