extends Control

const LAYERS := ["陆地与岸线", "水深区与等深线", "水深标注", "航标与灯光", "其他要素", "经纬网"]
const SWATCH := [0xe5ce96ff,0x5bb2c1ff,0x396685ff,0xe47454ff,0x9c83abff,0x98adafff]
var chart := ChartView.new()
var font := SystemFont.new()
var bold := SystemFont.new()
var texture: ImageTexture
var info: Dictionary
var picked := {}
var selection := Vector2.ZERO
var viewport := Rect2()
var buttons := {}
var mouse_start := Vector2.ZERO
var last := Vector2.ZERO
var dragging := false
var touches := {}
var moved := false
var layers := 63
var night := false
var sheet := false
var compact := false
var dirty := true
var background := false
var rendering := false
var pan_preview := Vector2.ZERO
var loading := false
var queued_file := PackedByteArray()
var ratio := 1.0
var ui := 1.0
var screen := Vector2.ZERO
var error := ""
var dialog := FileDialog.new()
var properties := AcceptDialog.new()
var report := TextEdit.new()
var paper:Color
var ink:Color
var subdued:Color
var border:Color
var accent:Color

func _ready():
	font.font_names = PackedStringArray(["Noto Sans CJK SC","Microsoft YaHei","PingFang SC","Noto Sans","Arial"])
	bold.font_names = font.font_names
	bold.font_weight = 700
	dialog.access = FileDialog.ACCESS_FILESYSTEM
	dialog.file_mode = FileDialog.FILE_MODE_OPEN_FILE
	dialog.title = "打开海图、更新、栅格或航警"
	dialog.filters = PackedStringArray(["*.000,*.h5,*.hdf5,*.GML,*.gml ; ENC / S-100", "* ; 全部文件（含 .001 等更新）"])
	dialog.use_native_dialog = true
	add_child(dialog)
	add_child(properties)
	properties.add_child(report)
	properties.get_ok_button().text="关闭"
	report.editable=false
	report.wrap_mode=TextEdit.LINE_WRAPPING_BOUNDARY
	report.add_theme_font_override("font",font)
	dialog.file_selected.connect(load_chart)
	get_window().files_dropped.connect(func(files): if files.size(): load_chart(files[0]))
	resized.connect(layout)
	var args := OS.get_cmdline_user_args()
	if "--gpu" in args and not chart.use_gpu(true):
		push_warning("GPU 初始化失败，使用 CPU  ·  " + chart.last_error())
	if "--disk-cache" in args and not chart.cache_directory(ProjectSettings.globalize_path("user://cache")):
		push_warning(chart.last_error())
	layout()
	var export_image := false
	for arg in OS.get_cmdline_user_args():
		if arg.get_extension().to_lower() in ["gml","h5","hdf5"] or arg.get_extension().is_valid_int():
			load_chart(arg)
		if arg.begins_with("--capture="):
			export_image = true
			capture.call_deferred(arg.trim_prefix("--capture="))

	background = not export_image and (DisplayServer.get_name() != "headless" or "--async" in args)

func capture(path:String):
	await get_tree().process_frame
	await RenderingServer.frame_post_draw
	get_viewport().get_texture().get_image().save_png(path)
	get_tree().quit()

func load_chart(path:String):
	var file := FileAccess.open(path, FileAccess.READ)
	if not file or file.get_length() > 67108864 or file.get_length() == 0:
		error = "无法打开文件或图幅超过 64 MiB"
	else:
		var ext:=path.get_extension()
		var bytes:=file.get_buffer(file.get_length())
		var update := ext.length()==3 and ext.is_valid_int() and int(ext)>0
		if background and not update:
			queued_file = bytes
			error = ""
			queue_redraw()
			return
		if update and (loading or not queued_file.is_empty()):
			error = "请等基础图幅加载完成后再应用更新"
		else:
			error = chart.apply_update(bytes) if update else chart.load_cell(bytes)
	if error.is_empty():
		changed()
	else:
		queue_redraw()

func layout():
	if size.x < 16 or size.y < 16:
		return
	if OS.has_feature("mobile"):
		ui = clampf(DisplayServer.screen_get_dpi()/160.0,1.0,3.5)
	ui = minf(ui, size.x/350.0)
	ui = minf(ui, size.y/330.0)
	screen = size/ui
	compact = screen.x < 800 or screen.y < 635
	var x := 0.0 if compact else 248.0
	var top := 62.0 if compact else 72.0
	viewport = Rect2(x,top,maxf(1,screen.x-x),maxf(1,screen.y-top-36))
	ratio = minf(1.0, 3200.0 / maxf(viewport.size.x,viewport.size.y))
	if chart.resize(Vector2i(viewport.size*ratio)):
		chart.fit()
		changed()

