#!/usr/bin/env python3
"""Paper replay for a staged SOL leg with conditional second-leg hedging."""
from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

from sol_profit_exit import DAY, STEP, load

SPOT_FEE = 0.001
SWAP_FEE = 0.0005
SLIP = 0.0002


def leg_cost(price, quantity, fee):
    return quantity * price * (fee + SLIP)


def funding_cash(data, start, end, quantity, swap_short):
    cash = 0.0
    for stamp, rate in data['funding'].items():
        if start < stamp <= end:
            cash += -quantity * data['swap'][stamp] * rate if swap_short else quantity * data['swap'][stamp] * rate
    return cash


def quantity_for(data, price, notional=1000.0):
    quantity = math.floor(notional / price / data['quantity_step']) * data['quantity_step']
    return quantity if quantity >= data['min_quantity'] else 0.0


def standalone(data, first, check, first_leg, quantity):
    if first_leg == 'spot_long':
        gross = quantity * (data['spot'][check] - data['spot'][first])
        fees = leg_cost(data['spot'][first], quantity, SPOT_FEE) + leg_cost(data['spot'][check], quantity, SPOT_FEE)
        funding = 0.0
    else:
        gross = quantity * (data['swap'][first] - data['swap'][check])
        fees = leg_cost(data['swap'][first], quantity, SWAP_FEE) + leg_cost(data['swap'][check], quantity, SWAP_FEE)
        funding = funding_cash(data, first, check, quantity, True)
    return {'gross': gross, 'funding': funding, 'fees': fees, 'net': gross + funding - fees}


def hedged(data, first, second, exit_time, first_leg, quantity):
    if first_leg == 'spot_long':
        gross = quantity * (data['spot'][exit_time] - data['spot'][first])
        fees = leg_cost(data['spot'][first], quantity, SPOT_FEE) + leg_cost(data['spot'][exit_time], quantity, SPOT_FEE)
        gross += quantity * (data['swap'][second] - data['swap'][exit_time])
        fees += leg_cost(data['swap'][second], quantity, SWAP_FEE) + leg_cost(data['swap'][exit_time], quantity, SWAP_FEE)
        funding = funding_cash(data, second, exit_time, quantity, True)
    else:
        gross = quantity * (data['swap'][first] - data['swap'][exit_time])
        fees = leg_cost(data['swap'][first], quantity, SWAP_FEE) + leg_cost(data['swap'][exit_time], quantity, SWAP_FEE)
        gross += quantity * (data['spot'][exit_time] - data['spot'][second])
        fees += leg_cost(data['spot'][second], quantity, SPOT_FEE) + leg_cost(data['spot'][exit_time], quantity, SPOT_FEE)
        funding = funding_cash(data, first, exit_time, quantity, True)
    return {'gross': gross, 'funding': funding, 'fees': fees, 'net': gross + funding - fees}


