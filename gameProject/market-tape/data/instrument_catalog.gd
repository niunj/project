extends RefCounted

const OKXFeed := preload("res://data/okx_feed.gd")
const STOCKS := "stocks"
const CRYPTO := "crypto"
const OKX_STOCKS := "okx_stocks"
const OPTIONS := "options"
const MAX_RESULTS := 12
const OPTION_FAMILIES := ["BTC-USD", "ETH-USD", "BTC-USD_UM", "ETH-USD_UM", "SOL-USD_UM", "XAU-USD_UM"]
const OKX_ENDPOINT := "/api/v5/public/instruments?instType="
const OKX_STOCK_WATCH := ["NVDA", "TSLA", "AAPL", "MSFT", "SPY", "QQQ", "ANTHROPIC", "XIAOMI"]

const STOCK_WATCH := [
	["600519.SH", "贵州茅台", "茅台|Kweichow Moutai"],
	["300750.SZ", "宁德时代", "宁德|CATL"],
	["000001.SZ", "平安银行", "平安|Ping An Bank"],
	["601318.SH", "中国平安", "平安保险|Ping An Insurance"],
	["AAPL", "苹果", "Apple"],
	["NVDA", "英伟达", "Nvidia|辉达"],
	["TSLA", "特斯拉", "Tesla"],
	["MSFT", "微软", "Microsoft"],
]

const STOCK_DIRECTORY := [
	["000651.SZ", "格力电器", "格力|Gree"],
	["000858.SZ", "五粮液", "Wuliangye"],
	["000333.SZ", "美的集团", "美的|Midea"],
	["002594.SZ", "比亚迪", "BYD"],
	["002415.SZ", "海康威视", "海康|Hikvision"],
	["300059.SZ", "东方财富", "东财|East Money"],
	["300274.SZ", "阳光电源", "Sungrow"],
	["600036.SH", "招商银行", "招行|CMB"],
	["600030.SH", "中信证券", "CITIC Securities"],
	["600276.SH", "恒瑞医药", "恒瑞|Hengrui"],
	["600309.SH", "万华化学", "万华|Wanhua"],
	["600410.SH", "华胜天成", ""],
	["600900.SH", "长江电力", "长电|China Yangtze Power"],
	["601398.SH", "工商银行", "工行|ICBC"],
	["601899.SH", "紫金矿业", "紫金|Zijin"],
	["601988.SH", "中国银行", "中行|Bank of China"],
	["688981.SH", "中芯国际", "中芯|SMIC"],
	["510300.SH", "沪深300ETF", "沪深300|沪深 300|300ETF"],
	["159919.SZ", "沪深300ETF（深）", "沪深300|沪深 300|300ETF"],
	["AMZN", "亚马逊", "Amazon"],
	["GOOGL", "谷歌 A", "谷歌|Alphabet|Google"],
	["GOOG", "谷歌 C", "谷歌|Alphabet|Google"],
	["META", "Meta", "Facebook|脸书"],
	["BRK.B", "伯克希尔 B", "伯克希尔|Berkshire Hathaway"],
	["AMD", "超威半导体", "超威|Advanced Micro Devices"],
	["INTC", "英特尔", "Intel"],
	["COIN", "Coinbase", "Coinbase Global"],
	["MSTR", "Strategy", "MicroStrategy|微策略"],
	["WDC", "西部数据", "Western Digital"],
	["IVE", "标普500价值 ETF", "iShares S&P 500 Value"],
	["SPY", "标普500 ETF", "SPDR S&P 500|标普"],
	["QQQ", "纳斯达克100 ETF", "Invesco QQQ|纳指"],
]

const CRYPTO_WATCH := [
	["BTC-USDT", "比特币", "Bitcoin|大饼"],
	["ETH-USDT", "以太坊", "Ethereum|以太币"],
	["SOL-USDT", "Solana", "索拉纳"],
	["XRP-USDT", "瑞波币", "XRP|Ripple|瑞波"],
	["DOGE-USDT", "狗狗币", "Dogecoin|狗币"],
	["ADA-USDT", "艾达币", "Cardano"],
	["LINK-USDT", "Chainlink", "链链|链环"],
	["OKB-USDT", "OKB", ""],
]

