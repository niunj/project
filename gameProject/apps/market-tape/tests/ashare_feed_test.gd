extends SceneTree

const AShare := preload("res://data/ashare_feed.gd")

var failures: Array[String] = []


func _initialize() -> void:
	call_deferred("_run")


func _run() -> void:
	_expect(AShare.canonical_symbol(" 600519.sh ") == "SH.600519", "Shanghai symbol")
	_expect(AShare.canonical_symbol("SZ.000001") == "SZ.000001", "Shenzhen symbol")
	_expect(AShare.canonical_symbol("US.AAPL").is_empty(), "Reject other markets")
	_expect(AShare.canonical_symbol("600519").is_empty(), "Require exchange suffix")
	var adapter := AShare.new()
	root.add_child(adapter)
	var seen_trades: Array[Dictionary] = []
	var seen_books: Array[Dictionary] = []
	var seen_history: Array[Dictionary] = []
	adapter.trade_received.connect(seen_trades.append)
	adapter.quote_received.connect(seen_books.append)
	adapter.history_completed.connect(seen_history.append)

	adapter.start("US.AAPL")
	_expect(not adapter.is_streaming and seen_history.size() == 1 and not seen_history[0].ok,
		"Invalid market must fail before starting the bridge")
	seen_history.clear()
	adapter.stop()

	# Actual non-blocking pipe with a deterministic SDK-message boundary.
	adapter._program = "python" if OS.get_name() == "Windows" else "python3"
	adapter._script = """
import json
import sys
import time
events = [
    {"event":"ready","book":True},
    {"event":"trades","data":[{"ts":1796607000123,"sub_ms":456,"price":1500.1,"size":100,"side":1,
                              "id":"SH.600519:2026-12-07:9007199254740993"}]},
    {"event":"history","ok":True,"count":1,"oldest_ms":1796607000123,"truncated":False},
    {"event":"quote","data":{"ts":1796607000124,"bid":1500.1,"ask":1500.2,"bid_size":100,"ask_size":200,
                            "time_basis":"received","inference_eligible":False}},
]
for event in events:
    wire = json.dumps(event)
    sys.stdout.write(wire[:5])
    sys.stdout.flush()
    time.sleep(.01)
    print(wire[5:], flush=True)
time.sleep(10)
"""
	adapter._code = "SH.600519"
	adapter._active = true
	adapter.set_process(true)
	adapter._launch()
	for _i in 100:
		if not seen_books.is_empty():
			break
		await create_timer(0.025).timeout

	_expect(adapter.is_streaming, "Bridge readiness didn't reach the adapter")
	_expect(seen_trades.size() == 1 and seen_trades[0].id.ends_with("9007199254740993"),
		"Event batching, split packets, or string trade ID failed")
	_expect(seen_history.size() == 1 and seen_history[0].ok and seen_history[0].initial,
		"Initial recent history emitted without its state")
	_expect(seen_books.size() == 1 and not seen_books[0].inference_eligible, "Receipt-time quote metadata")
	adapter._before_reconnect = 1796607000100
	adapter._on_history({"ok": true, "count": 1, "oldest_ms": 1796607000123})
	_expect(seen_history.size() == 2 and seen_history[1].truncated and not seen_history[1].initial,
		"Recent window with no overlap after reconnect should expose potential gap")
	adapter._on_history({"ok": true, "count": 1000, "oldest_ms": 1796607000090, "truncated": true})
	_expect(seen_history.size() == 3 and not seen_history[2].truncated,
		"OpenD's request cap does not create a gap when the recovery window overlaps")
	var pid: int = adapter._pid
	adapter.stop()
	_expect(pid > 0 and adapter._pid == 0 and not adapter.is_streaming, "Bridge stopped with the feed")

	for failure: String in failures:
		printerr(failure)
	if failures.is_empty():
		print("A-share feed passed: symbols, real subprocess IPC, trade IDs, quotes, gap reporting, lifecycle")
	quit(0 if failures.is_empty() else 1)


func _expect(condition: bool, description: String) -> void:
	if not condition:
		failures.append(description)