def replay(data, first_leg, evaluation_minutes, standalone_target=0.0, pair_target=0.0,
           max_hold_hours=24.0, start=None, end=None, force_exit=True):
    start = data['start'] if start is None else start
    end = data['end'] if end is None else end
    evaluation = evaluation_minutes * 60_000
    max_hold = int(max_hold_hours * 3_600_000)
    rows = []
    open_rows = []
    last_exit = start - STEP
    for first in range(start, end - evaluation - STEP, STEP):
        check = first + evaluation
        if first < last_exit or any(t not in data['spot'] or t not in data['swap'] or t not in data['mark']
                                    for t in (first, check)):
            continue
        entry_price = data['spot'][first] if first_leg == 'spot_long' else data['swap'][first]
        quantity = quantity_for(data, entry_price)
        if quantity <= 0:
            continue
        first_result = standalone(data, first, check, first_leg, quantity)
        if first_result['net'] >= standalone_target:
            row = {'first_ms': first, 'check_ms': check, 'exit_ms': check, 'first_leg': first_leg,
                   'outcome': 'first_leg_exit', 'quantity': quantity, 'second_leg': False,
                   'standalone_net': first_result['net'], 'pair_net': None, **first_result}
            rows.append(row)
            last_exit = check
            continue
        second = check
        forced_exit = min(end - STEP, second + max_hold)
        exit_time = None
        pair_result = None
        for candidate in range(second + STEP, forced_exit + STEP, STEP):
            if candidate not in data['spot'] or candidate not in data['swap'] or candidate not in data['mark']:
                break
            current = hedged(data, first, second, candidate, first_leg, quantity)
            if current['net'] >= pair_target:
                exit_time, pair_result = candidate, current
                break
        if exit_time is None:
            if not force_exit:
                open_result = hedged(data, first, second, end - STEP, first_leg, quantity)
                open_rows.append({'first_ms': first, 'check_ms': check, 'exit_ms': end - STEP,
                                  'first_leg': first_leg, 'outcome': 'open_at_end',
                                  'quantity': quantity, 'second_leg': True, **open_result})
                last_exit = end
                break
            exit_time = forced_exit
            if exit_time <= second or any(t not in data['spot'] or t not in data['swap'] for t in (exit_time,)):
                continue
            pair_result = hedged(data, first, second, exit_time, first_leg, quantity)
            outcome = 'forced_exit'
        else:
            outcome = 'hedged_profit_exit'
        rows.append({'first_ms': first, 'check_ms': check, 'exit_ms': exit_time, 'first_leg': first_leg,
                     'outcome': outcome, 'quantity': quantity, 'second_leg': True,
                     'standalone_net': first_result['net'], 'pair_net': pair_result['net'], **pair_result})
        last_exit = exit_time
    pnl = [row['net'] for row in rows]
    open_pnl = [row['net'] for row in open_rows]
    equity = peak = drawdown = 0.0
    for amount in pnl:
        equity += amount
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    first_exits = [row for row in rows if not row['second_leg']]
    hedged_exits = [row for row in rows if row['second_leg']]
    total_net = equity + sum(open_pnl)
    return {'count': len(rows), 'net_usdt': total_net, 'realized_net_usdt': equity,
            'open_net_usdt': sum(open_pnl), 'mean_net_usdt': total_net / (len(rows) + len(open_rows))
            if rows or open_rows else None,
            'win_rate': sum(x > 0 for x in pnl) / len(pnl) if pnl else None,
            'first_leg_exits': len(first_exits), 'hedged_positions': len(hedged_exits),
            'hedged_profit_exits': sum(row['outcome'] == 'hedged_profit_exit' for row in hedged_exits),
            'forced_exits': sum(row['outcome'] == 'forced_exit' for row in hedged_exits),
            'open_positions': len(open_rows), 'force_exit': force_exit,
            'fees_usdt': sum(row['fees'] for row in rows), 'funding_usdt': sum(row['funding'] for row in rows),
            'gross_usdt': sum(row['gross'] for row in rows), 'max_drawdown_usdt': drawdown,
            'ledger': rows}


