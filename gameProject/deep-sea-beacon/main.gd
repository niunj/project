extends Control


func _ready() -> void:
	var menu_theme := Theme.new()
	menu_theme.default_font = preload("res://assets/fonts/NotoSansCJKsc-Regular.otf")
	theme = menu_theme
	$Center/Menu/Explorer.pressed.connect(_open.bind("res://terrain/planet_explorer.tscn"))
	$Center/Menu/Guide.pressed.connect(_open.bind("res://animation/motion_gallery.tscn"))
	$Center/Menu/Combat.pressed.connect(_open.bind("res://animation/combat_gallery.tscn"))


func _open(path: String) -> void:
	get_tree().change_scene_to_file(path)
