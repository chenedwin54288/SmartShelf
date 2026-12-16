"""Offline checks for the 130 s Mode C Wi-Fi comparison."""
from contextlib import redirect_stdout
from io import StringIO
import json
from pathlib import Path
from tempfile import TemporaryDirectory
import unittest

from tools import compare_c_wifi as wifi


class ComparisonTests(unittest.TestCase):
    def setUp(self):
        tmp = TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.connected = self.run_folder("connected", 1)
        self.wake = self.run_folder("wake", .5)

    def run_folder(self, policy, scale):
        folder = self.root / policy
        folder.mkdir()
        # Linear power on irregular intervals, with neither 30 nor 31 on a sample.
        times = [i / 10 for i in range(0, 1301, 2)]
        times[150] = 29.96
        times[155] = 31.04
        times.insert(1, .05)
        csv = "elapsed_s,power_W,c_wifi\n" + "".join(
            f"{t},{scale * t / 65},{policy}\n" for t in times)
        (folder / "power.csv").write_text(csv)
        summary = dict(mode="C", source="usb", status="Finished", seconds=130, target_s=130,
                       samples=len(times), covered_s=130, energy_mWh=130 * scale / 3.6,
                       c_wifi=policy, schedule_s=[[t, str(t)] for t in wifi.CUES])
        (folder / "summary.json").write_text(json.dumps(summary))
        link = "off | MQTT offline" if policy == "off" else "connected | MQTT online"
        log = f"elapsed_s,event\n0,mode = C\n0,C WiFi {policy} | radio {link} | ack 0\n"
        for t in wifi.CUES[1:]:
            log += f"{t},Product fisherman | Count {int(t % 2)} | Alert none\n"
            if policy != "connected":
                log += f"{t},C WiFi {policy} | radio {link} | ack 1\n"
                log += f"{t},ULP weight wake | baseline 0\n" * 2 + f"{t + 1},C entering deep sleep\n"
        (folder / "events.csv").write_text(log)
        return folder

    def output(self, *folders):
        result = StringIO()
        with redirect_stdout(result):
            wifi.compare(folders)
        return result.getvalue()

    def test_integrals_and_policy_order(self):
        off = self.run_folder("off", .25)
        output = self.output(off, self.wake, self.connected)
        self.assertNotIn("WARNING", output)
        self.assertIn("wake vs connected = +18.0556 mWh (+50.00%)", output)
        self.assertIn("off vs wake = +9.0278 mWh (+50.00%)", output)
        summary = json.loads((self.connected / "summary.json").read_text())
        for (energy, mean), (a, b) in zip(wifi.integrate(self.connected, summary), wifi.WINDOWS):
            self.assertAlmostEqual(energy, (b ** 2 - a ** 2) / 130 / 3.6)
            self.assertAlmostEqual(mean, (a + b) / 130 * 1000)

    def test_latest_runs(self):
        earlier = self.connected.rename(self.root / "2026-12-16 10.00  Mode C connected  usb")
        newest = self.run_folder("connected", .8).rename(self.root / "2026-12-16 11.00  Mode C connected  usb")
        with redirect_stdout(StringIO()):
            with self.assertRaises(ValueError):
                wifi.latest_runs(self.root)
            wake = self.wake.rename(self.root / "2026-12-16 10.45  Mode C wake  usb")
            folders = wifi.latest_runs(self.root)
        self.assertCountEqual(folders, [newest, wake])
        self.assertNotIn(earlier, folders)

    def test_missing_telemetry_and_mismatched_events(self):
        (self.wake / "events.csv").write_text(
            "elapsed_s,event\n0,mode = C\n0,link = absent\n1,AWS acknowledgement pending\n")
        result = self.output(self.connected, self.wake)
        for phrase in ("No firmware evidence", "0 ULP weight wake", "acknowledgement", "sequences differ"):
            self.assertIn(phrase, result)

    def test_partial_online_evidence(self):
        file = self.wake / "events.csv"
        file.write_text(file.read_text().replace("online | ack 1", "offline | ack 0", 1))
        report = self.output(self.connected, self.wake)
        self.assertIn("MQTT online observed in 4 of 5", report)
        self.assertIn("Positive AWS revision ACK seen in 4 of 5", report)

    def test_invalid_summaries(self):
        file = self.wake / "summary.json"
        summary = json.loads(file.read_text())
        for key, value in (("mode", "B"), ("source", "manual"), ("status", "Ended early"),
                           ("seconds", 129), ("c_wifi", "legacy"), ("c_wifi", "connected"),
                           ("energy_mWh", 42), ("samples", 1), ("covered_s", 125),
                           ("schedule_s", [[t, "different"] for t in wifi.CUES])):
            with self.subTest(key=key, value=value), self.assertRaises(ValueError):
                file.write_text(json.dumps({**summary, key: value}))
                self.output(self.connected, self.wake)

    def test_bad_readings_or_mixed_policies(self):
        file = self.wake / "power.csv"
        original = file.read_text()
        for line in ("0,0,wake", "0.55,0,wake", "0.05,nan,wake", "0.05,0,connected"):
            with self.subTest(line=line), self.assertRaises(ValueError):
                file.write_text(original.replace(original.splitlines()[2], line))
                self.output(self.connected, self.wake)

    def test_contradictory_firmware_telemetry(self):
        for event in ("Mode D | Weight only", "C WiFi off | radio off | MQTT offline | ack 0"):
            with self.subTest(event=event), self.assertRaises(ValueError):
                (self.wake / "events.csv").write_text(f"elapsed_s,event\n0,{event}\n")
                self.output(self.connected, self.wake)
