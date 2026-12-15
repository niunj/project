extends SceneTree

func _initialize():
	run.call_deferred()

func run():
	var app=load("res://main.tscn").instantiate()
	root.add_child(app)
	await process_frame
	var path=OS.get_cmdline_user_args()[0]
	app.load_chart(path)
	await process_frame
	await process_frame
	app.picked=JSON.parse_string(app.chart.pick(Vector2(app.info.width,app.info.height)*0.5))
	assert(app.picked.hits.size()>0)
	app.show_details()
	assert(app.report.text.contains("DepthContour"))
	print("Details passed ",app.picked.hits.size()," hits")
	quit()
