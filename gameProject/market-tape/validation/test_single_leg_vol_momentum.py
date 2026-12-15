import json
import tempfile
import unittest
from pathlib import Path

from single_leg_vol_momentum import MINUTE, load_asset, replay


class SingleLegVolMomentumTest(unittest.TestCase):
    def data(self):
        rows = []
        price = 100.0
        for i in range(180):
            if i == 70:
                price *= 1.01
            elif i > 70:
                price *= 1.0002
            rows.append([str(i * MINUTE), str(price), str(price), str(price), str(price), "1", "1", "1", "1"])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "BTC-raw.json"
            path.write_text(json.dumps({"asset": "BTC", "swap": rows}))
            yield load_asset(path)

    def test_load_rejects_missing_minute(self):
        rows = []
        for i in range(20):
            if i == 5:
                continue
            rows.append([str(i * MINUTE), "100", "100", "100", "100", "1", "1", "1", "1"])
        with tempfile.TemporaryDirectory() as directory:
            path = Path(directory) / "BTC-raw.json"
            path.write_text(json.dumps({"asset": "BTC", "swap": rows}))
            with self.assertRaises(ValueError):
                load_asset(path)

    def test_signal_direction_and_costs_are_recorded(self):
        data = next(self.data())
        result = replay(data, lookback_minutes=30, threshold_factor=1.0, hold_minutes=5)
        self.assertGreater(result["count"], 0)
        self.assertTrue(all(row["direction"] == "long" for row in result["ledger"]))
        self.assertGreater(result["fees_usdt"], 0)

    def test_no_signal_when_move_does_not_exceed_mean(self):
        data = next(self.data())
        for stamp in data["times"]:
            data["close"][stamp] = 100.0
        result = replay(data, lookback_minutes=30, threshold_factor=1.0, hold_minutes=5)
        self.assertEqual(result["count"], 0)
        self.assertEqual(result["net_usdt"], 0)


if __name__ == "__main__":
    unittest.main()
