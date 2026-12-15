#!/usr/bin/env python3
"""Paper test for two-stage SOL spot/perpetual spread entries at 10/15 minutes."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

from sol_profit_exit import DAY, STEP, load

SPOT_FEE = 0.001
SWAP_FEE = 0.0005
SLIP = 0.0002


def pair_result(data, first, second, exit_time, direction, notional=1000.0, slip=SLIP):
    spot, swap = data['spot'], data['swap']
    quantity = math.floor(notional / spot[first] / data['quantity_step']) * data['quantity_step']
    if quantity < data['min_quantity']:
        return None
    # direction 1 is long spot/short swap. Direction -1 is short spot/long swap.
    if direction == 1:
        spot_in, swap_in = spot[first], swap[second]
        spot_out, swap_out = spot[exit_time], swap[exit_time]
        basis_pnl = quantity * ((spot_out - spot_in) + (swap_in - swap_out))
        funding = sum(-quantity * swap[t] * data['funding'][t]
                      for t in data['funding'] if second < t <= exit_time)
    else:
        spot_in, swap_in = spot[first], swap[second]
        spot_out, swap_out = spot[exit_time], swap[exit_time]
        basis_pnl = quantity * ((spot_in - spot_out) + (swap_out - swap_in))
        funding = sum(quantity * swap[t] * data['funding'][t]
                      for t in data['funding'] if second < t <= exit_time)
    fees = quantity * (SPOT_FEE * (spot_in + spot_out) + SWAP_FEE * (swap_in + swap_out))
    friction = quantity * slip * (spot_in + spot_out + swap_in + swap_out)
    return {'first_ms': first, 'second_ms': second, 'exit_ms': exit_time,
            'direction': direction, 'quantity': quantity, 'basis_pnl': basis_pnl,
            'funding_pnl': funding, 'fees': fees, 'slippage': friction,
            'net': basis_pnl + funding - fees - friction,
            'basis_entry_bp': (swap[second] / spot[second] - 1) * 10000,
            'basis_exit_bp': (swap_out / spot_out - 1) * 10000}


def replay(data, hold_minutes, lookback_minutes, threshold_bp, start=None, end=None,
           slip=SLIP, contrarian=True):
    start = data['start'] if start is None else start
    end = data['end'] if end is None else end
    lookback = lookback_minutes * 60_000
    hold = hold_minutes * 60_000
    rows = []
    last_exit = start
    for first in range(start + lookback, end - hold - STEP, STEP):
        second, exit_time = first + STEP, first + STEP + hold
        if first < last_exit or any(t not in data['spot'] or t not in data['swap'] or t not in data['mark']
                                    for t in (first - lookback, first, second, exit_time)):
            continue
        change = (data['swap'][first] / data['spot'][first] -
                  data['swap'][first - lookback] / data['spot'][first - lookback]) * 10000
        if abs(change) < threshold_bp:
            continue
        direction = 1 if (change > 0) == contrarian else -1
        row = pair_result(data, first, second, exit_time, direction, slip=slip)
        if row is None:
            continue
        row['lookback_minutes'] = lookback_minutes
        row['hold_minutes'] = hold_minutes
        row['threshold_bp'] = threshold_bp
        row['basis_change_bp'] = change
        rows.append(row)
        last_exit = exit_time
    equity = 0.0
    peak = drawdown = 0.0
    for row in rows:
        equity += row['net']
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    return {'count': len(rows), 'net_usdt': equity,
            'mean_net_usdt': equity / len(rows) if rows else None,
            'win_rate': sum(row['net'] > 0 for row in rows) / len(rows) if rows else None,
            'gross_basis_usdt': sum(row['basis_pnl'] for row in rows),
            'funding_usdt': sum(row['funding_pnl'] for row in rows),
            'fees_usdt': sum(row['fees'] for row in rows),
            'slippage_usdt': sum(row['slippage'] for row in rows),
            'max_drawdown_usdt': drawdown, 'ledger': rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    data = load(args.out)
    split = data['start'] + 60 * DAY
    results = []
    for hold in (10, 15):
        for threshold in (0.0, 1.0, 2.0, 3.0, 5.0):
            for contrarian in (True, False):
                train = replay(data, hold, hold, threshold, end=split, contrarian=contrarian)
                test = replay(data, hold, hold, threshold, start=split, contrarian=contrarian)
                results.append({'hold_minutes': hold, 'lookback_minutes': hold,
                                'threshold_bp': threshold, 'contrarian': contrarian,
                                'train': {k: v for k, v in train.items() if k != 'ledger'},
                                'test': {k: v for k, v in test.items() if k != 'ledger'}})
    report = {'status': 'paper_research', 'entry_model': 'first leg, five-minute gap, second leg',
              'exit_model': 'both legs closed after 10 or 15 minutes from first leg',
              'costs': {'spot_fee_each': SPOT_FEE, 'swap_fee_each': SWAP_FEE, 'slippage_each': SLIP},
              'limitations': ['Short-spot direction excludes borrow interest and availability',
                              'Five-minute candles approximate both leg fills',
                              'No partial fill or leg failure handling',
                              'The same sample is used only for fixed grid comparison'],
              'coverage': {'start_ms': data['start'], 'split_ms': split, 'end_ms': data['end']},
              'results': results}
    (args.out / 'legged-spread.json').write_text(json.dumps(report, indent=2))
    for result in results:
        print(result['hold_minutes'], result['threshold_bp'], result['contrarian'],
              result['test']['count'], round(result['test']['net_usdt'], 4),
              result['test']['win_rate'])


if __name__ == '__main__':
    main()