const CRYPTO_DIRECTORY := [
	["ANTHROPIC-USDT-SWAP", "Anthropic 永续", "ANTHROPIC|ANTHROPICUSDT|Anthropic 合约"],
	["BTC-USDT-SWAP", "比特币永续", "BTC永续|Bitcoin perpetual"],
	["AVAX-USDT", "Avalanche", "雪崩币"],
	["DOT-USDT", "波卡", "Polkadot|波卡币"],
	["LTC-USDT", "莱特币", "Litecoin"],
	["BCH-USDT", "比特币现金", "Bitcoin Cash"],
	["TRX-USDT", "波场", "Tron"],
	["TON-USDT", "Toncoin", "吨币"],
	["UNI-USDT", "Uniswap", ""],
	["SUI-USDT", "Sui", ""],
	["APT-USDT", "Aptos", ""],
	["PEPE-USDT", "佩佩币", "Pepe"],
	["SHIB-USDT", "柴犬币", "Shiba Inu|柴犬"],
	["AAVE-USDT", "Aave", ""],
	["NEAR-USDT", "NEAR", "Near Protocol"],
	["ETC-USDT", "以太坊经典", "Ethereum Classic"],
	["ETH-BTC", "以太坊 / 比特币", ""],
]

const SH_PREFIXES := ["50", "51", "52", "56", "58", "60", "68"]
const SZ_PREFIXES := ["00", "15", "16", "18", "30"]
const A_FIXED_EXCHANGES := {
	"SH": "SH", "SZ": "SZ", "SS": "SH", "SSE": "SH", "SZSE": "SZ",
	"XSHG": "SH", "XSHE": "SZ",
}
const COMPACT_QUOTES := ["PYUSD", "FDUSD", "USDT", "USDC", "USDS", "TUSD", "DAI", "USD", "EUR", "TRY", "BRL", "AUD", "GBP"]
const WATCH_QUOTES := ["USDT", "USD", "USDC", "EUR"]
const OKX_NAMES := {
	"ANT": ["蚂蚁集团", "Ant Group|蚂蚁"],
	"ANTHROPIC": ["Anthropic", "Anthropic|Claude"],
	"MINIMAX": ["MiniMax", "稀宇科技"],
	"POPMART": ["泡泡玛特", "泡泡|Pop Mart"],
	"SPCX": ["SpaceX", "太空探索技术"],
	"TSM": ["台积电", "TSMC"],
	"XAU": ["黄金", "金|Gold"],
	"XIAOMI": ["小米集团", "小米|Xiaomi"],
}

var _stock_by_symbol := {}
var _coin_by_symbol := {}
var _coin_by_base := {}
var _snapshots := {}
var _okx_products := {CRYPTO: {}, OKX_STOCKS: {}, OPTIONS: {}}
var _valid_a_id := RegEx.create_from_string("^[0-9]{6}$")
var _valid_us_id := RegEx.create_from_string("^[A-Z][A-Z0-9]{0,5}([.-][A-Z0-9]{1,5})?$")
var _valid_coin := RegEx.create_from_string("^[A-Z0-9]{1,20}$")


func _init() -> void:
	for row: Array in STOCK_WATCH + STOCK_DIRECTORY:
		_stock_by_symbol[row[0]] = row
	for row: Array in CRYPTO_WATCH + CRYPTO_DIRECTORY:
		_coin_by_symbol[row[0]] = row
		var base: String = row[0].get_slice("-", 0)
		if OKXFeed.instrument_type(row[0]) == "SPOT" and not _coin_by_base.has(base):
			_coin_by_base[base] = row


func popular(market: String) -> Array[Dictionary]:
	match market:
		STOCKS, "stock":
			var legacy_stocks: Array[Dictionary] = []
			for row: Array in STOCK_WATCH:
				legacy_stocks.append(_legacy_stock(row))
			return legacy_stocks
		CRYPTO:
			return _popular_crypto()
		OKX_STOCKS:
			return _popular_okx_stocks()
		OPTIONS:
			return _popular_options()
	return []


func search(market: String, query: String) -> Array[Dictionary]:
	var text := query.strip_edges()
	if text.is_empty():
		return popular(market)
	if market == STOCKS or market == "stock":
		return _search_legacy_stocks(text)
	if not _okx_products.has(market):
		return []

	var records: Dictionary = _okx_products[market]
	var ranked := {}
	var key := _search_key(text)
	var terms := _search_terms(text)
	if key.is_empty():
		return []
	if market == CRYPTO:
		_add_crypto_bootstrap(ranked, text, key)
	for symbol: String in records:
		var record: Dictionary = records[symbol]
		var rank := _rank_product(record, text, key, terms)
		if rank >= -1:
			ranked[symbol] = {"record": record, "rank": rank}
	return _sorted_matches(ranked, market)


