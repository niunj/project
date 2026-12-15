#include "soundings.h"
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#define CHECK(c) do {if (!(c)) { fprintf(stderr,"%d: %s (%s)\n",__LINE__,#c,snd_error(v));return 1; }} while(0)
static int32_t count_tiles(void *user,const uint8_t *key,int32_t x,int32_t y,uint32_t side,const uint8_t *pixels) {
    if (!key||!pixels||side!=256||x>=320||y>=240||pixels[3]!=255) return 0;
    ++*(int*)user;
    return 1;
}
static uint32_t wait_job(snd_job *job) {
    uint32_t state, percent;
    time_t start=time(NULL);
    do {
        state=snd_job_poll(job,&percent);
        if (percent>100 || time(NULL)-start>15) return SND_INVALID;
    } while (state==SND_RUNNING);
    return state;
}
int main(int argc,char **argv) {
    snd_view *v=snd_create(), *other=snd_create();
    static uint8_t frame[320*240*4], copy[sizeof(frame)], part[64*260];
    CHECK(v && other && snd_resize(v,320,240));
    CHECK(snd_take_events(v)==SND_CHANGED && !snd_take_events(v));
    CHECK(!snd_set_backend(v,100) && (snd_take_events(v)&SND_ERROR));
    CHECK(snd_set_backend(v,SND_CPU) && snd_configure_cache(v,4,4,4,NULL,0,0));
    CHECK(!snd_configure_cache(v,4,0,4,NULL,0,0));
    snd_fit(v);
    uint8_t mask[64], periods[4];
    CHECK(!snd_line_atlas(mask,63,periods,4) && snd_line_atlas(mask,64,periods,4));
    CHECK(periods[1]==16 && mask[0]==255 && mask[7]==0);
    int count=0;
    CHECK(snd_visit_tiles(v,count_tiles,&count) && count>1);
    CHECK(snd_render_overlay(v,copy,sizeof(copy)));
    int opaque=0, clear=0;
    for(size_t i=3;i<sizeof(copy);i+=4) {opaque+=copy[i]>0; clear+=copy[i]==0;}
    CHECK(opaque && clear);
    CHECK(snd_render(v,frame,sizeof(frame)));
    memset(part,123,sizeof(part));
    CHECK(snd_render_region(v,91,131,64,64,part,sizeof(part),260));
    for(int y=0;y<64;y++) {
        CHECK(!memcmp(part+260*y,frame+((y+131)*320+91)*4,256));
        CHECK(part[260*y+256]==123);
    }
    CHECK(!snd_render_region(v,UINT32_MAX,0,1,1,part,sizeof(part),4));
    CHECK(strstr(snd_metrics(v),"memoryHits"));
    snd_job *job=snd_render_async(v);
    CHECK(job && wait_job(job)==SND_READY);
    CHECK(!snd_job_finish(other,job,copy,sizeof(copy)));
    CHECK(!snd_job_finish(v,job,copy,4));
    CHECK(snd_job_finish(v,job,copy,sizeof(copy)) && !memcmp(frame,copy,sizeof(copy)));
    CHECK(snd_job_poll(job,NULL)==SND_CONSUMED);
    snd_job_destroy(job);
    job=snd_render_async(v);
    snd_pan(v,1,0);
    CHECK(wait_job(job)==SND_READY && !snd_job_finish(v,job,copy,sizeof(copy)));
    CHECK(strstr(snd_error(v),"Stale"));
    snd_job_destroy(job);
    job=snd_render_async(v);
    snd_job_cancel(job);
    CHECK(wait_job(job)==SND_CANCELLED && !snd_job_finish(v,job,copy,sizeof(copy)));
    snd_job_destroy(job);
    job=snd_open_async(v,(const uint8_t*)"bad",3);
    CHECK(wait_job(job)==SND_FAILED && !snd_job_finish(v,job,NULL,0));
    snd_job_destroy(job);
    CHECK(strstr(snd_info(v),"DEMO"));
    snd_fit(v);
    const uint8_t marks[]="[{\"points\":[[122.24,30.1]],\"text\":\"Test\"}]";
    CHECK(snd_annotations(v,marks,sizeof(marks)-1));
    CHECK(!snd_annotations(v,(const uint8_t*)"[{}]",4));
    CHECK(snd_render(v,copy,sizeof(copy)) && memcmp(frame,copy,sizeof(copy)));
    CHECK(snd_annotations(v,(const uint8_t*)"[]",2));
    snd_point points[]={{0,0,0},{1,0,0},{1,1,0}};
    CHECK(strstr(snd_measure(v,points,3),"222390"));
    if (argc==3) {
        CHECK(strstr(snd_scan_directory(v,(const uint8_t*)argv[1],(uint32_t)strlen(argv[1])),"test_s104"));
        FILE *file=fopen(argv[2],"rb");
        CHECK(file && !fseek(file,0,SEEK_END));
        long n=ftell(file);
        CHECK(n>0 && n<=67108864);
        rewind(file);
        uint8_t *data=malloc((size_t)n);
        CHECK(data && fread(data,1,(size_t)n,file)==(size_t)n);
        fclose(file);
        snd_dataset_bytes inputs[]={{data,(uint32_t)n},{data,2}};
        uint32_t ids[2]={0};
        CHECK(!snd_layer_import(v,inputs,2,ids,2) && !ids[0] && !strcmp(snd_layers(v),"[]"));
        inputs[1].length=(uint32_t)n;
        CHECK(snd_layer_import(v,inputs,2,ids,2));
        uint32_t a=ids[0], b=ids[1];
        CHECK(a && b && snd_layer_set(v,b,1,.5f,-1));
        CHECK(snd_layer_time(v,a,0) && !snd_layer_time(v,a,1));
        const char *layers=snd_layers(v);
        const char *first=strstr(layers,"\"id\":2"), *second=strstr(layers,"\"id\":1");
        CHECK(first && second && first<second);
        job=snd_open_async(v,data,(uint32_t)n);
        free(data);
        CHECK(wait_job(job)==SND_READY && snd_job_finish(v,job,NULL,0));
        snd_job_destroy(job);
        CHECK(snd_render(v,copy,sizeof(copy)));
        CHECK(snd_layer_remove(v,a) && snd_layer_remove(v,b));
        CHECK(!strcmp(snd_layers(v),"[]"));
    }
    CHECK(snd_clear_cache(v,1));
    job=snd_render_async(v);
    snd_destroy(v);
    snd_job_destroy(job);
    snd_destroy(other);
    return 0;
}