func changed():
	picked.clear()
	error = ""
	dirty = true
	queue_redraw()

func _process(_dt):
	if loading:
		if chart.poll_job() == 1:
			return
		loading = false
		error = chart.finish_load()
		if error.is_empty():
			changed()
		else:
			queue_redraw()
	if rendering:
		if chart.poll_job() == 1:
			return
		rendering = false
		if dirty or not queued_file.is_empty():
			chart.cancel_job()
		else:
			present(chart.take_pixels())
	if not queued_file.is_empty():
		loading = chart.begin_load(queued_file)
		queued_file = PackedByteArray()
		if not loading:
			error = chart.last_error()
		queue_redraw()
		return
	if not dirty:
		return
	dirty = false
	if background:
		rendering = chart.begin_render()
		if rendering:
			return
	present(chart.render())

func present(data:PackedByteArray):
	if data.is_empty():
		error = "图像绘制失败  " + chart.last_error()
		queue_redraw()
		return
	pan_preview = Vector2.ZERO
	info = JSON.parse_string(chart.info())
	var img := Image.create_from_data(int(info.width),int(info.height),false,Image.FORMAT_RGBA8,data)
	if texture and Vector2i(texture.get_size()) == img.get_size():
		texture.update(img)
	else:
		texture = ImageTexture.create_from_image(img)
	queue_redraw()

func box(r:Rect2,c:Color,radius:int=0,stroke:Color=Color.TRANSPARENT,shadow:=false):
	var s := StyleBoxFlat.new()
	s.bg_color=c
	s.set_corner_radius_all(radius)
	if stroke.a>0:
		s.border_color=stroke
		s.set_border_width_all(1)
	if shadow:
		s.shadow_color=Color(0.04,0.16,0.19,0.12)
		s.shadow_size=8
		s.shadow_offset=Vector2(0,3)
	draw_style_box(s,r)

func label(s:String,x:float,y:float,n:int,c:Color,strong:=false,width:float=-1,center:=false):
	var f:Font=bold if strong else font
	var display:=s.replace("\n"," ")
	if width>0:
		display=display.left(120)
		while display.length()>1 and f.get_string_size(display,HORIZONTAL_ALIGNMENT_LEFT,-1,n).x>width:
			display=display.left(display.length()-2)+"…"
	draw_string(f,Vector2(x,y),display,HORIZONTAL_ALIGNMENT_CENTER if center else HORIZONTAL_ALIGNMENT_LEFT,width,n,c)

func button(id:String,r:Rect2,title:String,active:=false,large:=false):
	buttons[id]=r
	box(r,accent if active else paper,9,Color.TRANSPARENT if active else border)
	label(title,r.position.x,r.get_center().y+(8 if large else 5),23 if large else 14,Color.WHITE if active else ink,true,r.size.x,true)

func panel(x:float,y:float,w:float):
	label("当前图幅",x+20,y+30,13,subdued,true)
	label(str(info.name),x+20,y+62,19,ink,true,w-40)
	var meta:="%s   /   %d 个要素"%[info.format,int(info.features)]
	if info.grid!=null: meta="%s   /   %d × %d"%[info.format,info.grid.columns,info.grid.rows]
	label(meta,x+20,y+88,13,subdued)
	draw_line(Vector2(x+20,y+110),Vector2(x+w-20,y+110),border)
	label("显示图层",x+20,y+140,14,ink,true)
	var shown:=[1,5] if info.grid!=null else [0,1,2,3,4,5]
	for row in shown.size():
		var i:int=shown[row]
		var cy:=y+171+row*40
		draw_circle(Vector2(x+26,cy),5,Color.hex(SWATCH[i]))
		label("产品栅格" if i==1 and info.grid!=null else LAYERS[i],x+43,cy+5,14,ink)
		var on:bool=(layers & (1<<i))!=0
		box(Rect2(x+w-54,cy-10,34,20),accent if on else border,10)
		draw_circle(Vector2(x+w-(30 if on else 44),cy),7,Color.WHITE)
		buttons[str(i)]=Rect2(x+10,cy-18,w-20,36)
	if info.grid!=null:
		var colors:Array
		var unit:String
		match info.format:
			"S-102":
				colors=[Color("ccf2e4"),Color("0d477a")]
				unit="水深    0 至 53.6 m  ·  对数"
			"S-104":
				colors=[Color("175ca3"),Color("fbbb5f")]
				unit="水位    −5 至 5 m"
			_:
				colors=[Color("c0efe5"),Color("274691")]
				unit="流速    0 至 3 kn"
		label(unit,x+20,y+267,14,ink,true,w-40)
		for j in 80:
			var col:Color=colors[0].lerp(colors[1],j/79.0)
			if night: col=col.darkened(0.52)
			draw_rect(Rect2(x+20+j*(w-40)/80.0,y+282,(w-40)/80.0+0.5,12),col)
		label("范围外使用端点颜色",x+20,y+322,13,subdued)
		label("点击图面查询原始数值",x+20,y+350,13,subdued)
	button("demo",Rect2(x+20,y+407,w-40,38),"载入演示海图")
	if not compact:
		label("未加密数据  ·  简化符号",x+20,screen.y-88,13,subdued)
		label("ENC   /   HDF5   /   GML",x+20,screen.y-63,13,subdued)

