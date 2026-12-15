extends SceneTree

func _initialize():
	var chart := ChartView.new()
	assert(chart.resize(Vector2i(960,640)))
	for path in OS.get_cmdline_user_args():
		var bytes := FileAccess.get_file_as_bytes(path)
		if path.get_extension().is_valid_int() and int(path.get_extension())>0:
			assert(chart.apply_update(bytes)=="")
			var updated:Dictionary=JSON.parse_string(chart.info())
			assert(updated.update==int(path.get_extension()))
			print("Update passed ",updated.update," withdrawn ",updated.withdrawn)
			continue
		assert(chart.load_cell(bytes) == "")
		var info:Dictionary = JSON.parse_string(chart.info())
		if info.grid!=null:
			if info.grid.count>1: assert(chart.set_time(int(info.grid.count)-1))
		else:
			assert(info.name == path.get_file())
			assert(JSON.parse_string(chart.feature_json(0)).has("paths"))
		assert(JSON.parse_string(chart.diagnostics()).has("counts"))
		var before := chart.render()
		assert(before.size() == 960*640*4)
		assert(chart.load_cell(PackedByteArray([1,2,3])) != "")
		assert(before == chart.render())
		chart.style(63,true)
		assert(before != chart.render())
		chart.style(63,false)
		var p:Dictionary = JSON.parse_string(chart.pick(Vector2(480,320)))
		if path.ends_with("101AA00DS0011.000"):
			assert(p.feature.type == "DepthContour")
			assert(p.feature.attributes.valueOfDepthContour == "6")
		print("Godot passed ", info.name," / ",info.features)
	quit()
