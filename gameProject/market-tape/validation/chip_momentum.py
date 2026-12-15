"""Causal recent executed-notional profiles for price-level momentum studies.

All buckets represent reported executions. They provide a proxy for recently
traded price levels without identifying any current inventory or holding cost.
"""
from __future__ import annotations

import numpy as np

BIN_WIDTH_BP = 2.0
NEAR_LEVELS = 5
DISPLACEMENT_CAP_BP = 150.0
HALF_LIVES_MINUTES = (1, 5, 30)
LOG_BIN_WIDTH = BIN_WIDTH_BP / 10_000.0
DECAY_PER_MS = np.log(2.0) / (60_000 * np.asarray(HALF_LIVES_MINUTES))

MEMORY_FEATURES = (
    "center_bp",
    "mean_abs_displacement_bp",
    "above_minus_below_volume_share",
    "near_volume_share",
    "near_signed_flow_share",
    "near_above_signed_flow_share",
    "near_below_signed_flow_share",
    "near_peak_above_minus_below_share",
    "known_side_share",
)
CHIP_FEATURES = tuple(
    f"chip_{minutes}m_{name}" for minutes in HALF_LIVES_MINUTES for name in MEMORY_FEATURES
) + ("chip_center_1m_minus_5m_bp", "chip_center_5m_minus_30m_bp")


def _add_executions(levels: np.ndarray, histogram: np.ndarray, bin_ids: np.ndarray,
                    ages_ms: np.ndarray, notional: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
    touched, groups = np.unique(bin_ids, return_inverse=True)
    positions = np.searchsorted(levels, touched)
    if not levels.size or not np.array_equal(levels[np.minimum(positions, levels.size - 1)], touched):
        expanded = np.union1d(levels, touched)
        widened = np.zeros((len(HALF_LIVES_MINUTES), 3, len(expanded)))
        widened[:, :, np.searchsorted(expanded, levels)] = histogram
        levels, histogram = expanded, widened
        positions = np.searchsorted(levels, touched)

    decay = np.exp(-DECAY_PER_MS[:, None] * ages_ms)
    for memory, weights in enumerate(decay):
        for side in range(3):
            histogram[memory, side, positions] += np.bincount(
                groups, weights=weights * notional[:, side], minlength=len(positions))
    return levels, histogram


def _summarize(levels: np.ndarray, histogram: np.ndarray, anchor: float, anchor_bin: int) -> np.ndarray:
    near_start, central, above, near_end = np.searchsorted(
        levels, (anchor_bin - NEAR_LEVELS, anchor_bin, anchor_bin + 1, anchor_bin + NEAR_LEVELS + 1))
    volume = histogram.sum(axis=1)
    signed = histogram[:, 0] - histogram[:, 1]
    total = volume.sum(axis=1)
    total_divisor = np.where(total > 0.0, total, 1.0)
    near = volume[:, near_start:near_end].sum(axis=1)
    near_divisor = np.where(near > 0.0, near, 1.0)
    distance = np.clip((levels + 0.5) * BIN_WIDTH_BP - anchor * 10_000.0,
                       -DISPLACEMENT_CAP_BP, DISPLACEMENT_CAP_BP)
    center = (volume * distance).sum(axis=1) / total_divisor
    features = np.column_stack((
        center,
        (volume * np.abs(distance)).sum(axis=1) / total_divisor,
        (volume[:, above:].sum(axis=1) - volume[:, :central].sum(axis=1)) / total_divisor,
        near / total_divisor,
        signed[:, near_start:near_end].sum(axis=1) / near_divisor,
        signed[:, above:near_end].sum(axis=1) / near_divisor,
        signed[:, near_start:central].sum(axis=1) / near_divisor,
        (volume[:, above:near_end].max(axis=1, initial=0.0)
         - volume[:, near_start:central].max(axis=1, initial=0.0)) / near_divisor,
        histogram[:, :2].sum(axis=(1, 2)) / total_divisor,
    ))
    return np.r_[features.ravel(), -np.diff(center)]


def chip_features(ts: np.ndarray, ticks: np.ndarray, clocks: np.ndarray) -> np.ndarray:
    """Return one feature row per chronological observation clock in milliseconds.

    Supply executions in timestamp and exchange trade order, with columns for
    price, buy notional, sell notional and unknown notional. The last execution
    at or before each clock anchors that row. Histograms carry their exponentially
    decayed state across clocks. A call starts its own history, so provide any
    warm-up executions before the first observation. Empty histories emit zeros.
    """
    ts = np.asarray(ts, dtype=np.int64)
    clocks = np.asarray(clocks, dtype=np.int64)
    ticks = np.asarray(ticks, dtype=np.float64)
    if ts.ndim != 1 or clocks.ndim != 1 or ticks.shape != (len(ts), 4):
        raise ValueError("Expected timestamps, four execution columns and observation clocks")
    if np.any(ts[1:] < ts[:-1]) or np.any(clocks[1:] < clocks[:-1]):
        raise ValueError("Execution timestamps and observation clocks must be chronological")

    result = np.zeros((len(clocks), len(CHIP_FEATURES)))
    if not len(ts) or not len(clocks):
        return result
    ends = np.searchsorted(ts, clocks, side="right")
    used = ticks[:ends[-1]]
    if not len(used):
        return result
    if not np.all(np.isfinite(used)) or np.any(used[:, 0] <= 0.0) or np.any(used[:, 1:] < 0.0):
        raise ValueError("Prices must be positive and notionals nonnegative, with finite values")
    log_price = np.log(used[:, 0])
    bin_ids = np.floor(log_price / LOG_BIN_WIDTH).astype(np.int64)

    levels = np.empty(0, dtype=np.int64)
    histogram = np.zeros((len(HALF_LIVES_MINUTES), 3, 0))
    previous_clock, previous_end = clocks[0], 0
    for row, (clock, end) in enumerate(zip(clocks, ends)):
        if end == 0:
            continue
        histogram *= np.exp(-DECAY_PER_MS * (clock - previous_clock))[:, None, None]
        if end > previous_end:
            new = slice(previous_end, end)
            levels, histogram = _add_executions(levels, histogram, bin_ids[new], clock - ts[new], used[new, 1:])
        result[row] = _summarize(levels, histogram, log_price[end - 1], bin_ids[end - 1])
        previous_clock, previous_end = clock, end
    return result
