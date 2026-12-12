"""Replay the actual ESP32-S3 ULP wake filter without an ESP32 or an HX711."""
import operator
from pathlib import Path
import re
import unittest


SOURCE = (Path(__file__).resolve().parents[1] / "SmartShelfRow" / "RowUlp.cpp").read_text()
PROGRAM = SOURCE.split("program[] = {", 1)[1].split("};", 1)[0]
FILTER = PROGRAM.split("M_LABEL(Valid),", 1)[1].split("M_LABEL(Wake),", 1)[0]
CODE = []
LABELS = {}
for line in FILTER.splitlines():
    line = line.partition("//")[0].strip()
    if line:
        op, args = re.fullmatch(r"(\w+)\((.*)\),", line).groups()
        if op == "M_LABEL":
            LABELS[args] = len(CODE)
        else:
            CODE.append((op, [arg.strip() for arg in args.split(",")]))

BRANCH = {"M_BL": operator.lt, "M_BG": operator.gt, "M_BE": operator.eq}
ALU = {"I_ADDI": operator.add, "I_ADDR": operator.add,
       "I_SUBI": operator.sub, "I_SUBR": operator.sub, "I_ANDI": operator.and_}


class Filter:
    """One sample per call. Only RTC words survive each halt."""

    def __init__(self, baseline=0, counts_per_gram=100):
        center = baseline + (1 << 23)
        radius = 5 * counts_per_gram - 1  # Exactly ±5 g qualifies.
        self.values = {}
        for name, value in (("lower", center - radius), ("upper", center + radius),
                            ("stability", 2 * counts_per_gram), ("span", 4 * counts_per_gram)):
            self.values[name + "High"], self.values[name + "Low"] = divmod(value, 65536)
        for key in ("CONFIRMATIONS", "MISS_LIMIT"):
            self.values[key] = int(re.search(rf"\b{key}\s*=\s*(\d+);", SOURCE)[1])
        self.memory = {}

    def sample(self, raw):
        pc = LABELS["Missing"] if raw is None else 0
        raw = raw or 0
        regs = dict(self.values, R0=0, R1=raw & 65535, R2=(raw >> 16) & 255, R3=0)
        overflow = zero = False
        for _ in range(len(CODE) + 1):
            if pc == len(CODE):  # Fall through to Wake on the last missed conversion.
                return True
            op, args = CODE[pc]
            pc += 1
            dest = args[0]
            if op == "I_HALT":
                return False
            if op in ("I_ST", "I_LD"):
                assert regs[args[1]] == 0  # RTC word offsets are relative to zero.
                if op == "I_ST":
                    self.memory[args[2]] = regs[dest]
                else:
                    regs[dest] = self.memory.get(args[2], 0)
                continue
            values = [regs[x] if x in regs else int(x, 0) for x in args[1:]]
            if op.startswith("M_"):
                take = (BRANCH[op](regs["R0"], values[0]) if op in BRANCH else
                        {"M_BX": True, "M_BXF": overflow, "M_BXZ": zero}[op])
                if take:
                    if dest in ("Done", "Wake"):
                        return dest == "Wake"
                    pc = LABELS[dest]
            else:
                value = values[0] if op in ("I_MOVI", "I_MOVR") else ALU[op](*values)
                regs[dest] = value & 65535
                overflow, zero = value != regs[dest], regs[dest] == 0
        raise AssertionError("Wake filter failed to halt")


class UlpTests(unittest.TestCase):
    def test_rtc_reservation(self):
        # IDF removes all labels and leaves one instruction per branch.
        pulse = SOURCE.split("#define HX711_PULSE()", 1)[1].split("\n\n", 1)[0]
        expanded = PROGRAM.replace("HX711_PULSE()", pulse)
        instructions = re.findall(r"^\s*(?:I_|M_B)\w+\(", expanded, re.MULTILINE)
        words = SOURCE.split("enum Word {", 1)[1].split("ENTRY", 1)[0].count(",")
        self.assertLessEqual(words + len(instructions), 512 // 4)

    def test_brief_spikes_and_broken_streaks(self):
        for interruption in (0, 499, -500, None):
            with self.subTest(interruption=interruption):
                monitor = Filter()
                for raw in [500] * 8 + [interruption] + [500] * 8:
                    self.assertFalse(monitor.sample(raw))
                self.assertTrue(monitor.sample(500))

    def test_unstable_same_direction(self):
        for spike in (701, 12645, 500 + 65536):
            with self.subTest(spike=spike):
                monitor = Filter()
                for raw in [500, spike] * 12:
                    self.assertFalse(monitor.sample(raw))

    def test_settled_change_across_low_word_and_sign_boundaries(self):
        for boundary in (-65536, 0, 65536):
            for direction in (-1, 1):
                with self.subTest(boundary=boundary, direction=direction):
                    first = boundary - 1 if direction == 1 else boundary
                    monitor = Filter(first - direction * 500)
                    for raw in [first, first + direction * 200] * 4:
                        self.assertFalse(monitor.sample(raw))
                    self.assertTrue(monitor.sample(first))

    def test_drift_uses_first_reading_as_anchor(self):
        for sign in (-1, 1):
            # Exercise carry and borrow when even the 2 g window spans 16 bits.
            monitor = Filter(counts_per_gram=40000)
            for grams in list(range(5, 14)) + [14, 16] * 4:
                self.assertFalse(monitor.sample(sign * grams * 40000))
            self.assertTrue(monitor.sample(sign * 14 * 40000))

    def test_only_consecutive_misses_cause_fault(self):
        monitor = Filter()
        for raw in [None] * 15 + [0] + [None] * 15:
            self.assertFalse(monitor.sample(raw))
        self.assertTrue(monitor.sample(None))
        self.assertEqual(monitor.memory["MISSES"], 16)
