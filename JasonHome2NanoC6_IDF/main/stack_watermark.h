#pragma once
#include "cJSON.h"
// ESP-IDF reports stack high-water marks in bytes, not vanilla FreeRTOS words.
typedef enum {
    JH2_STACK_BRIDGE,JH2_STACK_CACHE,JH2_STACK_DOWNLOAD,JH2_STACK_CATALOG,
    JH2_STACK_MAIN,JH2_STACK_HTTP,JH2_STACK_WIFI_RETRY,JH2_STACK_SETUP_AP,
    JH2_STACK_LINK,JH2_STACK_OTA,JH2_STACK_COUNT
} jh2_stack_task;
void jh2_stack_mark(jh2_stack_task task);
void jh2_stack_report(cJSON *status);