func lookup_okx(symbol: String) -> Dictionary:
	var key := _clean_symbol(symbol)
	for market: String in [CRYPTO, OKX_STOCKS, OPTIONS]:
		var records: Dictionary = _okx_products[market]
		if records.has(key):
			return records[key].duplicate()
	return {}


static func kind_label(record_or_kind: Variant) -> String:
	var kind: String = str(record_or_kind.get("kind", "")) if record_or_kind is Dictionary else str(record_or_kind)
	match kind:
		"spot": return "现货"
		"swap": return "永续"
		"futures": return "交割期货"
		"stock_token": return "股票代币"
		"stock_swap": return "股票永续"
		"stock_futures":
			if record_or_kind is Dictionary and record_or_kind.get("rule_type") == "xperp":
				return "股票 X-Perp"
			return "股票交割期货"
		"option": return "期权"
	return ""


static func instruments_requests(market: String, rest_origin: String = "") -> Array[Dictionary]:
	var base := rest_origin.strip_edges().trim_suffix("/")
	if base.is_empty():
		var region := OS.get_environment("MARKET_TAPE_OKX_REGION").strip_edges().to_lower()
		if region.is_empty():
			region = "global"
		if not OKXFeed.DOMAINS.has(region):
			return []
		base = OKXFeed.DOMAINS[region][0]
	var result: Array[Dictionary] = []
	match market:
		CRYPTO, OKX_STOCKS:
			for inst_type: String in ["SPOT", "SWAP", "FUTURES"]:
				result.append({"url": base + OKX_ENDPOINT + inst_type, "inst_type": inst_type, "inst_family": ""})
		OPTIONS:
			for family: String in OPTION_FAMILIES:
				var url := base + OKX_ENDPOINT + "OPTION&instFamily=" + family.uri_encode()
				result.append({"url": url, "inst_type": "OPTION", "inst_family": family})
	return result


static func crypto_instruments_url() -> String:
	var requests := instruments_requests(CRYPTO)
	return "" if requests.is_empty() else requests[0].url


func set_crypto_instruments(payload: Variant) -> bool:
	return set_instruments(payload, {"inst_type": "SPOT", "inst_family": ""})


func set_instruments(payload: Variant, descriptor: Dictionary) -> bool:
	var inst_type: String = str(descriptor.get("inst_type", ""))
	var family: String = str(descriptor.get("inst_family", ""))
	if inst_type not in ["SPOT", "SWAP", "FUTURES", "OPTION"] or (inst_type == "OPTION" and family.is_empty()):
		return false
	if not payload is Dictionary or str(payload.get("code")) != "0" or not payload.get("data") is Array:
		return false
	var listings := {}
	for row: Variant in payload.data:
		if not row is Dictionary or row.get("instType") != inst_type or row.get("state") != "live":
			continue
		if not family.is_empty() and row.get("instFamily") != family:
			continue
		var record := _product_record(row, inst_type)
		if not record.is_empty():
			listings[record.symbol] = record
	_snapshots[_snapshot_key(inst_type, family)] = listings
	_rebuild_catalog()
	return true


