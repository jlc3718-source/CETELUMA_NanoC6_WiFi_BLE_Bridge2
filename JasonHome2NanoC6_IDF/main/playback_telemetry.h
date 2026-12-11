#pragma once
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
// Fixed-size, transport-only snapshot. Call under the asset worker's critical
// section; JSON allocation, BLE, network and filesystem I/O stay outside it.
typedef enum { JH2_PLAY_IDLE, JH2_PLAY_LOADING, JH2_PLAY_PLAYING,
               JH2_PLAY_STOPPED, JH2_PLAY_FINISHED, JH2_PLAY_FAILED } jh2_playback_state;
typedef struct {
    char sha[65];
    uint64_t command_id;
    uint32_t generation, total, loops, frames_sent, failed_frames, overruns;
    uint32_t last_ble_ms, fps_milli, next_expected_ms;
    int32_t frame;
    int64_t last_frame_us;
    jh2_playback_state state;
} jh2_playback_snapshot;
static inline const char *jh2_playback_state_name(jh2_playback_state s){
    switch(s){case JH2_PLAY_LOADING:return "loading";case JH2_PLAY_PLAYING:return "playing";
    case JH2_PLAY_STOPPED:return "stopped";case JH2_PLAY_FINISHED:return "finished";
    case JH2_PLAY_FAILED:return "failed";default:return "idle";}
}
static inline void jh2_playback_begin(jh2_playback_snapshot *p,const char *sha,uint64_t id,uint32_t gen){
    memset(p,0,sizeof(*p));memcpy(p->sha,sha,64);p->command_id=id;p->generation=gen;
    p->frame=-1;p->state=JH2_PLAY_LOADING;
}
static inline void jh2_playback_frame(jh2_playback_snapshot *p,uint32_t gen,uint32_t frame,uint32_t total,uint32_t ble_ms,uint32_t dwell_ms,uint32_t recovery_ms,int64_t now_us){
    if(p->generation!=gen||(p->state!=JH2_PLAY_LOADING&&p->state!=JH2_PLAY_PLAYING)||frame>=total)return;
    if(p->last_frame_us>0&&now_us>p->last_frame_us)p->fps_milli=(uint32_t)(1000000000ULL/(uint64_t)(now_us-p->last_frame_us));
    p->state=JH2_PLAY_PLAYING;p->frame=(int32_t)frame;p->total=total;p->frames_sent++;
    p->last_ble_ms=ble_ms;p->last_frame_us=now_us;if(ble_ms>dwell_ms)p->overruns++;
    p->next_expected_ms=dwell_ms>ble_ms?dwell_ms-ble_ms:0;
    if(p->next_expected_ms<recovery_ms)p->next_expected_ms=recovery_ms;
}
static inline void jh2_playback_loop(jh2_playback_snapshot *p,uint32_t gen){
    if(p->generation==gen&&p->state==JH2_PLAY_PLAYING)p->loops++;
}
static inline void jh2_playback_finish(jh2_playback_snapshot *p,uint32_t gen,bool failed,bool applied){
    if(p->generation!=gen||p->state==JH2_PLAY_STOPPED)return;
    p->state=failed||!applied?JH2_PLAY_FAILED:JH2_PLAY_FINISHED;
    if(failed&&applied)p->failed_frames++;
}
static inline void jh2_playback_stop(jh2_playback_snapshot *p){
    if(p->state!=JH2_PLAY_IDLE)p->state=JH2_PLAY_STOPPED;
}