def replay_conditional(data, first_leg, first_profit_pct=0.30,
                       hedge_trigger_loss_pct=0.30, hedge_profit_pct=0.40,
                       hedge_stop_loss_pct=0.80, max_hold_hours=24.0,
                       force_exit=True, start=None, end=None, cooldown_minutes=0.0):
    """Replay a continuously watched first leg with conditional hedging.

    Percentages are measured against the first leg notional. The first leg is
    closed directly when its net PnL reaches ``first_profit_pct``. It is only
    hedged after its net PnL reaches ``-hedge_trigger_loss_pct``. Once hedged,
    the complete pair is closed at ``hedge_profit_pct`` or ``hedge_stop_loss``.
    This is deliberately sequential and uses only five-minute observations.
    """
    start = data['start'] if start is None else start
    end = data['end'] if end is None else end
    max_hold = int(max_hold_hours * 3_600_000)
    rows, open_rows = [], []
    cooldown = int(cooldown_minutes * 60_000)
    last_exit = start - STEP
    for first in range(start, end - STEP, STEP):
        if first < last_exit + cooldown or any(t not in data['spot'] or t not in data['swap']
                                    or t not in data['mark'] for t in (first,)):
            continue
        entry_price = data['spot'][first] if first_leg == 'spot_long' else data['swap'][first]
        quantity = quantity_for(data, entry_price)
        if quantity <= 0:
            continue
        notional = quantity * entry_price
        first_profit = notional * first_profit_pct / 100.0
        first_loss = notional * hedge_trigger_loss_pct / 100.0
        pair_profit = notional * hedge_profit_pct / 100.0
        pair_stop = notional * hedge_stop_loss_pct / 100.0
        deadline = min(end - STEP, first + max_hold)
        first_exit = None
        first_result = None
        second = None
        pair_result = None
        outcome = None
        for candidate in range(first + STEP, deadline + STEP, STEP):
            if candidate not in data['spot'] or candidate not in data['swap'] or candidate not in data['mark']:
                break
            current = standalone(data, first, candidate, first_leg, quantity)
            if current['net'] >= first_profit:
                first_exit, first_result, outcome = candidate, current, 'first_leg_profit_exit'
                break
            if current['net'] <= -first_loss:
                second = candidate
                break
        if second is None and first_exit is None:
            if not force_exit:
                mark = min(end - STEP, deadline)
                if mark > first:
                    open_result = standalone(data, first, mark, first_leg, quantity)
                    open_rows.append({'first_ms': first, 'check_ms': mark, 'exit_ms': mark,
                                      'first_leg': first_leg, 'outcome': 'first_open_at_end',
                                      'quantity': quantity, 'second_leg': False, **open_result})
                last_exit = end
                break
            first_exit = deadline
            if first_exit <= first:
                continue
            first_result = standalone(data, first, first_exit, first_leg, quantity)
            outcome = 'first_timeout_exit'
        if first_exit is not None:
            rows.append({'first_ms': first, 'check_ms': first_exit, 'exit_ms': first_exit,
                         'first_leg': first_leg, 'outcome': outcome, 'quantity': quantity,
                         'second_leg': False, 'standalone_net': first_result['net'],
                         'pair_net': None, **first_result})
            last_exit = first_exit
            continue
        pair_deadline = min(end - STEP, first + max_hold)
        exit_time = None
        for candidate in range(second + STEP, pair_deadline + STEP, STEP):
            if candidate not in data['spot'] or candidate not in data['swap'] or candidate not in data['mark']:
                break
            current = hedged(data, first, second, candidate, first_leg, quantity)
            if current['net'] >= pair_profit:
                exit_time, pair_result, outcome = candidate, current, 'hedged_profit_exit'
                break
            if current['net'] <= -pair_stop:
                exit_time, pair_result, outcome = candidate, current, 'hedged_stop_exit'
                break
        if exit_time is None:
            if not force_exit:
                mark = min(end - STEP, pair_deadline)
                if mark > second:
                    open_result = hedged(data, first, second, mark, first_leg, quantity)
                    open_rows.append({'first_ms': first, 'check_ms': second, 'exit_ms': mark,
                                      'first_leg': first_leg, 'outcome': 'hedge_open_at_end',
                                      'quantity': quantity, 'second_leg': True, **open_result})
                last_exit = end
                break
            exit_time = pair_deadline
            if exit_time <= second:
                continue
            pair_result = hedged(data, first, second, exit_time, first_leg, quantity)
            outcome = 'hedged_timeout_exit'
        rows.append({'first_ms': first, 'check_ms': second, 'exit_ms': exit_time,
                     'first_leg': first_leg, 'outcome': outcome, 'quantity': quantity,
                     'second_leg': True, 'standalone_net': standalone(data, first, second,
                                                                       first_leg, quantity)['net'],
                     'pair_net': pair_result['net'], **pair_result})
        last_exit = exit_time
    pnl = [row['net'] for row in rows]
    open_pnl = [row['net'] for row in open_rows]
    equity = peak = drawdown = 0.0
    for amount in pnl:
        equity += amount
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    first_exits = [row for row in rows if not row['second_leg']]
    hedged_exits = [row for row in rows if row['second_leg']]
    total = equity + sum(open_pnl)
    return {'count': len(rows), 'net_usdt': total, 'realized_net_usdt': equity,
            'open_net_usdt': sum(open_pnl),
            'mean_net_usdt': total / (len(rows) + len(open_rows)) if rows or open_rows else None,
            'win_rate': sum(x > 0 for x in pnl) / len(pnl) if pnl else None,
            'first_leg_exits': len(first_exits), 'hedged_positions': len(hedged_exits),
            'first_leg_profit_exits': sum(r['outcome'] == 'first_leg_profit_exit' for r in first_exits),
            'first_leg_timeout_exits': sum(r['outcome'] == 'first_timeout_exit' for r in first_exits),
            'hedged_profit_exits': sum(r['outcome'] == 'hedged_profit_exit' for r in hedged_exits),
            'hedged_stop_exits': sum(r['outcome'] == 'hedged_stop_exit' for r in hedged_exits),
            'hedged_timeout_exits': sum(r['outcome'] == 'hedged_timeout_exit' for r in hedged_exits),
            'open_positions': len(open_rows), 'force_exit': force_exit,
            'fees_usdt': sum(row['fees'] for row in rows), 'funding_usdt': sum(row['funding'] for row in rows),
            'gross_usdt': sum(row['gross'] for row in rows), 'max_drawdown_usdt': drawdown,
            'ledger': rows, 'open_ledger': open_rows}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    data = load(args.out)
    split = data['start'] + 60 * DAY
    results = []
    for first_leg in ('spot_long', 'swap_short'):
        for evaluation in (10, 15):
            for standalone_target in (0.0, 1.0):
                for pair_target in (0.0, 1.0, 3.0):
                    for max_hold in (4.0, 24.0, 72.0):
                        train = replay(data, first_leg, evaluation, standalone_target, pair_target,
                                       max_hold, end=split)
                        test = replay(data, first_leg, evaluation, standalone_target, pair_target,
                                      max_hold, start=split)
                        results.append({'first_leg': first_leg, 'evaluation_minutes': evaluation,
                                        'standalone_target': standalone_target, 'pair_target': pair_target,
                                        'max_hold_hours': max_hold,
                                        'train': {k: v for k, v in train.items() if k != 'ledger'},
                                        'test': {k: v for k, v in test.items() if k != 'ledger'}})
    positive = [x for x in results if x['test']['net_usdt'] > 0]
    both = [x for x in results if x['train']['net_usdt'] > 0 and x['test']['net_usdt'] > 0]
    best = max(results, key=lambda x: x['test']['net_usdt'])
    conditional_results = []
    for first_leg in ('spot_long', 'swap_short'):
        for first_profit_pct in (0.30, 0.50, 1.00):
            for hedge_trigger_loss_pct in (0.30, 0.50, 0.80):
                for hedge_profit_pct in (0.40, 0.60, 1.00):
                    for hedge_stop_loss_pct in (0.80, 1.20, 2.00):
                        for max_hold in (4.0, 24.0, 72.0):
                            train = replay_conditional(
                                data, first_leg, first_profit_pct, hedge_trigger_loss_pct,
                                hedge_profit_pct, hedge_stop_loss_pct, max_hold, end=split)
                            test = replay_conditional(
                                data, first_leg, first_profit_pct, hedge_trigger_loss_pct,
                                hedge_profit_pct, hedge_stop_loss_pct, max_hold, start=split)
                            conditional_results.append({
                                'first_leg': first_leg,
                                'first_profit_pct': first_profit_pct,
                                'hedge_trigger_loss_pct': hedge_trigger_loss_pct,
                                'hedge_profit_pct': hedge_profit_pct,
                                'hedge_stop_loss_pct': hedge_stop_loss_pct,
                                'max_hold_hours': max_hold,
                                'train': {k: v for k, v in train.items() if k not in ('ledger', 'open_ledger')},
                                'test': {k: v for k, v in test.items() if k not in ('ledger', 'open_ledger')},
                            })
    conditional_positive = [x for x in conditional_results if x['test']['net_usdt'] > 0]
    conditional_both = [x for x in conditional_results
                        if x['train']['net_usdt'] > 0 and x['test']['net_usdt'] > 0]
    conditional_best = max(conditional_results, key=lambda x: x['test']['net_usdt'])
    report = {'status': 'paper_research', 'costs': {'spot_fee_each': SPOT_FEE, 'swap_fee_each': SWAP_FEE,
                                                     'slippage_each': SLIP},
              'coverage': {'start_ms': data['start'], 'split_ms': split, 'end_ms': data['end']},
              'grid_rows': len(results), 'positive_test_count': len(positive),
              'positive_train_and_test_count': len(both), 'best_test': best, 'results': results,
              'conditional_rule': {
                  'percent_base': 'first_leg_entry_notional',
                  'meaning': 'first leg exits at profit; hedge only after loss; pair has take-profit and stop-loss',
                  'grid_rows': len(conditional_results),
                  'positive_test_count': len(conditional_positive),
                  'positive_train_and_test_count': len(conditional_both),
                  'best_test': conditional_best,
                  'results': conditional_results,
              },
              'limitations': ['First leg is marked at five-minute candle open',
                              'Second-leg timeout, partial fill and failed cancel are not simulated',
                              'Short spot requires borrow availability and interest, which are not included',
                              'A forced exit is included in net PnL and not counted as profitable']}
    (args.out / 'adaptive-hedge.json').write_text(json.dumps(report, indent=2))
    print('grid rows', len(results), 'positive test', len(positive),
          'positive train and test', len(both))
    print('best test', best['first_leg'], best['evaluation_minutes'], best['standalone_target'],
          best['pair_target'], best['max_hold_hours'], best['test']['net_usdt'])
    print('conditional rows', len(conditional_results), 'positive test', len(conditional_positive),
          'positive train and test', len(conditional_both))
    print('conditional best', conditional_best['first_leg'], conditional_best['first_profit_pct'],
          conditional_best['hedge_trigger_loss_pct'], conditional_best['hedge_profit_pct'],
          conditional_best['hedge_stop_loss_pct'], conditional_best['max_hold_hours'],
          conditional_best['test']['net_usdt'])


if __name__ == '__main__':
    main()