func _product_record(row: Dictionary, inst_type: String) -> Dictionary:
	var symbol: String = str(row.get("instId", ""))
	if OKXFeed.instrument_type(symbol) != inst_type:
		return {}
	if inst_type != "SPOT":
		var expected_contract := "inverse" if inst_type == "OPTION" and symbol.get_slice("-", 1) == "USD" else "linear"
		if row.get("ctType", expected_contract) != expected_contract or row.get("ctValCcy", symbol.get_slice("-", 0)) != symbol.get_slice("-", 0):
			return {}
	# OKX reports 1 for crypto, 3 for stock-linked assets and 4 for commodities.
	var category: String = str(row.get("instCategory", "1"))
	if category not in ["1", "3"] and inst_type != "OPTION":
		return {}
	var market := OPTIONS if inst_type == "OPTION" else (OKX_STOCKS if category == "3" else CRYPTO)
	var base: String = str(row.get("baseCcy", ""))
	if base.is_empty():
		base = symbol.get_slice("-", 0)
	var family: String = str(row.get("instFamily", ""))
	var quote := OKXFeed.quotation_unit(symbol)
	if inst_type == "SPOT" and not str(row.get("quoteCcy", "")).is_empty():
		quote = row.quoteCcy
	var underlying := base
	var kind_string: String
	match inst_type:
		"SPOT":
			kind_string = "stock_token" if market == OKX_STOCKS else "spot"
			if market == OKX_STOCKS and base.begins_with("X") and base.length() > 1:
				underlying = base.substr(1)
		"SWAP": kind_string = "stock_swap" if market == OKX_STOCKS else "swap"
		"FUTURES": kind_string = "stock_futures" if market == OKX_STOCKS else "futures"
		_: kind_string = "option"
	var names := _friendly_names(underlying, market)
	var option_type: String = str(row.get("optType", ""))
	if inst_type == "OPTION" and option_type.is_empty():
		option_type = symbol.get_slice("-", 4)
	var strike_string: String = str(row.get("stk", ""))
	var strike: float = strike_string.to_float() if strike_string.is_valid_float() else 0.0
	var exp_time: int = str(row.get("expTime", "")).to_int()
	var label: String = names[0]
	var aliases: String = "%s|%s" % [underlying, names[1]]
	if inst_type == "OPTION":
		var right_label := "看涨" if option_type == "C" else "看跌"
		var right_alias := "看涨|认购|Call|C" if option_type == "C" else "看跌|认沽|Put|P"
		var expiry := Time.get_date_string_from_unix_time(exp_time / 1000.0) if exp_time > 0 else symbol.get_slice("-", 2)
		label = "%s %s %s %s" % [label, expiry, strike_string, right_label]
		aliases += "|%s|%s|%s|%s" % [right_alias, expiry, strike_string, symbol.get_slice("-", 2)]
	else:
		aliases += "|%s" % kind_label(kind_string)
	return {"symbol": symbol, "name": label, "provider": "okx", "market": market, "kind": kind_string,
		"inst_type": inst_type, "inst_family": family, "base_ccy": base, "quote_ccy": quote,
		"underlying": underlying, "exp_time": exp_time, "strike": strike, "opt_type": option_type,
		"rule_type": str(row.get("ruleType", "")), "aliases": aliases, "verified": true}


func _friendly_names(underlying: String, market: String) -> Array:
	if market == OKX_STOCKS and _stock_by_symbol.has(underlying):
		var row: Array = _stock_by_symbol[underlying]
		return [row[1], row[2]]
	if market != OKX_STOCKS and _coin_by_base.has(underlying):
		var row: Array = _coin_by_base[underlying]
		return [row[1], row[2]]
	return OKX_NAMES.get(underlying, [underlying, ""])


func _rebuild_catalog() -> void:
	for market: String in _okx_products:
		_okx_products[market].clear()
	for records: Dictionary in _snapshots.values():
		for record: Dictionary in records.values():
			_okx_products[record.market][record.symbol] = record


func _popular_crypto() -> Array[Dictionary]:
	var results: Array[Dictionary] = []
	var records: Dictionary = _okx_products[CRYPTO]
	for row: Array in CRYPTO_WATCH:
		var symbol: String = row[0]
		if records.has(symbol):
			results.append(records[symbol].duplicate())
		elif not _snapshots.has(_snapshot_key("SPOT", "")):
			results.append(_bootstrap_record(row))
		else:
			var base: String = symbol.get_slice("-", 0)
			for quote: String in WATCH_QUOTES:
				var alternative := base + "-" + quote
				if records.has(alternative):
					results.append(records[alternative].duplicate())
					break
	return _first_products(CRYPTO) if results.is_empty() else results


func _popular_okx_stocks() -> Array[Dictionary]:
	var results: Array[Dictionary] = []
	var records: Dictionary = _okx_products[OKX_STOCKS]
	for base: String in OKX_STOCK_WATCH:
		var best := {}
		for record: Dictionary in records.values():
			if record.underlying == base and (best.is_empty() or _okx_order(record, best)):
				best = record
		if not best.is_empty():
			results.append(best.duplicate())
	return _first_products(OKX_STOCKS) if results.is_empty() else results


func _popular_options() -> Array[Dictionary]:
	var results: Array[Dictionary] = []
	var records: Dictionary = _okx_products[OPTIONS]
	for family: String in OPTION_FAMILIES:
		var centers := _center_options(family, records)
		results.append_array(centers)
	return results


