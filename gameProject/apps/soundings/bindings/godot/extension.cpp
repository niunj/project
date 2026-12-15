#include "soundings.h"
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/godot.hpp>
using namespace godot;

class ChartView : public RefCounted {
  GDCLASS(ChartView, RefCounted)
  snd_view *view = snd_create();
  snd_job *job = nullptr;
  int width = 960, height = 640;

protected:
  static void _bind_methods() {
    ClassDB::bind_method(D_METHOD("begin_load", "bytes"), &ChartView::begin_load);
    ClassDB::bind_method(D_METHOD("begin_render"), &ChartView::begin_render);
    ClassDB::bind_method(D_METHOD("poll_job"), &ChartView::poll_job);
    ClassDB::bind_method(D_METHOD("finish_load"), &ChartView::finish_load);
    ClassDB::bind_method(D_METHOD("take_pixels"), &ChartView::take_pixels);
    ClassDB::bind_method(D_METHOD("cancel_job"), &ChartView::cancel_job);
    ClassDB::bind_method(D_METHOD("metrics"), &ChartView::metrics);
    ClassDB::bind_method(D_METHOD("use_gpu", "enabled"), &ChartView::use_gpu);
    ClassDB::bind_method(D_METHOD("cache_directory", "path"), &ChartView::cache_directory);
    ClassDB::bind_method(D_METHOD("last_error"), &ChartView::last_error);
    ClassDB::bind_method(D_METHOD("load_cell", "bytes"), &ChartView::load_cell);
    ClassDB::bind_method(D_METHOD("apply_update", "bytes"), &ChartView::apply_update);
    ClassDB::bind_method(D_METHOD("set_time", "index"), &ChartView::set_time);
    ClassDB::bind_method(D_METHOD("feature_json", "index"), &ChartView::feature_json);
    ClassDB::bind_method(D_METHOD("diagnostics"), &ChartView::diagnostics);
    ClassDB::bind_method(D_METHOD("demo"), &ChartView::demo);
    ClassDB::bind_method(D_METHOD("fit"), &ChartView::fit);
    ClassDB::bind_method(D_METHOD("pan", "delta"), &ChartView::pan);
    ClassDB::bind_method(D_METHOD("zoom", "factor", "anchor"),
                         &ChartView::zoom);
    ClassDB::bind_method(D_METHOD("style", "layers", "night"),
                         &ChartView::style);
    ClassDB::bind_method(D_METHOD("resize", "size"), &ChartView::resize);
    ClassDB::bind_method(D_METHOD("render"), &ChartView::render);
    ClassDB::bind_method(D_METHOD("info"), &ChartView::info);
    ClassDB::bind_method(D_METHOD("pick", "position"), &ChartView::pick);
  }

public:
  ~ChartView() override { cancel_job(); snd_destroy(view); }
  void cancel_job() {
    if (job) {
      snd_job_cancel(job);
      snd_job_destroy(job);
      job = nullptr;
    }
  }
  bool begin_load(const PackedByteArray &bytes) {
    if (job || bytes.size() > 67108864) return false;
    job = snd_open_async(view, bytes.ptr(), bytes.size());
    return job != nullptr;
  }
  bool begin_render() {
    if (job) return false;
    job = snd_render_async(view);
    return job != nullptr;
  }
  int poll_job() { return snd_job_poll(job, nullptr); }
  String last_error() const { return String::utf8(snd_error(view)); }
  String finish_load() {
    if (poll_job() == SND_RUNNING) return "Job still running";
    bool ok = snd_job_finish(view, job, nullptr, 0);
    cancel_job();
    return ok ? String() : last_error();
  }
  PackedByteArray take_pixels() {
    PackedByteArray data;
    if (poll_job() == SND_RUNNING) return data;
    if (data.resize(width * height * 4) != OK ||
        !snd_job_finish(view, job, data.ptrw(), data.size())) data.clear();
    cancel_job();
    return data;
  }
  bool use_gpu(bool enabled) { return snd_set_backend(view, enabled ? SND_WGPU : SND_CPU); }
  bool cache_directory(const String &path) {
    auto s = path.utf8();
    return snd_configure_cache(view, 64, 48, 64,
        reinterpret_cast<const uint8_t *>(s.get_data()), s.length(), path.is_empty() ? 0 : 256);
  }
  String metrics() const { return String::utf8(snd_metrics(view)); }
  String load_cell(const PackedByteArray &bytes) {
    if (bytes.size() > 67108864)
      return "Cell exceeds 64 MiB";
    if (!snd_open(view, bytes.ptr(), bytes.size()))
      return String::utf8(snd_error(view));
    return String();
  }
  String apply_update(const PackedByteArray &bytes) {
    if (bytes.size() > 67108864) return "Update exceeds 64 MiB";
    return snd_apply_update(view, bytes.ptr(), bytes.size()) ? String() : String::utf8(snd_error(view));
  }
  bool set_time(int index) { return snd_set_time(view, index) != 0; }
  String feature_json(int index) const {
    const char *s = snd_feature_json(view, index);
    return s ? String::utf8(s) : String();
  }
  String diagnostics() const { return String::utf8(snd_diagnostics(view)); }
  void demo() { snd_demo(view); }
  void fit() { snd_fit(view); }
  void pan(Vector2 delta) { snd_pan(view, delta.x, delta.y); }
  void zoom(double factor, Vector2 p) { snd_zoom(view, factor, p.x, p.y); }
  void style(int layers, bool night) { snd_style(view, layers, night); }
  bool resize(Vector2i size) {
    if (!snd_resize(view, size.x, size.y))
      return false;
    width = size.x;
    height = size.y;
    return true;
  }
  PackedByteArray render() {
    PackedByteArray data;
    if (data.resize(width * height * 4) != OK ||
        !snd_render(view, data.ptrw(), data.size()))
      return {};
    return data;
  }
  String info() const { return String::utf8(snd_info(view)); }
  String pick(Vector2 p) const {
    return String::utf8(snd_pick(view, p.x, p.y));
  }
};
static void init(ModuleInitializationLevel level) {
  if (level == MODULE_INITIALIZATION_LEVEL_SCENE)
    GDREGISTER_CLASS(ChartView);
}
static void uninit(ModuleInitializationLevel) {}
extern "C" GDExtensionBool GDE_EXPORT soundings_init(
    GDExtensionInterfaceGetProcAddress addr, GDExtensionClassLibraryPtr lib,
    GDExtensionInitialization *initialization) {
  GDExtensionBinding::InitObject obj(addr, lib, initialization);
  obj.register_initializer(init);
  obj.register_terminator(uninit);
  obj.set_minimum_library_initialization_level(
      MODULE_INITIALIZATION_LEVEL_SCENE);
  return obj.init();
}
