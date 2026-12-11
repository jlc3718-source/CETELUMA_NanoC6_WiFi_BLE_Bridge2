#include <assert.h>
#include <stdio.h>
#include "../main/playback_telemetry.h"
int main(void){
    const char sha[]="0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
    jh2_playback_snapshot p={0};
    jh2_playback_begin(&p,sha,42,7);assert(p.state==JH2_PLAY_LOADING&&p.frame==-1&&p.command_id==42&&strcmp(p.sha,sha)==0);
    jh2_playback_frame(&p,6,0,9,100,200,25,1000000);assert(p.frames_sent==0);
    jh2_playback_frame(&p,7,0,9,100,200,25,1000000);assert(p.state==JH2_PLAY_PLAYING&&p.frame==0&&p.total==9&&p.next_expected_ms==100);
    jh2_playback_frame(&p,7,1,9,250,200,25,1250000);assert(p.frame==1&&p.frames_sent==2&&p.overruns==1&&p.fps_milli==4000&&p.next_expected_ms==25);
    jh2_playback_loop(&p,7);assert(p.loops==1);
    jh2_playback_stop(&p);jh2_playback_frame(&p,7,2,9,1,200,25,1500000);assert(p.state==JH2_PLAY_STOPPED&&p.frames_sent==2);
    jh2_playback_finish(&p,7,true,true);assert(p.state==JH2_PLAY_STOPPED);
    jh2_playback_begin(&p,sha,43,8);jh2_playback_finish(&p,7,true,true);assert(p.state==JH2_PLAY_LOADING);
    jh2_playback_finish(&p,8,true,false);assert(p.state==JH2_PLAY_FAILED);
    puts("PASS playback identity, frame timing, loops, stop, generation isolation and failures");return 0;
}
