#include <assert.h>
#include <stdio.h>
#include "../main/offline_schedule.h"
int main(void){
    const uint32_t a=1800000000U;
    jh2_offline_schedule s={.schema=1,.revision=1,.count=2,.received_at=a,
        .window={{a,a+3600},{a+43200,a+46800}}};
    assert(jh2_offline_due(&s,a+3599,a,0)==0);
    assert(jh2_offline_due(&s,a+3600,a,0)==a+3600);
    assert(jh2_offline_due(&s,a+4000,a,a+3600)==0);
    assert(jh2_offline_due(&s,a+43200,a,0)==0);
    assert(jh2_offline_due(&s,a+46800,a,a+3600)==a+46800);
    assert(jh2_offline_due(&s,a+4000,a+3800,0)==0);
    s.hold_until=a+5000;assert(jh2_offline_due(&s,a+4999,a,0)==0);
    assert(jh2_offline_due(&s,a+5000,a,0)==a+3600);
    s.hold_until=0;s.window[0].end=a+6000;
    assert(jh2_offline_due(&s,a+3600,a,0)==0);
    assert(jh2_offline_due(&s,a+6000,a,0)==a+6000);
    s.count=0;assert(jh2_offline_due(&s,a+6000,a,0)==0);
    assert(jh2_offline_due(&s,0,a,0)==0);
    puts("PASS offline timing, revised cutoff, disable, manual hold, no repeated OFF, no stale OFF during next show");
}
