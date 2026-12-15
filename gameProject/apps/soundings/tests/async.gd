extends SceneTree
func _initialize():
	run.call_deferred()

func run():
	var app=load("res://main.tscn").instantiate()
	root.add_child(app)
	app.load_chart(OS.get_cmdline_user_args()[0])
	for i in 1200:
		await process_frame
		if app.texture and not app.rendering and not app.loading and app.queued_file.is_empty():
			break
	assert(app.error.is_empty() and app.info.format=="S-101")
	for i in 12:
		app.chart.pan(Vector2(7,0))
		app.changed()
		await process_frame
	for i in 300:
		await process_frame
		if not app.dirty and not app.rendering:
			break
	assert(app.info.revision==JSON.parse_string(app.chart.info()).revision)
	assert(app.chart.begin_render())
	for i in 300:
		if app.chart.poll_job()!=1:
			break
		await process_frame
	var pixels:PackedByteArray=app.chart.take_pixels()
	assert(not pixels.is_empty() and pixels==app.chart.render())
	if DisplayServer.get_name()!="headless":
		assert(app.texture.get_image().get_data()==pixels)
	var stats=JSON.parse_string(app.chart.metrics())
	assert(stats.memoryHits>0)
	print("Async viewer passed ",stats.backend," ",stats.memoryHits)
	quit()
