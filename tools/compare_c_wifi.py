"""Compare two or three SmartShelf Lab Mode C run directories (130 s USB script)."""
import argparse
import csv
import json
import math
from pathlib import Path
import re


POLICIES = ("connected", "wake", "off")
WINDOWS = ((0, 30), (31, 130), (0, 130))
CUES = [0, 31, 46, 61, 76, 91]
WIFI = re.compile(r"C WiFi (\w+) \| radio (\w+) \| MQTT (\w+) \| ack (\d+)")


def latest_runs(root):
    """The Lab prefixes each folder with its local start date and time."""
    latest = {}
    for file in sorted(root.glob("*  Mode C *  usb/summary.json"), reverse=True):
        try:
            s = json.loads(file.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            print(f"Skipped unreadable summary in {file.parent.name}")
            continue
        policy = s.get("c_wifi")
        if (policy in POLICIES and s.get("mode") == "C" and s.get("source") == "usb"
                and s.get("target_s") == 130 and s.get("seconds") == 130):
            latest.setdefault(policy, file.parent)
    print("Most recent 130-second USB trials")
    for policy in POLICIES:
        folder = latest.get(policy)
        print(f"  {policy:10} {folder.name if folder else 'No labelled run yet'}")
    if len(latest) < 2:
        raise ValueError("Record at least two different C Wi-Fi policies in SmartShelf Lab first.")
    return list(latest.values())


def integrate(folder, summary):
    """Integrate linear segments at real sample times, clipping at window boundaries."""
    joules = [0.0] * len(WINDOWS)
    previous = None
    with (folder / "power.csv").open(newline="", encoding="utf-8") as stream:
        for n, row in enumerate(csv.DictReader(stream), 1):
            t, watts = float(row["elapsed_s"]), float(row["power_W"])
            if not (0 <= t <= 130 and math.isfinite(watts) and watts >= 0):
                raise ValueError("Invalid time or power in power.csv")
            if row.get("c_wifi", summary["c_wifi"]) != summary["c_wifi"]:
                raise ValueError("Wi-Fi policy changed during recording")
            if previous is None:
                first = t
            else:
                x, y = previous
                if not 0 < t - x <= 0.250001:
                    raise ValueError("Non-increasing times or gap over 250 ms in power.csv")
                for i, (a, b) in enumerate(WINDOWS):
                    lo, hi = max(a, x), min(b, t)
                    if hi > lo:
                        midpoint = ((lo + hi) / 2 - x) / (t - x)
                        joules[i] += (hi - lo) * (y + midpoint * (watts - y))
            previous = t, watts
    if previous is None or t - first < 129.75:
        raise ValueError("Missing over 250 ms of the 130 s trace")
    if (n != summary["samples"] or
            not math.isclose(t - first, summary["covered_s"], abs_tol=.001) or
            not math.isclose(joules[-1] / 3.6, summary["energy_mWh"], abs_tol=.001)):
        raise ValueError("CSV sample count, coverage or energy disagrees with summary.json")
    # Never extrapolate beyond the first or last measured sample.
    return [(j / 3.6, j * 1000 / (min(b, t) - max(a, first)))
            for j, (a, b) in zip(joules, WINDOWS)]


def check_events(folder, policy):
    warnings = []
    statuses = []
    wakes = online_wakes = acknowledged_wakes = 0
    reported = online = acknowledged = confirmed_mode = False
    states = []
    with (folder / "events.csv").open(newline="", encoding="utf-8") as stream:
        for row in csv.DictReader(stream):
            event = (row["event"] or "").strip()
            mode = re.match(r"(?:mode = |Mode )([ABCD])\b", event)
            if mode and mode[1] != "C":
                raise ValueError("events.csv reports a different board mode")
            if mode:
                confirmed_mode = True
            link = WIFI.fullmatch(event)
            if row.get("c_wifi", policy) != policy or (link and link[1] != policy):
                raise ValueError("Firmware Wi-Fi policy disagrees with summary.json")
            if link:
                statuses.append((link[2], link[3]))
                if float(row["elapsed_s"]) > 0:  # Exclude the pre-timer snapshot.
                    online |= statuses[-1] == ("connected", "online")
                    acknowledged |= int(link[4]) > 0  # Revision resets at each boot.
            if event.startswith("ULP weight wake") and not reported:
                wakes += 1
                reported = True  # Repeated status requests can print the same wake.
            if event.startswith(("C entering deep sleep", "USB disconnected", "Timer stopped")):
                online_wakes += int(reported and online)
                acknowledged_wakes += int(reported and acknowledged)
                reported = online = acknowledged = False
            if event.startswith("AWS acknowledgement pending"):
                warnings.append("AWS acknowledgement was pending at sleep.")
            if event.startswith("Product ") and " | Count " in event:
                if not states or states[-1] != event:
                    states.append(event)
    if not confirmed_mode:
        raise ValueError("Missing Mode C confirmation in events.csv")
    online_wakes += int(reported and online)
    acknowledged_wakes += int(reported and acknowledged)
    expected = ("off", "offline") if policy == "off" else ("connected", "online")
    if expected not in statuses:
        warnings.append(f"No firmware evidence of radio {expected[0]} and MQTT {expected[1]}.")
    elif policy == "wake" and online_wakes < wakes:
        warnings.append(f"MQTT online observed in {online_wakes} of {wakes} reported wakes.")
    if policy == "wake" and acknowledged_wakes < wakes:
        warnings.append(f"Positive AWS revision ACK seen in {acknowledged_wakes} of {wakes} reported wakes.")
    if policy != "wake" and any(link != expected for link in statuses):
        warnings.append("Recorded radio or MQTT status differs from the selected condition.")
    expected_wakes = 0 if policy == "connected" else len(CUES) - 1
    if wakes != expected_wakes:
        warnings.append(f"Observed {wakes} ULP weight wake reports for {expected_wakes} expected.")
    if not states:
        warnings.append("No product state reports observed.")
    return states, warnings


def compare(folders):
    if not 2 <= len(folders) <= 3:
        raise ValueError("Supply two or three run directories")
    results, states, warnings = {}, {}, []
    schedule = None
    for folder in folders:
        s = json.loads((folder / "summary.json").read_text(encoding="utf-8"))
        if (s["mode"] != "C" or s["source"] != "usb" or s["status"] != "Finished"
                or s["seconds"] != 130 or s["target_s"] != 130):
            raise ValueError(f"{folder} must be a completed Mode C 130 s USB run "
                             f"(recorded status {s['status']})")
        policy = s.get("c_wifi")
        if policy not in POLICIES or policy in results:
            raise ValueError("Runs need distinct c_wifi labels from connected, wake and off")
        if [t for t, _ in s["schedule_s"]] != CUES or (schedule and schedule != s["schedule_s"]):
            raise ValueError("Runs must use the same 130 s event schedule")
        schedule = s["schedule_s"]
        results[policy] = integrate(folder, s)
        states[policy], notes = check_events(folder, policy)
        for note in dict.fromkeys(notes + s.get("wifi_warnings", [])):
            warnings.append(f"{policy} · {note}")
    if len({tuple(seq) for seq in states.values()}) > 1:
        warnings.append("Observed product state sequences differ. Check placements and decisions.")

    order = [p for p in POLICIES if p in results]
    for warning in warnings:
        print("WARNING ·", warning)
    print(f"{'Policy':9}{'Idle 0–30 s':>18}{'Events 31–130 s':>18}{'Full 0–130 s':>18}")
    print(" " * 9 + f"{'mWh / mW':>18}" * len(WINDOWS))
    for policy in order:
        print(f"{policy:9}" + "".join(f"{energy:9.4f} / {mw:6.1f}" for energy, mw in results[policy]))
    for base, target in zip(order, order[1:]):
        before, after = results[base][-1][0], results[target][-1][0]
        delta = before - after
        pct = f"{100 * delta / before:+.2f}%" if before else "undefined for zero baseline"
        print(f"Full energy saved by {target} vs {base} = {delta:+.4f} mWh ({pct})")
    print("Positive savings mean less energy. Event time includes idle gaps.")
    if "connected" in results:
        print("Connected keeps the CPU awake. This comparison also changes the sleep policy.")
    if "off" in results:
        print("Off omits Wi-Fi and AWS work. Check sync results separately.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folders", nargs="*", type=Path,
                        help="One completed run per policy. Omit to use the latest runs in ~/SmartShelf Measurements.")
    try:
        folders = parser.parse_args().folders
        compare(folders or latest_runs(Path.home() / "SmartShelf Measurements"))
    except (OSError, KeyError, TypeError, ValueError, csv.Error) as error:
        parser.error(str(error))