func _center_options(family: String, records: Dictionary) -> Array[Dictionary]:
	var expiry := 0
	var now := int(Time.get_unix_time_from_system() * 1000.0)
	for record: Dictionary in records.values():
		if record.inst_family == family and record.exp_time > now and (expiry == 0 or record.exp_time < expiry):
			expiry = record.exp_time
	var results: Array[Dictionary] = []
	if expiry == 0:
		return results
	for right: String in ["C", "P"]:
		var chain: Array[Dictionary] = []
		for record: Dictionary in records.values():
			if record.inst_family == family and record.exp_time == expiry and record.opt_type == right:
				chain.append(record)
		chain.sort_custom(func(a: Dictionary, b: Dictionary) -> bool: return a.strike < b.strike)
		if not chain.is_empty():
			results.append(chain[chain.size() >> 1].duplicate())
	return results


func _first_products(market: String) -> Array[Dictionary]:
	var ranked := {}
	for record: Dictionary in _okx_products[market].values():
		ranked[record.symbol] = {"record": record, "rank": 0}
	return _sorted_matches(ranked, market)


func _search_legacy_stocks(text: String) -> Array[Dictionary]:
	var key := _search_key(text)
	if key.is_empty():
		return []
	var ranked := {}
	var canonical := _stock_code(text)
	var alias_exact := false
	for row: Array in _stock_by_symbol.values():
		var rank := _rank(row, key)
		if rank >= 0:
			ranked[row[0]] = {"record": _legacy_stock(row), "rank": rank}
			alias_exact = alias_exact or rank == 0
	if not canonical.is_empty():
		if _stock_by_symbol.has(canonical):
			ranked[canonical] = {"record": _legacy_stock(_stock_by_symbol[canonical]), "rank": -1}
		elif not alias_exact:
			ranked[canonical] = {"record": _legacy_stock([canonical, canonical, ""]), "rank": 3}
	return _sorted_matches(ranked, STOCKS)


func _add_crypto_bootstrap(ranked: Dictionary, text: String, key: String) -> void:
	var alias_exact := false
	for row: Array in _coin_by_symbol.values():
		var symbol: String = row[0]
		var kind_string: String = OKXFeed.instrument_type(symbol)
		if _snapshots.has(_snapshot_key(kind_string, "")):
			continue
		var rank := _rank(row, key)
		if rank >= 0:
			ranked[symbol] = {"record": _bootstrap_record(row), "rank": rank}
			alias_exact = alias_exact or rank == 0
	var canonical := _crypto_pair(text)
	var inst_type := OKXFeed.instrument_type(canonical)
	if _snapshots.has(_snapshot_key(inst_type, "")):
		return
	if _coin_by_symbol.has(canonical):
		ranked[canonical] = {"record": _bootstrap_record(_coin_by_symbol[canonical]), "rank": -1}
	elif inst_type == "SPOT" and not alias_exact:
		ranked[canonical] = {"record": _bootstrap_record([canonical, canonical, ""]), "rank": 3}


func _bootstrap_record(row: Array) -> Dictionary:
	var symbol: String = row[0]
	var inst_type := OKXFeed.instrument_type(symbol)
	var base: String = symbol.get_slice("-", 0)
	var quote: String = symbol.get_slice("-", 1)
	return {"symbol": symbol, "name": row[1], "provider": "okx", "market": CRYPTO,
		"kind": "swap" if inst_type == "SWAP" else "spot", "inst_type": inst_type,
		"inst_family": symbol.trim_suffix("-SWAP") if inst_type == "SWAP" else "",
		"base_ccy": base, "quote_ccy": quote, "underlying": base, "exp_time": 0, "strike": 0.0,
		"opt_type": "", "aliases": row[2]}


func _sorted_matches(ranked: Dictionary, market: String) -> Array[Dictionary]:
	var sorted: Array = ranked.values()
	sorted.sort_custom(func(a: Dictionary, b: Dictionary) -> bool:
		if a.rank != b.rank:
			return a.rank < b.rank
		return a.record.symbol < b.record.symbol if market == STOCKS else _okx_order(a.record, b.record))
	var result: Array[Dictionary] = []
	for index in mini(sorted.size(), MAX_RESULTS):
		result.append(sorted[index].record.duplicate())
	return result