func _draw():
	if not texture or info.is_empty():
		return
	draw_set_transform(Vector2.ZERO,0,Vector2.ONE*ui)
	paper=Color("172a38") if night else Color("ffffff")
	ink=Color("e6f3f7") if night else Color("193640")
	subdued=Color("a3bac4") if night else Color("58727a")
	border=Color("375460") if night else Color("dbe5e6")
	accent=Color("087c76") if night else Color("00776d")
	buttons.clear()
	draw_rect(Rect2(Vector2.ZERO,screen),paper)
	var displayed := Rect2(viewport.position+pan_preview,viewport.size)
	var clipped := viewport.intersection(displayed)
	if clipped.has_area():
		var scale_px := texture.get_size()/viewport.size
		draw_texture_rect_region(texture,clipped,Rect2((clipped.position-displayed.position)*scale_px,clipped.size*scale_px))
	var x:=screen.x
	var y:=screen.y
	var mid:=viewport.position.y*0.5
	var logo:=Vector2(33,mid)
	draw_circle(logo,18,accent)
	draw_colored_polygon(PackedVector2Array([logo+Vector2(6,-13),logo+Vector2(4,9),logo+Vector2(-2,4),logo+Vector2(-11,5)]),Color.WHITE)
	label("潮图",61,mid+7,21,ink,true)
	if not compact:
		label("SOUNDINGS",121,mid+5,14,subdued,true)
		label("海图查看器",270,mid+5,15,ink,true)
		label("拖动平移   ·   滚轮缩放   ·   单击查询",379,mid+5,13,subdued,false,maxf(1,x-640))
		panel(0,72,248)
	else:
		button("layers",Rect2(x-229,mid-19,60,38),"图层",sheet)
	button("night",Rect2(x-159,mid-19,60,38),"日间" if night else "夜间")
	button("open",Rect2(x-91,mid-19,79,38),"打开" if compact else "打开海图",true)
	draw_line(Vector2(0,viewport.position.y),Vector2(x,viewport.position.y),border)
	var cx:=x-42
	var cy:=viewport.position.y+(32 if y<400 else 54)
	draw_circle(Vector2(cx,cy),23,paper)
	draw_arc(Vector2(cx,cy),22,0,TAU,56,border,1.2,true)
	label("N",cx-5,cy-6,11,ink,true)
	draw_colored_polygon(PackedVector2Array([Vector2(cx,cy-3),Vector2(cx-7,cy+12),Vector2(cx,cy+8),Vector2(cx+7,cy+12)]),Color("ed6e50"))
	var by:=y-204
	button("plus",Rect2(cx-21,by,42,42),"+",false,true)
	button("minus",Rect2(cx-21,by+45,42,42),"−",false,true)
	button("fit",Rect2(cx-21,by+96,42,42),"全图")
	var sx:=viewport.position.x+17
	if info.withdrawn:
		box(Rect2(sx,viewport.position.y+56,250,44),paper,9,border,true)
		label("图幅已撤销，请打开替代图幅",sx+12,viewport.position.y+84,14,Color("df613a"),true)
	elif info.grid!=null and info.grid.count>1:
		var ty:=viewport.position.y+55
		box(Rect2(sx,ty,246,40),paper,9,border,true)
		button("previous",Rect2(sx,ty,38,40),"‹")
		button("next",Rect2(sx+208,ty,38,40),"›")
		label(str(info.grid.time),sx+39,ty+25,13,ink,true,168,true)
	var d:=pow(10.0,floor(log(float(info.mpp)*100.0)/log(10.0)))
	if d*5<=info.mpp*115: d*=5
	elif d*2<=info.mpp*115: d*=2
	var sw:=d/float(info.mpp)
	box(Rect2(sx,y-93,maxf(82,sw+24),42),paper,7,border)
	label(("%.1f km"%(d/1000.0)) if d>=1000 else ("%.0f m"%d),sx+10,y-73,12,ink,true)
	draw_polyline(PackedVector2Array([Vector2(sx+10,y-66),Vector2(sx+10,y-61),Vector2(sx+10+sw,y-61),Vector2(sx+10+sw,y-66)]),ink,1.5)
	draw_rect(Rect2(0,y-36,x,36),paper)
	draw_line(Vector2(0,y-36),Vector2(x,y-36),border)
	label("仅供查看 · 禁止导航",14,y-13,12,Color("cf6b36") if not night else Color("f4b471"),true)
	var coord:="%.5f°,  %.5f°"%[info.lon,info.lat]
	label(coord,x-176,y-13,12,subdued)
	if not compact:
		var state:="简化显示"
		if info.edition>0: state="版次 %d  ·  更新 %d"%[info.edition,info.update]
		label("WGS 84   /   墨卡托   ·   %s   ·   略过 %d 条"%[state,info.skipped],268,y-13,12,subdued)
	elif not sheet:
		box(Rect2(sx-4,viewport.position.y+14,minf(x-92,230),32),paper,7,border)
		label(str(info.name)+"  ·  "+str(info.format),sx+6,viewport.position.y+36,13,ink,true,minf(210,x-114))
	if not picked.is_empty():
		draw_circle(selection,9,accent,false,2.5,true)
		draw_circle(selection,3,accent)
		var w:=minf(324,viewport.size.x-98)
		var f:Dictionary=picked.get("feature",{})
		var a:Dictionary=f.get("attributes",{})
		var desc:="%.6f°,  %.6f°"%[picked.lon,picked.lat]
		var details:=""
		if f.get("depth")!=null: details="水深 %.1f m   "%f.depth
		for k in a:
			if k!="OBJL":details+=str(k)+" = "+str(a[k])+"    "
		if info.grid!=null:
			match info.format:
				"S-102": details="水深 %s m   不确定度 %s"%[a.get("depth","—"),a.get("uncertainty","—")]
				"S-104": details="水位 %s m   趋势 %s"%[a.get("waterLevelHeight","—"),a.get("waterLevelTrend","—")]
				"S-111": details="流速 %s kn   流向 %s°"%[a.get("surfaceCurrentSpeed","—"),a.get("surfaceCurrentDirection","—")]
		if info.format=="S-124": details=str(a.get("information",""))
		var card:=Rect2(sx,y-224,w,116)
		box(card,paper,12,border,true)
		label(str(f.get("type","坐标"))+"  "+str(a.get("name","")),sx+13,y-195,16,ink,true,w-53)
		label(desc,sx+13,y-168,13,subdued,false,w-115)
		if picked.get("hits",[]).size()>0:
			button("details",Rect2(sx+w-100,y-191,87,32),"详情 · %d"%picked.hits.size())
		label(details if details else "当前位置",sx+13,y-137,13,ink,false,w-26)
		buttons["close"]=Rect2(sx+w-42,y-224,42,42)
		label("×",sx+w-28,y-194,20,subdued)
	if compact and sheet:
		draw_rect(viewport,Color(0,0,0,0.16))
		buttons.erase("plus")
		buttons.erase("minus")
		buttons.erase("fit")
		buttons.erase("close")
		buttons.erase("details")
		buttons.erase("next")
		buttons.erase("previous")
		if viewport.size.y >= 468:
			box(Rect2(8,viewport.position.y+4,260,460),paper,12,border,true)
			panel(8,viewport.position.y+4,260)
		else:
			var pw:=minf(460,x-16)
			box(Rect2(8,66,pw,204),paper,12,border,true)
			label(str(info.name)+"  ·  "+str(info.format),20,92,14,ink,true,pw-24)
			for i in 6:
				var row:=floori(i/2.0)
				button(str(i),Rect2(19+(i%2)*(pw/2-6),104+row*39,pw/2-16,34),LAYERS[i],bool(layers&(1<<i)))
			button("demo",Rect2(19,222,pw-22,36),"载入演示海图")
	if loading or not queued_file.is_empty():
		box(Rect2(sx,viewport.position.y+18,163,40),paper,8,border,true)
		label("正在解析海图…",sx+16,viewport.position.y+44,14,accent,true)
	elif not error.is_empty():
		var w:=minf(viewport.size.x-40,475)
		box(Rect2(sx,viewport.position.y+18,w,46),Color("9e422e"),8)
		label(error,sx+12,viewport.position.y+47,14,Color.WHITE,false,w-25)

