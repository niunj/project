import unittest

from pilot_backtest import LATENCY, MINUTE, Quote, day_start
from pilot_frequency import HORIZONS, Rule, Sample, fit, rolling_flow, sampling, simulate


START = day_start("2026-12-07") + 11 * 60 * MINUTE
FEATURES = (0.0, 20.0, 40.0, 0.1, 1.0, 0.2)
QUOTE = Quote(START, 100.0, 100.01, 5.0, 5.0)


def point(at):
    return Sample(at, "2026-12-07", FEATURES, {horizon: 5.0 for horizon in HORIZONS}, QUOTE,
                  (QUOTE, QUOTE, QUOTE))


class ConstantBook:
    def at(self, stamp):
        return Quote(stamp, 100.0, 100.01, 5.0, 5.0)


class PilotFrequencyTests(unittest.TestCase):
    def test_half_minute_bucket_left_boundary(self):
        decision = START + 30_000
        key = decision // 30_000
        buckets = {key - 10: (10_000, 10_000), key - 9: (300, 300), key: (-100, 100), key + 1: (-600, 600)}
        self.assertEqual(rolling_flow(buckets, decision), 0.5)

    def test_fresh_partial_day_never_labels_or_exits_after_cutoff(self):
        day = "2026-12-07"
        cutoff = day_start(day) + 16 * 60 * MINUTE
        observations = sampling({day: ConstantBook()}, {}, [day], {day: cutoff})
        self.assertTrue(observations)
        self.assertTrue(all(item.ts + 30 * MINUTE + 10_000 < cutoff for item in observations))

    def test_more_frequent_cadence_does_not_overlap_open_risk(self):
        day = "2026-12-07"
        points = [point(START + i * 30_000) for i in range(15)]
        config = Rule(5, 30, 25.0, (0.0,) * 6, 0.0, 2.0)
        result, ledger = simulate(points, [25.0] * len(points), config, {day: ConstantBook()}, set(), [day])
        self.assertEqual(result["signals"], 2)
        self.assertEqual(ledger[1]["decision_ms"] - ledger[0]["decision_ms"], 5 * MINUTE + 30_000)
        self.assertLess(ledger[0]["exit_due_ms"], ledger[1]["decision_ms"])
        self.assertEqual(result["qualified_fraction"], 1.0)
        self.assertLess(result["triggered_fraction"], 1.0)

    def test_direction_can_be_correct_while_paper_trade_loses(self):
        day = "2026-12-07"

        class SlightRise:
            def at(self, stamp):
                return QUOTE if stamp == START + LATENCY else Quote(stamp, 100.02, 100.03, 5.0, 5.0)

        config = Rule(5, 60, 25.0, (0.0,) * 6, 0.0, 2.0)
        result, _ = simulate([point(START)], [25.0], config, {day: SlightRise()}, set(), [day])
        self.assertEqual(result["triggered_mid_direction_accuracy"], 1.0)
        self.assertEqual(result["after_cost_win_rate"], 0.0)
        self.assertLess(result["mean_negative_net_usdt"], 0.0)

    def test_ridge_never_fits_spread_as_direction(self):
        data = [point(START + i * MINUTE) for i in range(70)]
        for index, sample in enumerate(data):
            sample.feature = (0.0, 0.0, 0.0, 0.0, float(index), 0.0)
            sample.targets[5] = float(index)
        intercept, weights, number = fit(data, 5)
        self.assertEqual(number, 70)
        self.assertEqual(weights[4], 0.0)
        self.assertAlmostEqual(intercept, 34.5)


if __name__ == "__main__":
    unittest.main()
