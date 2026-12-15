"""Frozen ANTHROPIC queue-thinning candidate on exact qualified order book states."""
from __future__ import annotations

import argparse
from array import array
import json
import math
from pathlib import Path
import tarfile

import numpy as np
import orjson

from normalize_okx_book import FILENAME, MAX_GAP_MS, Side

SYMBOL = 'ANTHROPIC-USDT-SWAP'
FIT = '2026-11-21'
CALIBRATION = '2026-11-22'
TEST = ('2026-11-23', '2026-11-24', '2026-11-25', '2026-11-27')
HORIZONS_MS = (2_000, 5_000)
LATENCIES_MS = (0, 100, 250, 1_000)
PRIMARY = (100, 2_000)
LOOKBACK_MS = 250
MIN_DEPLETION = 0.5
COOLDOWN_MS = 6_000
FRESH_MS = 1_000
MIN_CAL_PER_SIDE = 30
THRESHOLDS = (0.80, 0.90, 0.95)
PRICE_SCALE = 100_000


def extract(path: Path, cache: Path) -> dict:
    match = FILENAME.fullmatch(path.name)
    if not match or match['symbol'] != SYMBOL:
        raise ValueError(f'Wrong file {path}')
    day = match['day']
    midnight = int(np.datetime64(day, 'ms').astype('int64'))
    raw = array('q')
    stamps = array('q')
    segments = array('q')
    bid_price, ask_price, bid_size, ask_size = (array('d') for _ in range(4))
    values = (bid_price, ask_price, bid_size, ask_size)
    previous = None
    bid, ask = Side(-1), Side(1)
    count = snapshots = start = last = segment = 0
    with tarfile.open(path, 'r|gz') as package:
        found = False
        for member in package:
            if not member.isfile():
                continue
            if found or not member.name.endswith('.data'):
                raise ValueError(f'{path}: expected a single .data member')
            found = True
            with package.extractfile(member) as stream:
                for line in stream:
                    if not line.strip():
                        continue
                    row = orjson.loads(line)
                    stamp = int(row['ts'])
                    if row['instId'] != SYMBOL or not midnight <= stamp < midnight + 86_400_000 or stamp < last:
                        raise ValueError(f'{path}: misordered, wrong date, or wrong symbol')
                    if not count:
                        start = stamp
                    count += 1
                    if stamp != last:
                        raw.append(stamp)
                    reset = row['action'] == 'snapshot' or (last and stamp - last > MAX_GAP_MS)
                    if row['action'] == 'snapshot':
                        snapshots += 1
                        bid.replace(row['bids'])
                        ask.replace(row['asks'])
                    elif row['action'] == 'update' and snapshots:
                        bid.apply(row['bids'])
                        ask.apply(row['asks'])
                    else:
                        raise ValueError(f'{path}: invalid initial snapshot or action')
                    bp, bs = bid.best()
                    ap, a_s = ask.best()
                    state = (bp, ap, bs, a_s) if 0 < bp < ap and bs > 0 and a_s > 0 else None
                    if reset or (state is None) != (previous is None):
                        segment += 1
                    if reset or state != previous or not stamps:
                        record = state if state is not None else (math.nan,) * 4
                        if stamps and stamp == stamps[-1]:
                            segments[-1] = segment
                            for column, item in zip(values, record):
                                column[-1] = item
                        else:
                            stamps.append(stamp)
                            segments.append(segment)
                            for column, item in zip(values, record):
                                column.append(item)
                    previous, last = state, stamp
    if not snapshots:
        raise ValueError(f'{path}: no book snapshot')
    cache.mkdir(parents=True, exist_ok=True)
    target = cache / (day + '.npz')
    pending = target.with_suffix('.npz.part')
    with pending.open('wb') as file:
        np.savez_compressed(file, ts=np.asarray(stamps), messages=np.asarray(raw), segment=np.asarray(segments),
                            book=np.column_stack([np.asarray(column) for column in values]), count=count,
                            source_bytes=path.stat().st_size)
    pending.replace(target)
    return {'day': day, 'messages': count, 'distinct_changed_bbo_ms': len(stamps), 'first': start, 'last': last}


