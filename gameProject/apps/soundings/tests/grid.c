#include "soundings.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#define VERIFY(x) do { if (!(x)) {fprintf(stderr, "%d: %s\n", __LINE__, #x);return 1;} } while(0)
int main(int argc, char **argv) {
    VERIFY(argc == 2);
    FILE *file = fopen(argv[1],"rb");
    VERIFY(file && !fseek(file,0,SEEK_END));
    long len=ftell(file);
    VERIFY(len>0 && len<=67108864);
    rewind(file);
    uint8_t *bytes=malloc((size_t)len);
    VERIFY(bytes && fread(bytes,1,(size_t)len,file)==(size_t)len);
    fclose(file);
    snd_view *v=snd_create();
    VERIFY(v && snd_open(v,bytes,(uint32_t)len));
    free(bytes);
    VERIFY(snd_time_count(v)==1 && snd_set_time(v,0));
    VERIFY(strstr(snd_time_at(v,0),"20190606T120000Z"));
    VERIFY(strstr(snd_grid_info(v),"waterLevelHeight"));
    snd_grid_value cells[6];
    VERIFY(!snd_grid_read(v,0,0,3,2,cells,5));
    VERIFY(!snd_grid_read(v,UINT32_MAX,1,1,1,cells,6));
    VERIFY(snd_grid_read(v,0,0,3,2,cells,6));
    VERIFY(isnan(cells[0].primary) && cells[1].primary==1 && cells[4].primary==4);
    VERIFY(cells[4].secondary==2);
    VERIFY(!strcmp(snd_sample(v,2,48),"null"));
    VERIFY(strstr(snd_sample(v,2.4,48.5),"\"waterLevelHeight\":4.0"));
    snd_destroy(v);
    return 0;
}
