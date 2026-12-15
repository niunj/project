#include "soundings.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define CHECK(c)                                                               \
  do {                                                                         \
    if (!(c)) {                                                                \
      fprintf(stderr, "failed at %d: %s\n", __LINE__, #c);                     \
      return 1;                                                                \
    }                                                                          \
  } while (0)
int main(void) {
  CHECK(snd_abi() == 1);
  snd_view *v = snd_create();
  CHECK(v && snd_resize(v, 320, 240));
  snd_fit(v);
  uint8_t a[320 * 240 * 4], b[sizeof(a)];
  CHECK(!snd_render(v, a, sizeof(a) - 1));
  CHECK(snd_render(v, a, sizeof(a)));
  CHECK(!snd_open(v, (const uint8_t *)"bad", 3));
  CHECK(*snd_error(v));
  CHECK(strstr(snd_info(v), "DEMO"));
  CHECK(snd_render(v, b, sizeof(b)) && !memcmp(a, b, sizeof(a)));
  snd_style(v, SND_ALL, 1);
  CHECK(snd_render(v, b, sizeof(b)) && memcmp(a, b, sizeof(a)));
  CHECK(strstr(snd_pick(v, 160, 120), "122.24"));
  CHECK(snd_api_version() == 0x10001);
  CHECK(strstr(snd_capabilities(v), "S-111"));
  CHECK(snd_feature_count(v) > 0);
  snd_feature f;
  CHECK(!snd_feature_get(v, UINT32_MAX, &f));
  CHECK(!snd_feature_get(v, 0, NULL));
  CHECK(snd_feature_get(v, 0, &f) && f.paths && f.west <= f.east);
  CHECK(!snd_attribute(v,0,f.attributes));
  if(f.attributes) CHECK(snd_attribute(v,0,0));
  CHECK(snd_feature_json(v, 0));
  uint32_t need = snd_copy_reply(v, NULL, 0);
  uint8_t *text = malloc(need);
  CHECK(text && need > 1);
  text[0] = 0;
  CHECK(snd_copy_reply(v, text, need-1) == need && !text[0]);
  CHECK(snd_copy_reply(v, text, need) == need && text[0]=='{' && !text[need-1]);
  free(text);
  uint32_t n = snd_path_size(v, 0, 0);
  snd_point *points = calloc(n, sizeof(*points));
  CHECK(n && points && !snd_path_copy(v, 0, 0, points, n-1));
  CHECK(snd_path_copy(v, 0, 0, points, n));
  CHECK(points[0].x >= f.west && points[0].x <= f.east);
  free(points);
  CHECK(strstr(snd_catalogue(v, SND_S57, SND_FEATURES), "BOYLAT"));
  CHECK(strstr(snd_catalogue(v, SND_S101, SND_ATTRIBUTES), "colour"));
  CHECK(!snd_catalogue(v, 1, 1) && *snd_error(v));
  CHECK(strstr(snd_search(v,(const uint8_t *)"BUOY",4,0,2),"indices"));
  CHECK(!snd_search(v,NULL,1,0,2));
  CHECK(snd_query_bounds(v,120,25,125,32));
  CHECK(!snd_query_bounds(v,2,1,-2,-1));
  CHECK(snd_set_type_visible(v,(const uint8_t *)"LateralBuoy",11,0));
  CHECK(strstr(snd_diagnostics(v),"typeHidden"));
  CHECK(snd_set_type_visible(v,(const uint8_t *)"LateralBuoy",11,1));
  CHECK(!snd_set_camera(v,181,0,1));
  CHECK(snd_set_camera(v,122.24,30.1,10));
  snd_camera cam;
  CHECK(snd_get_camera(v,&cam) && cam.width==320 && cam.height==240);
  CHECK(!snd_grid_info(v) && !snd_grid_read(v,0,0,1,1,NULL,0));
  snd_point pixel, geo;
  CHECK(snd_geo_to_pixel(v,122.24,30.1,&pixel) && pixel.x==160 && pixel.y==120);
  CHECK(snd_pixel_to_geo(v,160,120,&geo) && geo.x>122.23999 && geo.x<122.24001);
  CHECK(snd_time_count(v)==0 && !snd_set_time(v,0));
  CHECK(!snd_time_at(v,0) && !snd_sample(v,122.24,30.1));
  CHECK(!snd_apply_update(v,(const uint8_t *)"bad",3));
  CHECK(snd_render(v,a,sizeof(a)));
  uint8_t rows[240][1288];
  memset(rows, 77, sizeof(rows));
  CHECK(!snd_render_stride(v,rows[0],sizeof(rows),1279));
  CHECK(snd_render_stride(v,rows[0],sizeof(rows),1288));
  for(int y=0;y<240;y++)
    CHECK(!memcmp(rows[y],a+y*1280,1280) && rows[y][1280]==77);
  snd_destroy(v);
  snd_destroy(NULL);
  return 0;
}
