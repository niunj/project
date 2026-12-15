#!/usr/bin/env python3
"""Frozen SOL take-profit/stop-loss/max-hold grid with chronological holdout."""
from __future__ import annotations

import argparse
import json
from pathlib import Path

from sol_profit_exit import DAY, load, simulate


def basis_summary(data):
    values = [(data['swap'][stamp] / data['spot'][stamp] - 1.0) * 10000.0
              for stamp in range(data['start'], data['end'] + 300_000, 300_000)]
    values.sort()
    return {'count': len(values), 'min_bp': min(values), 'max_bp': max(values),
            'median_bp': values[len(values) // 2], 'mean_bp': sum(values) / len(values),
            'nonnegative_count': sum(value >= 0.0 for value in values)}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    data = load(args.out)
    split = data['start'] + 60 * DAY
    targets = (0.0, 1.0, 3.0, 5.0, 8.0, 12.0, 20.0)
    stops = (-5.0, -8.0, -12.0, -20.0, -30.0)
    holds = (0.5, 1.0, 2.0, 4.0, 8.0, 12.0, 24.0, 48.0, 72.0)
    rows = []
    for target in targets:
        for stop in stops:
            for hold in holds:
                train, _, _ = simulate(data, end=split, target=target, stop_loss=stop,
                                       max_hold_hours=hold)
                test, _, _ = simulate(data, start=split, target=target, stop_loss=stop,
                                      max_hold_hours=hold)
                rows.append({'target': target, 'stop_loss': stop, 'max_hold_hours': hold,
                             'train': train, 'test': test})
    positive_test = [row for row in rows if row['test']['total_net_usdt'] > 0]
    positive_both = [row for row in rows if row['train']['total_net_usdt'] > 0
                     and row['test']['total_net_usdt'] > 0]
    best_test = max(rows, key=lambda row: row['test']['total_net_usdt'])
    report = {'status': 'paper_research', 'interpretation': 'every five minutes, one hedge at a time',
              'coverage': {'start_ms': data['start'], 'split_ms': split, 'end_ms': data['end'],
                           'train_days': 60, 'test_days': 30},
              'grid': {'targets_net_usdt': targets, 'stop_losses_net_usdt': stops,
                       'max_hold_hours': holds, 'rows': len(rows)},
              'basis_summary_bp': basis_summary(data),
              'positive_test_count': len(positive_test), 'positive_train_and_test_count': len(positive_both),
              'best_test': best_test, 'rows': rows}
    (args.out / 'parameter-grid.json').write_text(json.dumps(report, indent=2))
    print('grid rows', len(rows), 'positive test', len(positive_test),
          'positive train and test', len(positive_both))
    print('best test', best_test['target'], best_test['stop_loss'], best_test['max_hold_hours'],
          best_test['test']['total_net_usdt'])
    print('basis bp', report['basis_summary_bp'])


if __name__ == '__main__':
    main()