static func _okx_order(a: Dictionary, b: Dictionary) -> bool:
	if a.inst_type != b.inst_type:
		var priority := ["SPOT", "SWAP", "FUTURES", "OPTION"]
		return priority.find(a.inst_type) < priority.find(b.inst_type)
	if a.exp_time != b.exp_time:
		return a.exp_time < b.exp_time
	var quote_a := _quote_priority(a.quote_ccy)
	var quote_b := _quote_priority(b.quote_ccy)
	if quote_a != quote_b:
		return quote_a < quote_b
	if a.strike != b.strike:
		return a.strike < b.strike
	return a.symbol < b.symbol


static func _rank_product(record: Dictionary, text: String, key: String, terms: PackedStringArray) -> int:
	if record.symbol == _clean_symbol(text):
		return -1
	var labels := [record.symbol, record.name, "%s|%s|%s" % [record.aliases, record.base_ccy, record.inst_family]]
	var whole := _rank(labels, key)
	if whole >= 0:
		return whole
	if terms.size() < 2:
		return -2
	for term: String in terms:
		var term_key := _search_key(term)
		if record.inst_type == "OPTION" and term.is_valid_float():
			var expiry_code: String = record.symbol.get_slice("-", 2)
			if not is_equal_approx(term.to_float(), record.strike) and term_key != expiry_code \
					and term_key != "20" + expiry_code:
				return -2
		elif _rank(labels, term_key) < 0:
			return -2
	return 2


static func _search_terms(text: String) -> PackedStringArray:
	return text.replace("　", " ").replace("\t", " ").split(" ", false)


static func _snapshot_key(inst_type: String, family: String) -> String:
	return inst_type + "|" + family


static func _clean_symbol(text: String) -> String:
	return text.strip_edges().to_upper().replace(" / ", "-").replace("/", "-").replace(" ", "")


func _stock_code(raw: String) -> String:
	var code := raw.to_upper()
	var parts := code.split(".")
	if parts.size() == 2:
		if _valid_a_id.search(parts[0]) and A_FIXED_EXCHANGES.has(parts[1]):
			return parts[0] + "." + A_FIXED_EXCHANGES[parts[1]]
		if _valid_a_id.search(parts[1]) and A_FIXED_EXCHANGES.has(parts[0]):
			return parts[1] + "." + A_FIXED_EXCHANGES[parts[0]]
		if A_FIXED_EXCHANGES.has(parts[0]) or A_FIXED_EXCHANGES.has(parts[1]):
			return ""
		if parts[0] == "US":
			code = parts[1]
		elif parts[1] == "US":
			code = parts[0]
	if _valid_a_id.search(code):
		var starts := code.left(2)
		if starts in SH_PREFIXES:
			return code + ".SH"
		if starts in SZ_PREFIXES:
			return code + ".SZ"
		return ""
	if _valid_us_id.search(code):
		return code.replace("-", ".")
	return ""


func _crypto_pair(raw: String) -> String:
	var code := raw.to_upper().replace(" ", "").replace("/", "-").replace("_", "-")
	if code in ["ANTHROPIC", "ANTHROPICUSDT", "ANTHROPIC-USDT", "ANTUSDT"]:
		return "ANTHROPIC-USDT-SWAP"
	if OKXFeed.instrument_type(code) in ["SPOT", "SWAP"]:
		return code
	if _valid_coin.search(code) == null:
		return ""
	for quote: String in COMPACT_QUOTES:
		if code.length() > quote.length() and code.ends_with(quote):
			return code.left(code.length() - quote.length()) + "-" + quote
	return "" if code == "USDT" else code + "-USDT"


static func _search_key(value: String) -> String:
	return value.to_lower().replace(" ", "").replace(".", "").replace("-", "").replace("/", "").replace("_", "")


static func _quote_priority(quote: String) -> int:
	var index := WATCH_QUOTES.find(quote)
	return WATCH_QUOTES.size() if index < 0 else index


static func _rank(row: Array, query: String) -> int:
	var labels := PackedStringArray([row[0], row[1]])
	labels.append_array(str(row[2]).split("|", false))
	var rank := 5
	for label: String in labels:
		var value := _search_key(label)
		if value == query:
			return 0
		if value.begins_with(query):
			rank = mini(rank, 1)
		elif query in value:
			rank = mini(rank, 2)
	return -1 if rank == 5 else rank


static func _legacy_stock(row: Array) -> Dictionary:
	var symbol: String = row[0]
	var provider := "ashare" if symbol.ends_with(".SH") or symbol.ends_with(".SZ") else "alpaca"
	return {"symbol": symbol, "name": row[1], "provider": provider, "market": STOCKS}