func show_details():
	var lines:=PackedStringArray()
	for index in picked.hits.slice(0,64):
		var f:Dictionary=JSON.parse_string(chart.feature_json(int(index)))
		lines.append("%s   #%d   ·   %s"%[f.type,f.id,f.geometry])
		for key in f.attributes:
			lines.append("  %s    %s"%[key,f.attributes[key]])
		for record in f.records:
			if record.labels.size(): lines.append("  %s    %s"%[record.name,", ".join(record.labels)])
		lines.append("")
	if picked.hits.size()>64: lines.append("仅显示前 64 项")
	report.text="\n".join(lines)
	report.add_theme_font_size_override("font_size",int(15*ui))
	report.scroll_vertical=0
	properties.title="命中 %d 个物标"%picked.hits.size()
	properties.popup_centered_clamped(Vector2i(540*ui,560*ui),0.9)

func action(id:String):
	match id:
		"details":
			show_details()
			return
		"open":
			sheet=false
			dialog.popup_centered_ratio(0.8)
		"layers":
			sheet=not sheet
			queue_redraw()
			return
		"demo":
			queued_file = PackedByteArray()
			chart.demo()
			sheet=false
		"night": night=not night
		"previous","next": chart.set_time(clampi(int(info.grid.active)+(1 if id=="next" else -1),0,int(info.grid.count)-1))
		"fit": chart.fit()
		"plus","minus": chart.zoom(1.5 if id=="plus" else 1/1.5,viewport.size*ratio/2)
		"close": picked.clear()
		_: layers ^= 1<<int(id)
	chart.style(layers,night)
	changed()

