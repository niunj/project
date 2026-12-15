#ifndef SOUNDINGS_H
#define SOUNDINGS_H
#include <stdint.h>
#if defined(_WIN32) && defined(SND_SHARED)
#ifdef SND_BUILD
#define SND_API __declspec(dllexport)
#else
#define SND_API __declspec(dllimport)
#endif
#else
#define SND_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
typedef struct snd_view snd_view;
enum snd_layer {
  SND_LAND = 1,
  SND_DEPTH = 2,
  SND_SOUNDINGS = 4,
  SND_MARKS = 8,
  SND_OTHER = 16,
  SND_GRID = 32,
  SND_ALL = 63
};
/* ABI 1.2. Existing 1.0 and 1.1 calls retain their original signatures.
   One thread at a time per handle. Different handles may run concurrently.
   All coordinates use longitude then latitude in WGS 84 decimal degrees.
   Pixels start at the upper-left corner. Distances are in metres. */
enum snd_shape { SND_AREA=1, SND_LINE=2, SND_POINTS=3 };
enum snd_feature_flag { SND_METADATA=1, SND_ELIGIBLE=2 };
enum snd_product { SND_S57=57, SND_S101=101, SND_S102=102, SND_S104=104,
                   SND_S111=111, SND_S124=124 };
enum snd_section { SND_FEATURES=1, SND_ATTRIBUTES=2, SND_INFORMATION=3 };
typedef struct snd_point { double x, y, z; } snd_point; /* z is NaN if absent */
typedef struct snd_camera {
  double lon, lat, mpp;
  uint32_t width, height, layers, night, revision, reserved;
} snd_camera;
typedef struct snd_grid_value { float primary, secondary; } snd_grid_value;
typedef struct snd_feature {
  uint32_t id, shape, layer, paths, attributes, flags;
  double west, south, east, north;
} snd_feature;

/* Lifecycle and discovery. High 16 bits = ABI major, low 16 bits = minor. */
SND_API uint32_t snd_abi(void);
SND_API uint32_t snd_api_version(void);
SND_API const char *snd_capabilities(snd_view *);
SND_API snd_view *snd_create(void);
SND_API void snd_destroy(snd_view *view);
/* One caller per handle. Status 1 = success, 0 = error. Input bytes are
   borrowed for this call only. Failed loads leave the previous chart intact. */
SND_API int32_t snd_open(snd_view *, const uint8_t *data, uint32_t length);
/* Apply one contiguous update. Withdrawal succeeds and clears the scene. */
SND_API int32_t snd_apply_update(snd_view *, const uint8_t *data, uint32_t length);
SND_API int32_t snd_demo(snd_view *);

/* Viewport and display. Scale is ground metres/pixel at the centre. */
SND_API int32_t snd_get_camera(snd_view *, snd_camera *out);
SND_API int32_t snd_set_camera(snd_view *, double lon, double lat, double mpp);
SND_API int32_t snd_geo_to_pixel(snd_view *, double lon, double lat, snd_point *out);
SND_API int32_t snd_pixel_to_geo(snd_view *, double x, double y, snd_point *out);
SND_API int32_t snd_set_type_visible(snd_view *, const uint8_t *type_utf8,
                                      uint32_t bytes, int32_t visible);
SND_API int32_t snd_resize(snd_view *, int32_t width, int32_t height);
SND_API void snd_fit(snd_view *);
SND_API void snd_pan(snd_view *, double dx, double dy);
SND_API void snd_zoom(snd_view *, double factor, double pixel_x,
                      double pixel_y);
SND_API void snd_style(snd_view *, uint32_t layers, int32_t night);
/* Caller owns width * height * 4 bytes, opaque RGBA, top row first. */
SND_API int32_t snd_render(snd_view *, uint8_t *rgba, uint32_t capacity);
/* Stride and capacity in bytes. Row padding is untouched. */
SND_API int32_t snd_render_stride(snd_view *, uint8_t *rgba, uint32_t capacity,
                                  uint32_t stride);

/* JSON results are borrowed NUL-terminated UTF-8 until next JSON result or
   destruction. New queries return NULL on failure. Check snd_error promptly.
   snd_copy_reply returns required bytes including NUL and only writes if it fits.
   snd_error is independent of the reply and is never freed by the caller. */
SND_API uint32_t snd_copy_reply(const snd_view *, uint8_t *out, uint32_t capacity);
SND_API const char *snd_diagnostics(snd_view *);
SND_API const char *snd_catalogue(snd_view *, uint32_t product, uint32_t section);

/* Vector indices are zero-based and expire after successful load/update/demo.
   Catalogues, searches and bounds include hidden records. Bounds test uses
   bounding boxes. Pick returns the best feature and ordered hit indices. */
SND_API uint32_t snd_feature_count(const snd_view *);
SND_API int32_t snd_feature_get(snd_view *, uint32_t index, snd_feature *out);
SND_API const char *snd_attribute(snd_view *, uint32_t index, uint32_t attribute);
SND_API const char *snd_feature_json(snd_view *, uint32_t index);
SND_API uint32_t snd_path_size(snd_view *, uint32_t index, uint32_t path);
SND_API int32_t snd_path_copy(snd_view *, uint32_t index, uint32_t path,
                               snd_point *out, uint32_t capacity_in_points);
SND_API const char *snd_search(snd_view *, const uint8_t *text_utf8,
                                uint32_t bytes, uint32_t offset, uint32_t limit);
