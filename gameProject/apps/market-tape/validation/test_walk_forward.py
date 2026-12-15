"""Regression test for forecast scoring at a fixed information cutoff."""

import csv
import json
import subprocess
import tempfile
import unittest
from pathlib import Path

PROJECT = Path(__file__).resolve().parents[1]
SESSION_START = 1_796_135_400_000
ORIGIN = SESSION_START + 300_000


def write_tape(path: Path, future_offset: float) -> None:
    trade_path = path / "trades.csv"
    quote_path = path / "trades_quotes.csv"
    with trade_path.open("w", newline="") as trade_file, quote_path.open("w", newline="") as quote_file:
        trades = csv.writer(trade_file)
        quotes = csv.writer(quote_file)
        trades.writerow(("ts", "price", "size", "side", "id", "sub_ms"))
        quotes.writerow(("ts", "bid", "ask", "bid_size", "ask_size", "sub_ms"))
        for session, delay in enumerate((0, 2_000, 86_400)):
            for second in range(0, 1_460, 2):
                timestamp = SESSION_START + (delay + second) * 1_000
                # The event in this millisecond arrives after the observation cutoff.
                sub_ms = 500_000 if timestamp == ORIGIN else 0
                price = 100 + (second % 56) * 0.002
                if timestamp > ORIGIN or sub_ms:
                    price += future_offset
                trades.writerow((timestamp, price, 10, 0, f"{session}-{second}", sub_ms))
                quotes.writerow((timestamp, price - 0.01, price + 0.01, 20, 30, sub_ms))


class WalkForwardTest(unittest.TestCase):
    def test_future_events_are_labels_and_session_boundaries_are_respected(self):
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            first, second = [root / case for case in ("base", "changed_future")]
            for folder, offset in ((first, 0), (second, 8)):
                folder.mkdir()
                write_tape(folder, offset)
            observations = root / "observations.csv"
            summary = root / "results.json"
            command = [
                "godot", "--headless", "--path", str(PROJECT),
                "--script", "res://validation/walk_forward.gd", "--",
                f"--input={first / 'trades.csv'}", f"--input={second / 'trades.csv'}",
                "--stride-seconds=300", "--quotes=required",
                f"--summary={summary}", f"--observations={observations}",
            ]
            run = subprocess.run(command, capture_output=True, text=True, check=True, timeout=30)
            self.assertNotIn("SCRIPT ERROR", run.stderr)
            with summary.open() as file:
                report = json.load(file)
            with observations.open(newline="") as file:
                rows = list(csv.DictReader(file))
            self.assertTrue(rows)
            for source in report["files"]:
                self.assertEqual(sorted(day["segments"] for day in source["days"].values()), [1, 2])
                self.assertGreater(source["quote_source"]["quotes"], 0)
            for row in rows:
                cut, measured, target = map(int, (row["observation_ts"], row["actual_ts"], row["target_ts"]))
                self.assertLess(cut, measured)
                self.assertLessEqual(measured, target)
            origin_rows = {(Path(row["input"]).parent.name, row["horizon_seconds"]): row
                           for row in rows if int(row["observation_ts"]) == ORIGIN}
            for horizon in ("60", "300", "900"):
                recorded = origin_rows["base", horizon]
                changed = origin_rows["changed_future", horizon]
                self.assertLess(int(recorded["anchor_ts"]), ORIGIN)
                self.assertNotEqual(recorded["actual_price"], changed["actual_price"])
                self.assertEqual(recorded["matched"], "1")
                for column in ("forecast_mid", "forecast_low", "forecast_high"):
                    self.assertEqual(recorded[column], changed[column])


if __name__ == "__main__":
    unittest.main()
