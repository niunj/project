import io
import json
from pathlib import Path
import tarfile
import tempfile
import unittest

import numpy as np

from chip_direction import decayed_flow, score
from normalize_okx_book import reconstruct


class ChipDirectionTest(unittest.TestCase):
    def test_endpoints_missing_after_the_signal_still_count(self):
        result = score(np.array([True, True, False]), np.array([1, -1, 1]), np.array([1, 0, 1]),
                       np.array([True, False, True]))
        self.assertEqual(result["missing_endpoints"], 1)
        self.assertEqual(result["signals"], 2)
        self.assertEqual(result["hit_rate"], 0.5)

    def test_decayed_flow_uses_only_executions_available_at_each_clock(self):
        grid = np.array([0, 1_000, 2_000])
        trades = np.array([[100, 1, 0, 0], [100, 0, 1, 0]])
        flows = decayed_flow(np.array([0, 1_001]), trades, grid)
        self.assertEqual(flows[1, 0], 1.0)
        self.assertLess(flows[2, 0], 0.0)

    def test_order_book_deletion_after_sampling_does_not_rewrite_past(self):
        day = "2026-11-29"
        start = int(np.datetime64(day, "ms").astype("int64"))
        symbol = "ANTHROPIC-USDT-SWAP"
        messages = [
            {"action": "snapshot", "ts": start + 5, "bids": [["99", "1", "1"]], "asks": [["101", "2", "1"]]},
            {"action": "update", "ts": start + 1000, "bids": [["100", "3", "1"]], "asks": []},
            {"action": "update", "ts": start + 1001, "bids": [["100", "0", "0"]], "asks": []},
        ]
        content = "".join(json.dumps({**row, "instId": symbol}) + "\n" for row in messages).encode()
        with tempfile.TemporaryDirectory() as directory:
            raw = Path(directory) / f"{symbol}-L2orderbook-400lv-{day}.tar.gz"
            with tarfile.open(raw, "w:gz") as package:
                member = tarfile.TarInfo("book.data")
                member.size = len(content)
                package.addfile(member, io.BytesIO(content))
            output = reconstruct(raw)
            with np.load(output["output"]) as quotes:
                self.assertTrue(np.isnan(quotes["bid"][0]))
                np.testing.assert_equal(quotes["bid"][1:3], [100, 99])
                np.testing.assert_equal(quotes["bbo_ts"][1:3], [start + 1000, start + 1001])
                np.testing.assert_equal(quotes["ofi"][1:3], [3, -3])


if __name__ == "__main__":
    unittest.main()
