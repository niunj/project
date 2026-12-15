extends RefCounted

const PERMISSION := "android.permission.POST_NOTIFICATIONS"
const CHANNEL_ID := "market_watch_alerts"
const CHANNEL_NAME := "行情提醒"
const CHANNEL_DESCRIPTION := "已验证的方向提醒和通知测试"
const IMPORTANCE_HIGH := 4
const IMPORTANCE_NONE := 0
const SMALL_ICON := 0x01080079 # android.R.drawable.stat_notify_more
const FLAG_UPDATE_CURRENT := 0x08000000
const FLAG_IMMUTABLE := 0x04000000
const FLAG_ACTIVITY_SINGLE_TOP := 0x20000000
const TEST_TITLE := "成交脉冲图 · 测试通知"
const TEST_MESSAGE := "系统通知测试。可以在通知中心查看这条消息。"

static var _next_id := 1


# Call from an explicit user action. A permission request never posts a market alert.
static func _request_permission() -> Dictionary:
	var platform := _platform()
	var current := _availability(platform)
	if current.status != "permission_required":
		return current
	if OS.request_permission(PERMISSION):
		return _availability(platform)
	return _result("permission_pending", "请在系统弹窗或应用设置中允许通知，再点击测试通知。")


static func post(title: String, message: String) -> Dictionary:
	# Distinct Android int IDs retain simultaneous alerts in the tray.
	var id := _next_id
	_next_id = _next_id % 0x7fffffff + 1
	return _post(title, message, "market-watch-%d" % OS.get_process_id(), id)


static func send_test() -> Dictionary:
	# A fixed, separate ID replaces an earlier test without touching market alerts.
	var result := _post(TEST_TITLE, TEST_MESSAGE, "market-watch-test", 1)
	if result.status != "permission_required":
		return result
	var permission_result := _request_permission()
	if permission_result.ok:
		return _post(TEST_TITLE, TEST_MESSAGE, "market-watch-test", 1)
	return permission_result



static func _post(title: String, message: String, tag: String, id: int) -> Dictionary:
	var platform := _platform()
	var current := _availability(platform)
	if not current.ok:
		return current
	if title.strip_edges().is_empty() or message.strip_edges().is_empty():
		return _result("invalid_content", "通知标题或内容为空。")

	var java = platform.java
	var builder_class = java.wrap("android.app.Notification$Builder")
	if builder_class == null:
		return _post_failed()
	var builder
	# Godot registers a nested Java constructor under its binary class name.
	if int(platform.sdk) >= 26:
		if not _ensure_channel(platform):
			return _post_failed()
		builder = builder_class.call("Notification$Builder", platform.context, CHANNEL_ID)
	else:
		builder = builder_class.call("Notification$Builder", platform.context)
	if builder == null or java.get_exception() != null:
		return _post_failed()
	if builder.setSmallIcon(SMALL_ICON) == null or builder.setContentTitle(title) == null \
			or builder.setContentText(message) == null or builder.setAutoCancel(true) == null:
		return _post_failed()
	if int(platform.sdk) < 26:
		if builder.setPriority(1) == null or builder.setDefaults(1) == null:
			return _post_failed()
	var tap = _launch_intent(platform)
	if tap != null and builder.setContentIntent(tap) == null:
		return _post_failed()
	var notification = builder.build()
	if notification == null or java.get_exception() != null:
		return _post_failed()
	platform.manager.notify(tag, id, notification)
	if java.get_exception() != null:
		return _post_failed()
	return _result("posted", "已交给 Android 通知中心。", true)


