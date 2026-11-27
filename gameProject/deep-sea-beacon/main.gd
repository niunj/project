extends Control


func _ready() -> void:
	var message := "Godot %s / GDScript ready" % Engine.get_version_info()["string"]
	$Center/Status.text = "Deep Sea Beacon\n" + message
	print(message)