SND_API const char *snd_query_bounds(snd_view *, double west, double south,
                                     double east, double north);

/* Raster frames are zero-based. Static bathymetry has one undated frame.
   Nearest grid sample returns JSON null outside coverage or at fill values. */
SND_API const char *snd_grid_info(snd_view *);
/* Active frame, native row order from grid origin, tightly packed pairs in
   grid_info.fields order. Missing values are NaN. Capacity counts pairs. */
SND_API int32_t snd_grid_read(snd_view *, uint32_t column, uint32_t row,
                              uint32_t width, uint32_t height,
                              snd_grid_value *out, uint32_t capacity);
SND_API uint32_t snd_time_count(const snd_view *);
SND_API const char *snd_time_at(snd_view *, uint32_t index);
SND_API int32_t snd_set_time(snd_view *, uint32_t index);
SND_API const char *snd_sample(snd_view *, double lon, double lat);

/* ABI 1.2. Backends and budgets (MiB). Native disk cache is opt-in.
   A failed switch leaves the active backend unchanged. */
enum snd_backend { SND_CPU=0, SND_WGPU=1 };
enum snd_event { SND_CHANGED=1, SND_ERROR=2 };
SND_API int32_t snd_set_backend(snd_view *, uint32_t backend);
SND_API int32_t snd_configure_cache(snd_view *, uint32_t tiles, uint32_t grid_per_layer,
                                    uint32_t gpu, const uint8_t *directory_utf8,
                                    uint32_t bytes, uint32_t disk);
SND_API int32_t snd_clear_cache(snd_view *, int32_t include_disk);
SND_API const char *snd_metrics(snd_view *);
SND_API uint32_t snd_take_events(snd_view *); /* returns and clears coalesced flags */

/* Visible base tiles, followed separately by transparent premultiplied overlay.
   Clip x/y to viewport. A key contains 32 bytes, RGBA contains side*side*4.
   Both pointers expire when the callback returns. No re-entry. Return 1 to continue. */
typedef int32_t (*snd_tile_fn)(void *user, const uint8_t *key, int32_t x, int32_t y,
                              uint32_t side, const uint8_t *rgba);
SND_API int32_t snd_visit_tiles(snd_view *, snd_tile_fn callback, void *user);
/* Copy 4 x 16 R8 mask bytes and 4 repeat lengths for host line shaders. */
SND_API int32_t snd_line_atlas(uint8_t *mask, uint32_t capacity, uint8_t *periods, uint32_t count);
SND_API int32_t snd_render_overlay(snd_view *, uint8_t *rgba, uint32_t capacity);
SND_API int32_t snd_render_region(snd_view *, uint32_t x, uint32_t y, uint32_t width,
                                  uint32_t height, uint8_t *rgba, uint32_t capacity, uint32_t stride);

/* Ordered additional datasets. ID 0 signals failure. Base dataset remains independent.
   Increasing z, then ID. Opacity is 0..1. Indices in snd_pick.overlays are layer-local. */
SND_API uint32_t snd_layer_add(snd_view *, const uint8_t *data, uint32_t length);
typedef struct snd_dataset_bytes { const uint8_t *data; uint32_t length; } snd_dataset_bytes;
/* Atomic batch import. Output capacity counts IDs, input order is preserved. */
SND_API int32_t snd_layer_import(snd_view *, const snd_dataset_bytes *datasets,
                                uint32_t count, uint32_t *ids, uint32_t capacity);
SND_API const char *snd_layers(snd_view *);
SND_API int32_t snd_layer_set(snd_view *, uint32_t id, int32_t visible, float opacity, int32_t z);
SND_API int32_t snd_layer_time(snd_view *, uint32_t id, uint32_t index);
SND_API int32_t snd_layer_remove(snd_view *, uint32_t id);
/* Replace annotation array (UTF-8). See docs/abi.md for JSON schema. */
SND_API int32_t snd_annotations(snd_view *, const uint8_t *json, uint32_t bytes);
/* Approximate spherical polyline length and closed area. */
SND_API const char *snd_measure(snd_view *, const snd_point *points, uint32_t count);

#if !defined(__wasm32__)
/* Non-recursive candidate filenames. No file content is loaded. */
SND_API const char *snd_scan_directory(snd_view *, const uint8_t *directory_utf8, uint32_t bytes);
/* Native snapshot jobs. One caller per job. Inputs copied before return.
   Finish once on originating view. For open use NULL,0. A render made obsolete by
   a view change fails. Cancel requests cancellation, destroy joins and frees. */
typedef struct snd_job snd_job;
enum snd_job_state { SND_INVALID=0, SND_RUNNING=1, SND_READY=2, SND_FAILED=3,
                     SND_CANCELLED=4, SND_CONSUMED=5 };
SND_API snd_job *snd_open_async(snd_view *, const uint8_t *data, uint32_t length);
SND_API snd_job *snd_render_async(snd_view *);
SND_API uint32_t snd_job_poll(snd_job *, uint32_t *percent);
SND_API void snd_job_cancel(snd_job *);
SND_API int32_t snd_job_finish(snd_view *, snd_job *, uint8_t *rgba, uint32_t capacity);
SND_API void snd_job_destroy(snd_job *);
#endif

SND_API const char *snd_info(snd_view *);
SND_API const char *snd_pick(snd_view *, double pixel_x, double pixel_y);
SND_API const char *snd_error(snd_view *);
#ifdef __cplusplus
}
#endif
#endif
