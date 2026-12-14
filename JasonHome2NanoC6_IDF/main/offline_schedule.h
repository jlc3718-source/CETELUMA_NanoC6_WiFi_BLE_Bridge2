#pragma once
#include <stdint.h>
#include <stdbool.h>
#define JH2_OFFLINE_WINDOWS 8
typedef struct {
    uint32_t start, end;
} jh2_offline_window;
typedef struct {
    uint32_t schema, revision, count, hold_until, received_at;
    jh2_offline_window window[JH2_OFFLINE_WINDOWS];
} jh2_offline_schedule;
// Only the end of an authorized, expired lighting window can trigger OFF.
// Never start lights locally. Never apply yesterday's cutoff inside a new show.
static inline uint32_t jh2_offline_due(const jh2_offline_schedule *s,uint32_t now,
                                       uint32_t last_contact,uint32_t handled){
    if(s->schema!=1 || s->count>JH2_OFFLINE_WINDOWS || now<1700000000U ||
       now<s->hold_until || !last_contact || now<last_contact)return 0;
    uint32_t due=0;
    for(uint32_t i=0;i<s->count;i++){
        const jh2_offline_window w=s->window[i];
        if(now>=w.start && now<w.end)return 0;
        if(now>=w.end && now-w.end<86400U && w.end>handled &&
           (last_contact<=w.end || last_contact-w.end<=90U))due=w.end;
    }
    return due;
}
