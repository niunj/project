#!/usr/bin/env python3
"""Public-data cash-and-carry screening. Candle fills are research proxies."""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor
import csv
from datetime import datetime, timezone
import hashlib
import json
import math
from pathlib import Path
import time
import urllib.parse
import urllib.request

MINUTE = 60_000
BASE = "https://openapi.okx.com"
ASSETS = ("BTC", "ETH", "SOL")


def request(path, params):
    url = BASE + path + "?" + urllib.parse.urlencode(params)
    for attempt in range(4):
        try:
            req = urllib.request.Request(url, headers={"User-Agent": "Mozilla/5.0"})
            with urllib.request.urlopen(req, timeout=30) as response:
                payload = json.load(response)
            if payload.get("code") != "0":
                raise ValueError(f"{url}: {payload.get('code')} {payload.get('msg')}")
            return payload["data"]
        except (OSError, ValueError):
            if attempt == 3:
                raise
            time.sleep(1 + attempt)


def candles(symbol, start, end):
    rows = {}
    cursor = end
    while cursor > start:
        page = request("/api/v5/market/history-candles",
                       {"instId": symbol, "bar": "1m", "limit": 300, "after": cursor})
        if not page:
            break
        oldest = min(int(row[0]) for row in page)
        if oldest >= cursor:
            raise ValueError("Historical candle pagination did not advance")
        for row in page:
            stamp = int(row[0])
            if start <= stamp < end and row[8] == "1":
                rows[stamp] = row
        cursor = oldest
        time.sleep(0.15)
    return [rows[stamp] for stamp in sorted(rows)]


def collect(asset, start, end, output):
    spot, swap = asset + "-USDT", asset + "-USDT-SWAP"
    data = {"asset": asset, "source": BASE, "requested_start": start, "requested_end": end,
            "collected_at": datetime.now(timezone.utc).isoformat(),
            "spot": candles(spot, start, end), "swap": candles(swap, start, end),
            "funding": request("/api/v5/public/funding-rate-history", {"instId": swap, "limit": 100}),
            "instrument": request("/api/v5/public/instruments", {"instType": "SWAP", "instId": swap})}
    path = output / (asset + "-raw.json")
    path.write_text(json.dumps(data, ensure_ascii=False), encoding="utf-8")
    print(f"{asset}: {len(data['spot'])} spot bars, {len(data['swap'])} swap bars", flush=True)
    return data


def net_result(quantity, spot_in, swap_in, spot_out, swap_out, funding_cash,
               spot_fee=0.001, swap_fee=0.0005, slip=0.0002):
    prices = (spot_in, swap_in, spot_out, swap_out)
    if not all(math.isfinite(x) and x > 0 for x in (*prices, quantity)):
        raise ValueError("Expected finite positive prices and quantity")
    if not all(math.isfinite(x) and x >= 0 for x in (spot_fee, swap_fee, slip)):
        raise ValueError("Costs must be finite and nonnegative")
    if not math.isfinite(funding_cash):
        raise ValueError("Funding cash must be finite")
    gross = quantity * (spot_out - spot_in + swap_in - swap_out)
    fees = quantity * (spot_fee * (spot_in + spot_out) + swap_fee * (swap_in + swap_out))
    slippage = quantity * slip * sum(prices)
    return {"basis_pnl": gross, "funding_pnl": funding_cash, "fees": fees,
            "slippage": slippage, "net": gross + funding_cash - fees - slippage}


def settled_funding(data):
    events = {}
    for row in data:
        stamp = int(row["fundingTime"])
        # An empty realized value is not a settled payment.
        if row.get("realizedRate", "") == "":
            continue
        rate = float(row["realizedRate"])
        if not math.isfinite(rate):
            raise ValueError("Nonfinite realized funding")
        if stamp in events and events[stamp] != rate:
            raise ValueError("Conflicting funding records")
        events[stamp] = rate
    return sorted(events.items())


