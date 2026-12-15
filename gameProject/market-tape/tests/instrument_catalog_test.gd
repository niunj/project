extends SceneTree

const Catalog := preload("res://data/instrument_catalog.gd")


func _initialize() -> void:
	var catalog := Catalog.new()
	var stocks := catalog.popular("stocks")
	var crypto := catalog.popular("crypto")
	if not _expect(stocks.size() == 8 and crypto.size() == 8, "Both markets have dedicated watchlists"):
		return
	if not _expect(stocks.any(func(item: Dictionary) -> bool: return item.provider == "ashare")
			and stocks.any(func(item: Dictionary) -> bool: return item.provider == "alpaca"),
			"Stock watchlist covers A shares and US stocks"):
		return
	if not _symbol_is(catalog.search("stocks", "贵州茅台"), "600519.SH", "ashare"):
		return
	if not _symbol_is(catalog.search("stocks", "SH.600519"), "600519.SH", "ashare"):
		return
	if not _symbol_is(catalog.search("stocks", "000001"), "000001.SZ", "ashare"):
		return
	if not _symbol_is(catalog.search("stocks", "300752"), "300752.SZ", "ashare"):
		return
	if not _symbol_is(catalog.search("stocks", "688005.XSHG"), "688005.SH", "ashare"):
		return
	if not _symbol_is(catalog.search("stocks", " Apple "), "AAPL", "alpaca"):
		return
	if not _symbol_is(catalog.search("stocks", "US.U"), "U", "alpaca"):
		return
	if not _symbol_is(catalog.search("stock", "brk-b"), "BRK.B", "alpaca"):
		return
	if not _expect(catalog.search("stocks", "NVIDIA").all(func(item: Dictionary) -> bool: return item.symbol == "NVDA"),
		"An exact company name beats an arbitrary ticker"):
		return
	if not _expect(catalog.search("stocks", "GOOG.SH").is_empty() and catalog.search("stocks", "999999").is_empty(),
		"Invalid cross-market ticker formats generate no suggestion"):
		return
	for equivalent: String in ["比特币", "bitcoin", "btc", "BTCUSDT", "btc/usdt", "BTC_USDT"]:
		if not _symbol_is(catalog.search("crypto", equivalent), "BTC-USDT", "okx"):
			return
	if not _symbol_is(catalog.search("crypto", "ARB-USDC"), "ARB-USDC", "okx"):
		return
	for equivalent: String in ["ANTHROPICUSDT", "ANTHROPIC-USDT", "ANTHROPIC-USDT-SWAP", "ANTUSDT"]:
		if not _symbol_is(catalog.search("crypto", equivalent), "ANTHROPIC-USDT-SWAP", "okx"):
			return
	if not _symbol_is(catalog.search("crypto", "ANT-USDT"), "ANT-USDT", "okx"):
		return
	if not _symbol_is(catalog.search("crypto", "BTC-USDT-SWAP"), "BTC-USDT-SWAP", "okx"):
		return
	if not _expect(catalog.search("crypto", "BTC-USD-SWAP").is_empty()
			and catalog.search("invalid", "BTC").is_empty(), "Search is restricted to supported markets"):
		return
	var fixture := {"code": "0", "data": [
		{"instId": "BTC-USDT", "instType": "SPOT", "state": "live"},
		{"instId": "BTC-USDC", "instType": "SPOT", "state": "live"},
		{"instId": "ARB-USDC", "instType": "SPOT", "state": "live"},
		{"instId": "OLD-USDT", "instType": "SPOT", "state": "suspend"},
		{"instId": "ETH-USDT", "instType": "MARGIN", "state": "live"},
	]}
	if not _expect(catalog.set_crypto_instruments(fixture), "OKX instrument payload was accepted"):
		return
	if not _symbol_is(catalog.search("crypto", "arb"), "ARB-USDC", "okx"):
		return
	if not _symbol_is(catalog.search("crypto", "anthropicusdt"), "ANTHROPIC-USDT-SWAP", "okx"):
		return
	if not _expect(catalog.popular("crypto").size() == 1 and catalog.search("crypto", "OLD-USDT").is_empty()
			and catalog.search("crypto", "ETH").is_empty(), "Regional catalog only displays live spot pairs"):
		return
	if not _expect(not catalog.set_crypto_instruments({"code": "1", "data": []})
			and not catalog.search("crypto", "BTC-USDT").is_empty(), "Failed refresh preserves last usable catalog"):
		return
	var alternate_quote := {"code": "0", "data": [
		{"instId": "BTC-USD", "instType": "SPOT", "state": "live"},
		{"instId": "ETH-USDC", "instType": "SPOT", "state": "live"},
	]}
	if not _expect(catalog.set_crypto_instruments(alternate_quote) and catalog.popular("crypto").size() == 2,
		"Regional market watches adapt their quote currency"):
		return
	if not _symbol_is(catalog.search("crypto", "比特币"), "BTC-USD", "okx"):
		return
	if not _product_categories(catalog):
		return
	print("Instrument catalog passed: legacy routes, verified spot, stocks, derivatives and option search")
	if "--live" in OS.get_cmdline_user_args():
		call_deferred("_verify_live")
		return
	quit(0)


