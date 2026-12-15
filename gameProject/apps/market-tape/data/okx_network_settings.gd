extends RefCounted

const CONFIG_PATH := "user://okx_network.cfg"
const SECTION := "okx"
const KEY := "relay_url"
const RELAY_PATTERN := "^https://(\\[[0-9a-fA-F:.]+\\]|[a-zA-Z0-9][a-zA-Z0-9.-]*)(?::([0-9]{1,5}))?/?$"

static var _relay_regex := RegEx.create_from_string(RELAY_PATTERN)


static func load_settings() -> Dictionary:
	var config := ConfigFile.new()
	var error := config.load(CONFIG_PATH)
	if error == ERR_FILE_NOT_FOUND:
		return validate_relay("")
	if error != OK:
		return _invalid("无法读取已保存的行情网络设置。")
	var value: Variant = config.get_value(SECTION, KEY, "")
	if not value is String:
		return _invalid("已保存的行情中转地址格式无效。")
	return validate_relay(value)


static func validate_relay(url: String) -> Dictionary:
	var address := url.strip_edges()
	if address.is_empty():
		return {"ok": true, "relay_url": "", "message": ""}
	if address.length() > 280:
		return _invalid("行情中转地址过长。")
	var parsed := _relay_regex.search(address)
	if parsed == null:
		return _invalid("请输入 HTTPS 中转域名，可带端口。请省略路径、参数和账号。")
	var host := parsed.get_string(1)
	if host.begins_with("["):
		if not host.substr(1, host.length() - 2).is_valid_ip_address():
			return _invalid("行情中转的 IPv6 地址无效。")
	else:
		for label: String in host.split("."):
			if label.is_empty() or label.length() > 63 or label.begins_with("-") or label.ends_with("-"):
				return _invalid("行情中转域名格式无效。")
	var port_text := parsed.get_string(2)
	if not port_text.is_empty():
		var port := port_text.to_int()
		if port < 1 or port > 65_535:
			return _invalid("行情中转端口须介于 1 和 65535。")
		port_text = "" if port == 443 else ":%d" % port
	return {"ok": true, "relay_url": "https://" + host.to_lower() + port_text, "message": ""}


static func save_settings(relay_url: String) -> Error:
	var settings := validate_relay(relay_url)
	if not settings.ok:
		return ERR_INVALID_PARAMETER
	var config := ConfigFile.new()
	config.set_value(SECTION, KEY, settings.relay_url)
	var temporary := CONFIG_PATH + ".tmp"
	var error := config.save(temporary)
	if error != OK:
		return error
	return DirAccess.rename_absolute(ProjectSettings.globalize_path(temporary),
		ProjectSettings.globalize_path(CONFIG_PATH))


static func endpoints(settings: Dictionary) -> Dictionary:
	var validated := validate_relay(str(settings.get("relay_url", "")))
	var relay: String = validated.relay_url
	if relay.is_empty():
		return {}
	var socket := "wss://" + relay.trim_prefix("https://")
	return {"rest": relay, "business": socket + "/ws/v5/business", "public": socket + "/ws/v5/public"}


static func _invalid(message: String) -> Dictionary:
	return {"ok": false, "relay_url": "", "message": message}