def expected_funding(events, decision, entry, exit_time):
    past = [(stamp, rate) for stamp, rate in events if stamp < decision]
    if len(past) < 2:
        return 0.0
    last, rate = past[-1]
    interval = last - past[-2][0]
    if interval <= 0 or decision - last > interval:
        return 0.0
    count = max(0, (exit_time - last) // interval - (entry - last) // interval)
    return count * rate


def replay(data, hold, slip, notional=1000.0, spot_fee=0.001, swap_fee=0.0005,
           basis_convergence=False, safety_margin=0.0):
    spot = {int(row[0]): float(row[1]) for row in data["spot"]}
    swap = {int(row[0]): float(row[1]) for row in data["swap"]}
    events = settled_funding(data["funding"])
    rows = []
    skipped = 0
    # Fixed, nonoverlapping entries. The one-minute gap is a reaction-delay proxy.
    for decision in range(data["requested_start"], data["requested_end"] - (hold + 1) * MINUTE,
                          (hold + 1) * MINUTE):
        entry, exit_time = decision + MINUTE, decision + (hold + 1) * MINUTE
        stamps = range(entry, exit_time + MINUTE, MINUTE)
        if any(stamp not in spot or stamp not in swap for stamp in stamps):
            skipped += 1
            continue
        # Funding history must bracket the whole holding window.
        if not events or entry < events[0][0] or exit_time > events[-1][0]:
            skipped += 1
            continue
        if any(stamp in (entry, exit_time) for stamp, _ in events):
            skipped += 1
            continue
        quantity = notional / spot[entry]
        cash = sum(quantity * swap[stamp] * rate for stamp, rate in events if entry < stamp < exit_time)
        result = net_result(quantity, spot[entry], swap[entry], spot[exit_time], swap[exit_time], cash,
                            spot_fee=spot_fee, swap_fee=swap_fee, slip=slip)
        forecast = expected_funding(events, decision, entry, exit_time)
        # A cost-aware entry rule. Future basis convergence is not assumed by default.
        # There are two spot and two swap fills, plus one slippage allowance per fill.
        cost_hurdle = 2 * spot_fee + 2 * swap_fee + 4 * slip
        basis = swap[entry] / spot[entry] - 1.0
        # When enabled, treat only the currently positive basis as a bounded
        # convergence-to-zero opportunity. This is an optimistic upper bound,
        # not a guarantee that the basis will converge during the holding window.
        basis_edge = max(0.0, basis) if basis_convergence else 0.0
        expected_edge = forecast + basis_edge - cost_hurdle - safety_margin
        selected = expected_edge > 0
        rows.append({"asset": data["asset"], "hold_minutes": hold, "slip_bp": slip * 10000,
                     "entry_ms": entry, "exit_ms": exit_time, "quantity": quantity,
                     "selected": selected, "forecast_funding_bp": forecast * 10000,
                     "basis_entry_bp": basis * 10000,
                     "basis_edge_to_zero_bp": basis_edge * 10000,
                     "basis_convergence_gate": basis_convergence,
                     "safety_margin_bp": safety_margin * 10000,
                     "cost_hurdle_bp": cost_hurdle * 10000,
                     "expected_edge_bp": expected_edge * 10000, **result})
    return rows, skipped


def summary(rows):
    pnl = [row["net"] for row in rows]
    equity = peak = drawdown = 0.0
    for amount in pnl:
        equity += amount
        peak = max(peak, equity)
        drawdown = max(drawdown, peak - equity)
    return {"count": len(rows), "net_usdt": sum(pnl),
            "mean_net_usdt": sum(pnl) / len(pnl) if pnl else None,
            "win_rate": sum(x > 0 for x in pnl) / len(pnl) if pnl else None,
            "funding_usdt": sum(row["funding_pnl"] for row in rows),
            "fees_usdt": sum(row["fees"] for row in rows),
            "slippage_usdt": sum(row["slippage"] for row in rows),
            "selected_count": sum(row.get("selected", False) for row in rows),
            "selected_mean_edge_bp": (sum(row["expected_edge_bp"] for row in rows if row.get("selected")) /
                                       sum(row.get("selected", False) for row in rows)
                                       if any(row.get("selected") for row in rows) else None),
            "settled_max_drawdown_usdt": drawdown}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--days", type=int, default=3)
    parser.add_argument("--offline", action="store_true")
    parser.add_argument("--assets", default=",".join(ASSETS),
                        help="comma-separated OKX base assets, for example BTC,ETH,SOL,ETC,XRP,DOGE")
    args = parser.parse_args()
    if not 1 <= args.days <= 7:
        parser.error("days must be between 1 and 7")
    assets = tuple(dict.fromkeys(asset.strip().upper() for asset in args.assets.split(",") if asset.strip()))
    if not assets:
        parser.error("assets must contain at least one symbol")
    args.out.mkdir(parents=True, exist_ok=True)
    if args.offline:
        datasets = [json.loads((args.out / (asset + "-raw.json")).read_text()) for asset in assets]
    else:
        end = int(time.time() * 1000) // MINUTE * MINUTE
        start = end - args.days * 1440 * MINUTE
        with ThreadPoolExecutor(max_workers=3) as pool:
            datasets = list(pool.map(lambda asset: collect(asset, start, end, args.out), assets))
    # OKX regular-user level 1 published rates. Maker pricing is the first
    # cost lever; taker stays as the conservative scenario.
    fee_scenarios = (("maker", 0.0008, 0.0002), ("taker", 0.001, 0.0005))
    results, ledger = [], []
    for data in datasets:
        for hold in (5, 10, 60, 480, 1440, 4320):
            for slip in (0.0002, 0.0005):
                for fee_name, spot_fee, swap_fee in fee_scenarios:
                    rows, skipped = replay(data, hold, slip, spot_fee=spot_fee, swap_fee=swap_fee)
                    for row in rows:
                        row["fee_scenario"] = fee_name
                    ledger.extend(rows)
                    basis_rows, _ = replay(data, hold, slip, spot_fee=spot_fee, swap_fee=swap_fee,
                                           basis_convergence=True, safety_margin=0.0005)
                    results.append({"asset": data["asset"], "hold_minutes": hold,
                                    "slip_bp_per_leg": slip * 10000,
                                    "fee_scenario": fee_name,
                                    "spot_fee_bp_per_leg": spot_fee * 10000,
                                    "swap_fee_bp_per_leg": swap_fee * 10000,
                                    "excluded_windows": skipped,
                                    "fixed_entry_benchmark": summary(rows),
                                    "funding_hurdle_rule": summary([r for r in rows if r["selected"]]),
                                    "basis_cost_gate_rule": summary([r for r in basis_rows if r["selected"]]),
                                    "basis_gate": {"assumption": "positive basis converges to zero",
                                                   "safety_margin_bp": 5.0}})
    report = {"status": "research_only", "fill_model": "synchronized minute opens plus per-leg cost allowance",
              "limitations": ["Candle opens do not prove executable bid/ask or depth",
                              "Funding uses swap open as mark-price proxy",
                              "No partial fills, liquidation, contract rounding or exchange outage simulation",
                              "Horizon comparisons share market observations and are not independent trials",
                              "Each trial resets spot notional; summed PnL is not a fixed-capital account curve",
                              "Spot fees are valued in quote currency; fee currency and quantity rounding require fill replay",
                              "Basis gate treats positive entry basis as fully converging; the basis can widen instead",
                              "Maker fills assume resting orders are filled; queue position and adverse selection are not modeled"],
              "assumptions": {"fee_scenarios": {"maker": {"spot_fee_per_leg": 0.0008, "swap_fee_per_leg": 0.0002},
                                                "taker": {"spot_fee_per_leg": 0.001, "swap_fee_per_leg": 0.0005}},
                              "fee_tier": "OKX regular user level 1 published rates",
                              "spot_notional_usdt": 1000, "reaction_delay_minutes": 1,
                              "quantity": "equal underlying quantity on spot and swap"},
              "coverage": [{"asset": d["asset"], "start": d["requested_start"], "end": d["requested_end"],
                            "spot_bars": len(d["spot"]), "swap_bars": len(d["swap"]),
                            "funding_records": len(settled_funding(d["funding"]))} for d in datasets],
              "raw_sha256": {asset: hashlib.sha256((args.out / (asset + "-raw.json")).read_bytes()).hexdigest()
                             for asset in assets},
              "results": results}
    (args.out / "report.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    if ledger:
        with (args.out / "ledger.csv").open("w", newline="") as file:
            writer = csv.DictWriter(file, fieldnames=list(ledger[0]))
            writer.writeheader()
            writer.writerows(ledger)
    print(json.dumps(results, indent=2))


if __name__ == "__main__":
    main()