func _product_categories(catalog: RefCounted) -> bool:
	var relay: Array[Dictionary] = Catalog.instruments_requests(Catalog.OKX_STOCKS, "http://localhost:8765/")
	var option_requests: Array[Dictionary] = Catalog.instruments_requests(Catalog.OPTIONS, "http://localhost:8765")
	if not _expect(relay.size() == 3 and relay[0].url.begins_with("http://localhost:8765/"), "Stocks use the configured relay"):
		return false
	if not _expect(option_requests.size() == 6 and str(option_requests[0].url).contains("instFamily=BTC-USD"),
		"An option request names its family"):
		return false
	if not _expect(catalog.popular(Catalog.OPTIONS).is_empty() and catalog.search(Catalog.OKX_STOCKS, "AAPL").is_empty(),
		"Verified product lists start without fabricated stock or option contracts"):
		return false
	var spot := {"code": "0", "data": [
		{"instId": "XAAPL-USDT", "instType": "SPOT", "instCategory": "3", "state": "live", "baseCcy": "XAAPL", "quoteCcy": "USDT"},
		{"instId": "BTC-USDT", "instType": "SPOT", "instCategory": "1", "state": "live", "baseCcy": "BTC", "quoteCcy": "USDT"},
		{"instId": "XAUT-USDT", "instType": "SPOT", "instCategory": "4", "state": "live"},
	]}
	var swaps := {"code": "0", "data": [
		{"instId": "AAPL-USDT-SWAP", "instType": "SWAP", "instCategory": "3", "state": "live", "instFamily": "AAPL-USDT"},
		{"instId": "ANTHROPIC-USDT-SWAP", "instType": "SWAP", "instCategory": "3", "state": "live", "instFamily": "ANTHROPIC-USDT"},
		{"instId": "BTC-USD-SWAP", "instType": "SWAP", "instCategory": "1", "state": "live", "instFamily": "BTC-USD"},
		{"instId": "BTC-USDT-SWAP", "instType": "SWAP", "instCategory": "1", "state": "live", "instFamily": "BTC-USDT"},
	]}
	var expiry := int(Time.get_unix_time_from_system() * 1000.0) + 86_400_000
	var futures := {"code": "0", "data": [
		{"instId": "AAPL-USD_UM_XPERP-310613", "instType": "FUTURES", "instCategory": "3", "state": "live", "instFamily": "AAPL-USD_UM_XPERP", "ruleType": "xperp"},
	]}
	var options := {"code": "0", "data": [
		{"instId": "BTC-USD-270101-70000-C", "instType": "OPTION", "instFamily": "BTC-USD", "state": "live", "optType": "C", "stk": "70000", "settleCcy": "BTC", "expTime": str(expiry)},
		{"instId": "BTC-USD-270101-70000-P", "instType": "OPTION", "instFamily": "BTC-USD", "state": "live", "optType": "P", "stk": "70000", "settleCcy": "BTC", "expTime": str(expiry)},
		{"instId": "BTC-USD-270101-700000-C", "instType": "OPTION", "instFamily": "BTC-USD", "state": "live", "optType": "C", "stk": "700000", "settleCcy": "BTC", "expTime": str(expiry)},
		{"instId": "BTC-USD-270101-65000-C", "instType": "OPTION", "instFamily": "BTC-USD", "state": "expired", "optType": "C"},
		{"instId": "ETH-USD-270101-3000-C", "instType": "OPTION", "instFamily": "ETH-USD", "state": "live", "optType": "C"},
	]}
	if not _expect(catalog.set_instruments(spot, relay[0]) and catalog.set_instruments(swaps, relay[1])
			and catalog.set_instruments(futures, relay[2]) and catalog.set_instruments(options, option_requests[0]),
			"All authoritative product snapshots parse"):
		return false
	if not _symbol_is(catalog.search(Catalog.OKX_STOCKS, "苹果"), "XAAPL-USDT", "okx"):
		return false
	if not _symbol_is(catalog.search(Catalog.OKX_STOCKS, "AAPL-USDT-SWAP"), "AAPL-USDT-SWAP", "okx"):
		return false
	if not _expect(Catalog.kind_label(catalog.lookup_okx("AAPL-USD_UM_XPERP-310613")) == "股票 X-Perp"
			and catalog.search(Catalog.CRYPTO, "AAPL").is_empty()
			and catalog.search(Catalog.CRYPTO, "XAUT").is_empty()
			and catalog.search(Catalog.CRYPTO, "ANTHROPIC").is_empty(), "Official category routes stocks independently of crypto and commodities"):
		return false
	if not _symbol_is(catalog.search(Catalog.OKX_STOCKS, "ANTHROPIC-USDT-SWAP"), "ANTHROPIC-USDT-SWAP", "okx"):
		return false
	if not _symbol_is(catalog.search(Catalog.CRYPTO, "BTC-USDT-SWAP"), "BTC-USDT-SWAP", "okx"):
		return false
	if not _expect(catalog.search(Catalog.CRYPTO, "BTC-USD-SWAP").is_empty(), "Catalog excludes contracts not handled by the feed"):
		return false
	var calls: Array[Dictionary] = catalog.search(Catalog.OPTIONS, "BTC 70000 看涨")
	if not _expect(calls.size() == 1 and calls[0].symbol == "BTC-USD-270101-70000-C"
			and calls[0].quote_ccy == "BTC" and calls[0].strike == 70000.0 and calls[0].exp_time == expiry,
			"Option search respects strike, right and actual premium currency"):
		return false
	return _expect(catalog.popular(Catalog.OPTIONS).size() == 2 and catalog.lookup_okx("ETH-USD-270101-3000-C").is_empty(),
		"Option watchlist keeps actual live contracts and filters mismatched families")


