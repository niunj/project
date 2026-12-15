#!/usr/bin/env python3
"""SOL spot/short-perpetual paper replay with a net-profit exit and delayed fills."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
import hashlib
import json
import math
from pathlib import Path
import statistics
import time

from carry_arbitrage import request, net_result, settled_funding

STEP = 300_000
DAY = 86_400_000


def download_series(directory, name, start, end):
    path = directory / (name + '.json')
    rows = {int(r[0]): r for r in json.loads(path.read_text())} if path.exists() else {}
    cursor = min(rows) if rows else end + STEP
    endpoint = '/api/v5/market/history-mark-price-candles' if name == 'mark' else '/api/v5/market/history-candles'
    symbol = 'SOL-USDT' if name == 'spot' else 'SOL-USDT-SWAP'
    pages = 0
    while cursor > start:
        page = request(endpoint, {'instId': symbol, 'bar': '5m', 'limit': 100 if name == 'mark' else 300, 'after': cursor})
        if not page:
            break
        oldest = min(int(row[0]) for row in page)
        if oldest >= cursor:
            raise ValueError('Nonadvancing pagination')
        for row in page:
            if start <= int(row[0]) <= end and row[-1] == '1':
                rows[int(row[0])] = row
        cursor = oldest
        pages += 1
        checkpoint = path.with_suffix('.json.tmp')
        checkpoint.write_text(json.dumps([rows[t] for t in sorted(rows)]))
        checkpoint.replace(path)
        if pages % 50 == 0:
            print(name, len(rows), 'bars', flush=True)
        time.sleep(0.12)
    print(name, len(rows), 'complete', flush=True)


def collect(directory):
    meta_path = directory / 'metadata.json'
    if not meta_path.exists():
        meta = {'funding': request('/api/v5/public/funding-rate-history', {'instId': 'SOL-USDT-SWAP', 'limit': 400}),
                'spot_spec': request('/api/v5/public/instruments', {'instType': 'SPOT', 'instId': 'SOL-USDT'}),
                'swap_spec': request('/api/v5/public/instruments', {'instType': 'SWAP', 'instId': 'SOL-USDT-SWAP'})}
        meta_path.write_text(json.dumps(meta))
    meta = json.loads(meta_path.read_text())
    events = settled_funding(meta['funding'])
    end = events[-1][0]
    start = max(events[0][0], end - 90 * DAY)
    with ThreadPoolExecutor(max_workers=3) as pool:
        list(pool.map(lambda name: download_series(directory, name, start, end), ('spot', 'swap', 'mark')))


def load(directory):
    series = {}
    for name in ('spot', 'swap', 'mark'):
        rows = json.loads((directory / (name + '.json')).read_text())
        series[name] = {int(row[0]): float(row[1]) for row in rows}
        if len(series[name]) != len(rows):
            raise ValueError('Duplicate candle timestamp')
        if any(not math.isfinite(px) or px <= 0 for px in series[name].values()):
            raise ValueError('Invalid price')
    meta = json.loads((directory / 'metadata.json').read_text())
    series['funding'] = dict(settled_funding(meta['funding']))
    series['end'] = max(series['funding'])
    series['start'] = max(min(series['funding']), series['end'] - 90 * DAY)
    for stamp in range(series['start'], series['end'] + STEP, STEP):
        if any(stamp not in series[k] for k in ('spot', 'swap', 'mark')):
            raise ValueError(f'Incomplete price coverage at {stamp}; refusing to hide open-position gaps')
    # SOL currently has an eight-hour schedule. Reject historical gaps or changed
    # intervals for explicit review rather than silently omitting cash flows.
    events = sorted(t for t in series['funding'] if series['start'] <= t <= series['end'])
    if not events or events[0] != series['start'] or events[-1] != series['end']:
        raise ValueError('Funding history must bracket the full price window')
    if any(b - a != 8 * 3_600_000 for a, b in zip(events, events[1:])):
        raise ValueError('Funding schedule changed or history is incomplete')
    spec = meta['swap_spec'][0]
    if spec['ctValCcy'] != 'SOL':
        raise ValueError('Expected linear SOL contract')
    series['quantity_step'] = float(spec['ctVal']) * float(spec['lotSz'])
    series['min_quantity'] = max(float(meta['spot_spec'][0]['minSz']), float(spec['ctVal']) * float(spec['minSz']))
    return series


def simulate(data, start=None, end=None, slip=0.0002, delay_steps=1, target=0.0,
             stop_loss=None, max_hold_hours=None):
    start = data['start'] if start is None else start
    end = data['end'] if end is None else end
    spot, swap, mark = data['spot'], data['swap'], data['mark']
    realized = 0.0
    position = None
    pending = ('enter', start + delay_steps * STEP)
    ledger, curve = [], []
    peak, drawdown = 2000.0, 0.0
    margin_breaches = 0
    max_hold = 0.0
    entry_count = 0
    costs = None
    for stamp in range(start, end + STEP, STEP):
        is_settlement = stamp in data['funding']
        if position is not None and is_settlement:
            position['funding'] += position['quantity'] * mark[stamp] * data['funding'][stamp]
        # Avoid ambiguous execution exactly at funding assessment boundaries.
        if pending and stamp >= pending[1] and not is_settlement:
            action = pending[0]
            pending = None
            if action == 'enter':
                budget = min(1000.0, (2000.0 + realized) / 2.01)
                step = data['quantity_step']
                quantity = math.floor(budget / spot[stamp] / step) * step
                if quantity >= data['min_quantity']:
                    position = {'entry_ms': stamp, 'spot_in': spot[stamp], 'swap_in': swap[stamp],
                                'quantity': quantity, 'funding': 0.0, 'collateral': budget}
                    entry_count += 1
            else:
                costs = net_result(position['quantity'], position['spot_in'], position['swap_in'],
                                   spot[stamp], swap[stamp], position['funding'], slip=slip)
                realized += costs['net']
                held = (stamp - position['entry_ms']) / 3_600_000
                max_hold = max(max_hold, held)
                ledger.append({**position, 'exit_ms': stamp, 'spot_out': spot[stamp], 'swap_out': swap[stamp],
                               'held_hours': held, **costs})
                position = None
                pending = ('enter', stamp + delay_steps * STEP)
        open_net = 0.0
        if position is not None:
            costs = net_result(position['quantity'], position['spot_in'], position['swap_in'],
                               spot[stamp], swap[stamp], position['funding'], slip=slip)
            open_net = costs['net']
            held = (stamp - position['entry_ms']) / 3_600_000
            max_hold = max(max_hold, held)
            margin = position['collateral'] + position['quantity'] * (position['swap_in'] - mark[stamp]) + position['funding']
            margin -= position['quantity'] * position['swap_in'] * (0.0005 + slip)
            if margin <= 0.05 * position['quantity'] * mark[stamp]:
                margin_breaches += 1
            stop_hit = stop_loss is not None and open_net <= stop_loss
            target_hit = open_net >= target
            time_hit = max_hold_hours is not None and held >= max_hold_hours
            if pending is None and (target_hit or stop_hit or time_hit):
                position['exit_signal_ms'] = stamp
                position['exit_signal_net'] = open_net
                position['exit_signal_reason'] = ('stop_loss' if stop_hit else
                                                  'take_profit' if target_hit else 'max_hold')
                pending = ('exit', stamp + delay_steps * STEP)
        equity = 2000.0 + realized + open_net
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
        curve.append({'ts': stamp, 'equity_after_exit_costs': equity, 'realized_net': realized, 'open_net': open_net})
    result = {'start_ms': start, 'end_ms': end, 'slip_bp_per_leg': slip * 10000,
              'delay_minutes': delay_steps * 5, 'target_net_usdt': target, 'stop_loss_net_usdt': stop_loss,
              'max_hold_hours': max_hold_hours,
              'entries': entry_count,
              'closed': len(ledger), 'closed_win_rate': sum(r['net'] > 0 for r in ledger) / len(ledger) if ledger else None,
              'realized_net_usdt': realized, 'open_net_after_exit_costs': curve[-1]['open_net'],
              'total_net_usdt': curve[-1]['equity_after_exit_costs'] - 2000,
              'return_on_2000_pct': (curve[-1]['equity_after_exit_costs'] / 2000 - 1) * 100,
              'max_drawdown_usdt': drawdown, 'max_hold_hours_including_open': max_hold,
              'median_closed_hold_hours': statistics.median(r['held_hours'] for r in ledger) if ledger else None,
              'margin_proxy_breach_bars': margin_breaches,
              'open_position': position,
              'all_positions_funding': sum(r['funding'] for r in ledger) + (position['funding'] if position else 0),
              'all_positions_basis_pnl': sum(r['basis_pnl'] for r in ledger) + (costs['basis_pnl'] if position else 0),
              'all_positions_fees': sum(r['fees'] for r in ledger) + (costs['fees'] if position else 0),
              'all_positions_slippage': sum(r['slippage'] for r in ledger) + (costs['slippage'] if position else 0)}
    return result, ledger, curve


def save_csv(path, rows):
    if not rows:
        path.unlink(missing_ok=True)
        return
    if rows:
        with path.open('w', newline='') as file:
            writer = csv.DictWriter(file, fieldnames=list(rows[0]))
            writer.writeheader()
            writer.writerows(rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--collect', action='store_true')
    args = parser.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    if args.collect:
        collect(args.out)
    data = load(args.out)
    cases = [('base', {}), ('higher_cost', {'slip': 0.0005}), ('slower_exit', {'delay_steps': 2}),
             ('net_target_1', {'target': 1.0}), ('net_target_3', {'target': 3.0}),
             ('hold_to_end', {'target': 1_000_000_000.0})]
    # Fixed risk grid, declared before reading results. It is a sensitivity study,
    # not a parameter selection based on the same sample.
    for target in (1.0, 3.0, 5.0):
        for stop_loss in (-1.0, -3.0, -5.0):
            cases.append((f'tp_{target:g}_sl_{abs(stop_loss):g}',
                          {'target': target, 'stop_loss': stop_loss}))
    results = []
    for name, options in cases:
        result, ledger, curve = simulate(data, **options)
        result['case'] = name
        results.append(result)
        save_csv(args.out / (name + '-ledger.csv'), ledger)
        save_csv(args.out / (name + '-equity.csv'), curve)
    # Consecutive, disjoint 30-day account experiments expose entry-date sensitivity.
    for i in range(3):
        start = data['start'] + i * 30 * DAY
        end = min(start + 30 * DAY - STEP, data['end'])
        result, _, _ = simulate(data, start=start, end=end)
        result['case'] = f'block_{i + 1}'
        results.append(result)
    hashes = {name: hashlib.sha256((args.out / (name + '.json')).read_bytes()).hexdigest()
              for name in ('metadata', 'spot', 'swap', 'mark')}
    report = {'status': 'paper_research', 'bar_minutes': 5, 'initial_capital_usdt': 2000,
              'max_spot_notional_usdt': 1000, 'spot_fee': 0.001, 'swap_fee': 0.0005,
              'assumptions': ['Spot fees valued in USDT', 'Simultaneous legs use separate candle opens',
                              'Funding mark uses five-minute mark candle open', 'Full fees and friction reserved for open positions',
                              'Current contract quantity increments applied to history',
                              '5% margin proxy is a diagnostic, not actual exchange liquidation modelling',
                              'Same sample used for sensitivity scenarios, no optimized parameter selected',
                              'Stop and take-profit levels are net PnL in USDT after estimated exit costs',
                              'Every closed position is followed by a new entry at the next eligible five-minute point'],
              'raw_sha256': hashes, 'results': results}
    (args.out / 'report.json').write_text(json.dumps(report, indent=2))
    for r in results:
        print(r['case'], 'closed', r['closed'], 'net', round(r['total_net_usdt'], 4),
              'open', round(r['open_net_after_exit_costs'], 4), 'max hold hours', round(r['max_hold_hours_including_open'], 2))


if __name__ == '__main__':
    main()