func press(p:Vector2):
	for id in buttons.keys():
		if buttons[id].has_point(p):
			action(id)
			return
	if compact and sheet:
		sheet=false
		queue_redraw()
		return
	if viewport.has_point(p):
		mouse_start=p
		last=p
		dragging=true
		moved=false

func drag(p:Vector2):
	if dragging and (moved or p.distance_to(mouse_start)>3):
		moved=true
		pan_preview += p-last
		chart.pan((p-last)*ratio)
		last=p
		changed()

func release(p:Vector2):
	if dragging and not moved and viewport.has_point(p):
		picked=JSON.parse_string(chart.pick((p-viewport.position)*ratio))
		selection=p
		error=""
		queue_redraw()
	dragging=false

func _gui_input(event):
	if event is InputEventMouseButton:
		var p:Vector2=event.position/ui
		if event.button_index==MOUSE_BUTTON_LEFT:
			if event.pressed: press(p)
			else: release(p)
		elif event.pressed and viewport.has_point(p) and event.button_index in [4,5]:
			chart.zoom(1.25 if event.button_index==4 else 0.8,(p-viewport.position)*ratio)
			changed()
	elif event is InputEventMouseMotion: drag(event.position/ui)
	elif event is InputEventScreenTouch:
		var p:Vector2=event.position/ui
		if event.pressed:
			touches[event.index]=p
			if touches.size()==1: press(p)
			else: dragging=false
		else:
			touches.erase(event.index)
			release(p)
	elif event is InputEventMagnifyGesture:
		chart.zoom(event.factor,(event.position/ui-viewport.position)*ratio)
		changed()
	elif event is InputEventScreenDrag and touches.has(event.index):
		var p:Vector2=event.position/ui
		if touches.size()==2:
			var other:Vector2=touches[touches.keys()[1] if touches.keys()[0]==event.index else touches.keys()[0]]
			var old:Vector2=touches[event.index]
			chart.zoom(p.distance_to(other)/maxf(old.distance_to(other),1),((old+other)/2-viewport.position)*ratio)
			chart.pan((p-old)*ratio/2)
			changed()
		else: drag(p)
		touches[event.index]=p

func _unhandled_key_input(event):
	if event.is_pressed():
		match event.keycode:
			KEY_F: action("fit")
			KEY_N: action("night")
			KEY_O: action("open")
			KEY_ESCAPE: sheet=false; picked.clear(); queue_redraw()