func _verify_live() -> void:
	var requests := Catalog.instruments_requests(Catalog.OKX_STOCKS)
	if not _expect(not requests.is_empty(), "OKX region is valid"):
		return
	requests.append(Catalog.instruments_requests(Catalog.OPTIONS)[0])
	var catalog := Catalog.new()
	for descriptor: Dictionary in requests:
		var request := HTTPRequest.new()
		root.add_child(request)
		request.timeout = 15
		request.body_size_limit = 8 * 1024 * 1024
		if not _expect(request.request(descriptor.url) == OK, "Live product request starts"):
			return
		var response: Array = await request.request_completed
		request.queue_free()
		if not _expect(response[0] == HTTPRequest.RESULT_SUCCESS and response[1] == 200,
			"OKX returns a live catalog for %s/%s" % [descriptor.inst_type, descriptor.inst_family]):
			return
		var payload: Variant = JSON.parse_string(response[3].get_string_from_utf8())
		if not _expect(catalog.set_instruments(payload, descriptor), "The live product catalog parses"):
			return
		print("OKX public %s %s catalog: %d rows" % [descriptor.inst_type, descriptor.inst_family, payload.data.size()])
	var bitcoin := catalog.search("crypto", "比特币")
	if not _expect(not bitcoin.is_empty() and str(bitcoin[0].symbol).begins_with("BTC-"),
		"Search finds an actual spot Bitcoin instrument in the configured region"):
		return
	if not _expect(not catalog.popular(Catalog.OKX_STOCKS).is_empty() and not catalog.popular(Catalog.OPTIONS).is_empty(),
		"Live stock and option product cards are present"):
		return
	print("OKX public live catalog passed: Bitcoin -> %s" % bitcoin[0].symbol)
	quit(0)


func _symbol_is(items: Array[Dictionary], symbol: String, provider: String) -> bool:
	return _expect(not items.is_empty() and items[0].symbol == symbol and items[0].provider == provider,
		"Expected %s/%s, found %s" % [provider, symbol, items])


func _expect(condition: bool, message: String) -> bool:
	if not condition:
		printerr("FAIL: " + message)
		quit(1)
	return condition