class Book:
    def __init__(self, cache: Path, day: str):
        with np.load(cache / (day + '.npz'), allow_pickle=False) as archive:
            self.ts, self.messages, self.segment, self.book = (archive[k] for k in ('ts', 'messages', 'segment', 'book'))
            self.count = int(archive['count'])
        self.valid = np.isfinite(self.book).all(axis=1)
        # Use integer quote-price units to avoid floating ties creating false midpoint moves.
        self.mid = np.rint(self.book[:, 0] * PRICE_SCALE) + np.rint(self.book[:, 1] * PRICE_SCALE)
        self.previous = np.searchsorted(self.ts, self.ts - LOOKBACK_MS, side='right') - 1
        price_boundaries = np.r_[True, (np.diff(self.book[:, :2], axis=0) != 0).any(axis=1)
                                 | (np.diff(self.segment) != 0)]
        last_price_boundary = np.maximum.accumulate(np.where(price_boundaries, np.arange(len(self.ts)), 0))
        self.support = (self.valid & (self.previous >= 0) & self.valid[self.previous]
                        & (self.previous >= last_price_boundary)
                        & (self.ts + COOLDOWN_MS <= self.messages[-1]))
        moves = np.r_[0., np.diff(self.mid)]
        self.move_indices = np.flatnonzero(np.isfinite(moves) & (moves != 0) & np.r_[False, np.diff(self.segment) == 0])
        self.move_direction = np.sign(moves[self.move_indices]).astype(np.int8)
        earlier = np.searchsorted(self.move_indices, np.arange(len(self.ts)), side='left') - 1
        self.previous_direction = np.zeros(len(self.ts), dtype=np.int8)
        available = earlier >= 0
        previous_move = self.move_indices[earlier[available]]
        self.previous_direction[available] = np.where(self.segment[previous_move] == self.segment[available],
                                                      self.move_direction[earlier[available]], 0)
        bid, ask = self.book[:, 2:].T
        self.queue_pressure = (bid - ask) / (bid + ask)

    def tick_size(self) -> float:
        prices = self.book[self.valid, :2]
        integer_prices = np.rint(prices.ravel() * PRICE_SCALE).astype(np.int64)
        step = int(np.gcd.reduce(np.diff(np.unique(integer_prices))))
        if step <= 0:
            raise ValueError('Fit archive has no observable tick step')
        return step / PRICE_SCALE

    def feature(self, tick: float, threshold: float, depletion: bool) -> np.ndarray:
        spread = self.book[:, 1] - self.book[:, 0]
        support = self.support & (spread > 0.99 * tick) & (spread < 1.01 * tick)
        signal = np.where(self.queue_pressure >= threshold, 1,
                          np.where(self.queue_pressure <= -threshold, -1, 0)).astype(np.int8)
        if depletion:
            bid, ask = self.book[:, 2:].T
            bid_previous, ask_previous = self.book[self.previous, 2:].T
            bid_change, ask_change = bid - bid_previous, ask - ask_previous
            up = ((ask <= (1 - MIN_DEPLETION) * ask_previous) & (bid >= 0.5 * bid_previous)
                  & (bid_change > ask_change))
            down = ((bid <= (1 - MIN_DEPLETION) * bid_previous) & (ask >= 0.5 * ask_previous)
                    & (ask_change > bid_change))
            support &= ((signal == 1) & up) | ((signal == -1) & down)
        return np.where(support, signal, 0).astype(np.int8)

    def candidates(self, feature: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        edges = np.flatnonzero((feature != 0) & np.r_[True, feature[1:] != feature[:-1]])
        episodes = []
        next_time = 0
        for row in edges:
            if self.ts[row] >= next_time:
                episodes.append(row)
                next_time = self.ts[row] + COOLDOWN_MS
        rows = np.asarray(episodes, dtype=np.int64)
        return rows, feature[rows]

    def outcomes(self, rows: np.ndarray, latency: int, horizon: int, tick: float) -> tuple[np.ndarray, ...]:
        clocks = self.ts[rows]
        entry, end = clocks + latency, clocks + latency + horizon
        entry_rows = np.searchsorted(self.ts, entry, side='right') - 1
        end_rows = np.searchsorted(self.ts, end, side='right') - 1
        entry_packet = self.messages[np.searchsorted(self.messages, entry, side='right') - 1]
        end_packet = self.messages[np.searchsorted(self.messages, end, side='right') - 1]
        valid = (self.valid[entry_rows] & self.valid[end_rows]
                 & (self.segment[entry_rows] == self.segment[rows]) & (self.segment[end_rows] == self.segment[rows])
                 & (entry - entry_packet <= FRESH_MS) & (end - end_packet <= FRESH_MS))
        next_move = np.searchsorted(self.move_indices, rows, side='right')
        move_rows = np.r_[self.move_indices, len(self.ts) - 1][next_move]
        move_time = self.ts[move_rows]
        same_segment = (next_move < len(self.move_indices)) & (self.segment[move_rows] == self.segment[rows])
        late = valid & same_segment & (move_time <= entry)
        # A move that already happened by arrival cannot be credited to an actionable call.
        direction = np.where(valid & same_segment & (move_time > entry) & (move_time <= end),
                             np.r_[self.move_direction, 0][next_move], 0)
        bid_entry, ask_entry = self.book[entry_rows, :2].T
        bid_end, ask_end = self.book[end_rows, :2].T
        spread_clear = np.where(bid_end > ask_entry + tick * 0.25, 1,
                                np.where(ask_end < bid_entry - tick * 0.25, -1, 0))
        spread_clear = np.where(valid & ~late, spread_clear, 0)
        return direction, spread_clear, late, valid


def wilson(hits: int, n: int) -> float | None:
    if not n:
        return None
    p, z = hits / n, 1.96
    margin = z * math.sqrt(p * (1 - p) / n + z * z / (4 * n * n))
    return (p + z * z / (2 * n) - margin) / (1 + z * z / n)


def rate(n: int, hits: int) -> dict:
    return {'n': n, 'hits': hits, 'hit_rate': hits / n if n else None, 'wilson95_lower': wilson(hits, n)}


def scores(book: Book, rows: np.ndarray, signs: np.ndarray, delay: int, duration: int, tick: float) -> dict:
    y, clear, late, valid = book.outcomes(rows, delay, duration, tick)
    correct = y == signs
    tick_baseline = (book.previous_direction[rows] == y) & (y != 0)
    if not len(rows):
        paired = {'net_hits': 0, 'gain': None, 'winner_only': 0, 'previous_only': 0}
    else:
        gain = correct.astype(int) - tick_baseline.astype(int)
        paired = {'net_hits': int(gain.sum()), 'gain': float(gain.mean()),
                  'winner_only': int((gain == 1).sum()), 'previous_only': int((gain == -1).sum())}
    sides = {label: rate(int((signs == side).sum()), int((correct & (signs == side)).sum()))
             for label, side in (('up', 1), ('down', -1))}
    return {'first_mid_move': rate(len(rows), int(correct.sum())), 'by_predicted_side': sides,
            'first_mid_on_moving': rate(int(np.count_nonzero(y)), int(correct.sum())),
            'previous_mid_on_same_episodes': rate(len(rows), int(tick_baseline.sum())),
            'queue_sign_on_same_episodes': rate(len(rows), int(correct.sum())), 'paired_vs_previous_mid': paired,
            'spread_clear': rate(len(rows), int((clear == signs).sum())),
            'late': int(late.sum()), 'missing': int((~valid).sum()),
            'timeouts': int((valid & ~late & (y == 0)).sum())}


def evaluate(cache: Path) -> dict:
    fit = Book(cache, FIT)
    tick = fit.tick_size()
    fit_count = fit.count
    del fit
    cal = Book(cache, CALIBRATION)
    cal_scores = {}
    eligible = []
    for threshold in THRESHOLDS:
        rows, signs = cal.candidates(cal.feature(tick, threshold, depletion=True))
        result = scores(cal, rows, signs, *PRIMARY, tick)
        cal_scores[threshold] = result
        sides = list(result['by_predicted_side'].values())
        if all(side['n'] >= MIN_CAL_PER_SIDE for side in sides):
            eligible.append((min(side['hit_rate'] for side in sides), result['first_mid_move']['hit_rate'], -threshold))
    threshold = -max(eligible)[2] if eligible else 0.90
    target = cal_scores[threshold]['first_mid_move']['n']
    static_grid = np.unique(np.r_[THRESHOLDS, np.linspace(0.70, 0.995, 50)])
    static_count, static_threshold = min(
        (abs(len(cal.candidates(cal.feature(tick, cutoff, depletion=False))[0]) - target), cutoff)
        for cutoff in static_grid)
    baseline_rows, baseline_signs = cal.candidates(cal.feature(tick, static_threshold, depletion=False))
    result = {'parameters': {'symbol': SYMBOL, 'fit': FIT, 'calibration': CALIBRATION, 'tick': tick,
                            'threshold': threshold, 'calibration_supported': bool(eligible),
                            'matched_budget_queue_threshold': float(static_threshold),
                            'baseline_calibration_count_error': int(static_count), 'cooldown_ms': COOLDOWN_MS,
                            'primary_latency_ms': PRIMARY[0], 'primary_horizon_ms': PRIMARY[1]},
              'fit_messages': fit_count, 'calibration': cal_scores,
              'calibration_queue_baseline': scores(cal, baseline_rows, baseline_signs, *PRIMARY, tick), 'holdout': {}}
    del cal
    for day in TEST:
        book = Book(cache, day)
        rows, signs = book.candidates(book.feature(tick, threshold, depletion=True))
        baseline_rows, baseline_signs = book.candidates(book.feature(tick, static_threshold, depletion=False))
        test = {'messages': book.count, 'bbo_changes': len(book.ts), 'observed': int(book.support.sum()),
                'calls': len(rows), 'queue_budget_calls': len(baseline_rows), 'results': {}}
        for latency in LATENCIES_MS:
            for horizon in HORIZONS_MS:
                test['results'][f'{latency}:{horizon}'] = {'candidate': scores(book, rows, signs, latency, horizon, tick),
                    'queue_budget': scores(book, baseline_rows, baseline_signs, latency, horizon, tick)}
        result['holdout'][day] = test
    return result


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    modes = parser.add_mutually_exclusive_group(required=True)
    modes.add_argument('--extract', type=Path, nargs='+')
    modes.add_argument('--evaluate', type=Path)
    parser.add_argument('--cache-dir', type=Path, required=True)
    args = parser.parse_args()
    if args.extract:
        for archive in args.extract:
            print(json.dumps(extract(archive, args.cache_dir)), flush=True)
    else:
        args.evaluate.write_text(json.dumps(evaluate(args.cache_dir), indent=2, allow_nan=False) + '\n')


if __name__ == '__main__':
    main()
