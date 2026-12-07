#pragma once
#include <stdint.h>
#include <stdbool.h>
#include "cJSON.h"
typedef struct { uint32_t schema; uint32_t revision; uint32_t intervalMin; uint32_t intervalMax; uint32_t phyMbps; uint32_t packetBurst; uint32_t packetPauseMs; uint32_t retryCount; uint32_t retryDelayMs; uint32_t frameRecoveryMs; uint32_t wsEnabled; uint32_t wsMinHeap; uint32_t wsMinBlock; } jh2_tuning;
void jh2_tuning_load(void);
jh2_tuning jh2_tuning_get(void);
bool jh2_tuning_apply(const cJSON *doc);
void jh2_tuning_status(cJSON *out);