static func _platform() -> Dictionary:
	if OS.get_name() != "Android":
		return {}
	if not Engine.has_singleton("AndroidRuntime") or not Engine.has_singleton("JavaClassWrapper"):
		return {}
	var runtime = Engine.get_singleton("AndroidRuntime")
	var java = Engine.get_singleton("JavaClassWrapper")
	var context = runtime.getApplicationContext()
	if context == null or java.get_exception() != null:
		return {}
	var sdk = java.wrap("android.os.Build$VERSION")
	if sdk == null or java.get_exception() != null:
		return {}
	var sdk_int: Variant = sdk.SDK_INT
	if not sdk_int is int or sdk_int <= 0:
		return {}
	var manager = context.getSystemService("notification")
	if manager == null or java.get_exception() != null:
		return {}
	return {"context": context, "java": java, "manager": manager, "sdk": sdk_int}


static func _availability(platform: Dictionary) -> Dictionary:
	if platform.is_empty():
		if OS.get_name() != "Android":
			return _result("unsupported", "Android 通知适用于 Android 应用。")
		return _result("api_unavailable", "无法连接 Android 通知服务，请使用 Godot 4.4 或更新版本导出。")
	var java = platform.java
	var manager = platform.manager
	var sdk: int = platform.sdk
	if sdk >= 33:
		var permission = platform.context.checkSelfPermission(PERMISSION)
		if java.get_exception() != null or permission == null:
			return _result("api_unavailable", "无法读取 Android 通知权限。")
		if permission != 0:
			return _result("permission_required", "请授予 Android 通知权限。")
	if sdk >= 24:
		var enabled = manager.areNotificationsEnabled()
		if java.get_exception() != null or enabled == null:
			return _result("api_unavailable", "无法读取 Android 应用通知设置。")
		if not enabled:
			return _result("notifications_disabled", "系统已停用本应用的通知，请在应用设置中启用。")
	if sdk >= 26:
		var channel = manager.getNotificationChannel(CHANNEL_ID)
		if java.get_exception() != null:
			return _result("api_unavailable", "无法读取 Android 行情提醒渠道。")
		if channel != null:
			var importance = channel.getImportance()
			if java.get_exception() != null or importance == null:
				return _result("api_unavailable", "无法读取 Android 行情提醒渠道。")
			if importance == IMPORTANCE_NONE:
				return _result("channel_disabled", "请在系统通知设置中启用行情提醒渠道。")
	return _result("ready", "Android 通知可用。", true)


static func _ensure_channel(platform: Dictionary) -> bool:
	var java = platform.java
	var manager = platform.manager
	var existing = manager.getNotificationChannel(CHANNEL_ID)
	if java.get_exception() != null:
		return false
	if existing != null:
		return true
	var channel_class = java.wrap("android.app.NotificationChannel")
	if channel_class == null:
		return false
	var channel = channel_class.NotificationChannel(CHANNEL_ID, CHANNEL_NAME, IMPORTANCE_HIGH)
	if channel == null or java.get_exception() != null:
		return false
	channel.setDescription(CHANNEL_DESCRIPTION)
	if java.get_exception() != null:
		return false
	manager.createNotificationChannel(channel)
	return java.get_exception() == null


static func _launch_intent(platform: Dictionary) -> Variant:
	var java = platform.java
	var context = platform.context
	var packages = context.getPackageManager()
	if packages == null or java.get_exception() != null:
		return null
	var package_name = context.getPackageName()
	if not package_name is String or package_name.is_empty() or java.get_exception() != null:
		return null
	var launch = packages.getLaunchIntentForPackage(package_name)
	if launch == null or java.get_exception() != null:
		return null
	if launch.addFlags(FLAG_ACTIVITY_SINGLE_TOP) == null or java.get_exception() != null:
		return null
	var pending = java.wrap("android.app.PendingIntent")
	if pending == null:
		return null
	var tap = pending.getActivity(context, 0, launch, FLAG_UPDATE_CURRENT | FLAG_IMMUTABLE)
	return tap if java.get_exception() == null else null


static func _post_failed() -> Dictionary:
	return _result("post_failed", "Android 通知提交失败，请检查系统通知设置。")


static func _result(code: String, message: String, ok: bool = false) -> Dictionary:
	return {"status": code, "message": message, "ok": ok}
