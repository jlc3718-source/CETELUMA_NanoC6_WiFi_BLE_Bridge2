#include "nano_tuning.h"
#include "nvs.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
static const char *TAG="JH2_TUNING";
static jh2_tuning current={.schema=1,.revision=1,.intervalMin=12,.intervalMax=24,.phyMbps=1,.packetBurst=6,.packetPauseMs=3,.retryCount=4,.retryDelayMs=20,.frameRecoveryMs=0,.wsEnabled=1,.wsMinHeap=75000,.wsMinBlock=22000};
static portMUX_TYPE mux=portMUX_INITIALIZER_UNLOCKED;
static bool valid(jh2_tuning t){
 return t.schema==1&&t.intervalMin<=t.intervalMax
 &&t.revision>=1&&t.revision<=2147483647
 &&t.intervalMin>=12&&t.intervalMin<=80
 &&t.intervalMax>=12&&t.intervalMax<=80
 &&t.phyMbps>=1&&t.phyMbps<=2
 &&t.packetBurst>=1&&t.packetBurst<=32
 &&t.packetPauseMs<=100
 &&t.retryCount>=1&&t.retryCount<=6
 &&t.retryDelayMs>=10&&t.retryDelayMs<=150
 &&t.frameRecoveryMs<=500
 &&t.wsEnabled<=1
 &&t.wsMinHeap>=65000&&t.wsMinHeap<=120000
 &&t.wsMinBlock>=20000&&t.wsMinBlock<=50000 ;
}
jh2_tuning jh2_tuning_get(void){portENTER_CRITICAL(&mux);jh2_tuning t=current;portEXIT_CRITICAL(&mux);return t;}
static void set(jh2_tuning t){portENTER_CRITICAL(&mux);current=t;portEXIT_CRITICAL(&mux);}
void jh2_tuning_load(void){
 nvs_handle_t n;if(nvs_open("jh2-tuning",NVS_READONLY,&n)!=ESP_OK)return;
 jh2_tuning t={0};size_t bytes=sizeof(t);
 bool ok=nvs_get_blob(n,"profile",&t,&bytes)==ESP_OK&&bytes==sizeof(t)&&valid(t);
 nvs_close(n);if(ok)set(t);
}
static bool value(const cJSON *doc,const char *key,uint32_t *out){
 const cJSON *v=cJSON_GetObjectItemCaseSensitive(doc,key);
 if(!cJSON_IsNumber(v)||v->valuedouble<0||v->valuedouble>2147483647.0)return false;
 uint32_t x=(uint32_t)v->valuedouble;if((double)x!=v->valuedouble){return false;}
 *out=x;return true;
}
bool jh2_tuning_apply(const cJSON *doc){
 if(!cJSON_IsObject(doc))return false;
 jh2_tuning t={0};
 if(!value(doc,"schema",&t.schema)||!value(doc,"revision",&t.revision)
   ||!value(doc,"intervalMin",&t.intervalMin)
   ||!value(doc,"intervalMax",&t.intervalMax)
   ||!value(doc,"phyMbps",&t.phyMbps)
   ||!value(doc,"packetBurst",&t.packetBurst)
   ||!value(doc,"packetPauseMs",&t.packetPauseMs)
   ||!value(doc,"retryCount",&t.retryCount)
   ||!value(doc,"retryDelayMs",&t.retryDelayMs)
   ||!value(doc,"frameRecoveryMs",&t.frameRecoveryMs)
   ||!value(doc,"wsEnabled",&t.wsEnabled)
   ||!value(doc,"wsMinHeap",&t.wsMinHeap)
   ||!value(doc,"wsMinBlock",&t.wsMinBlock)||!valid(t))return false;
 if(t.revision<=jh2_tuning_get().revision)return false;
 nvs_handle_t n;if(nvs_open("jh2-tuning",NVS_READWRITE,&n)!=ESP_OK)return false;
 esp_err_t e=nvs_set_blob(n,"profile",&t,sizeof(t));if(e==ESP_OK)e=nvs_commit(n);nvs_close(n);
 if(e!=ESP_OK)return false;
 set(t);ESP_LOGI(TAG,"Applied tuning revision %lu",(unsigned long)t.revision);return true;
}
void jh2_tuning_status(cJSON *out){
 jh2_tuning t=jh2_tuning_get();cJSON *o=cJSON_AddObjectToObject(out,"nanoTuning");
 if(!o){return;}
 cJSON_AddNumberToObject(o,"schema",t.schema);
 cJSON_AddNumberToObject(o,"revision",t.revision);
 cJSON_AddNumberToObject(o,"intervalMin",t.intervalMin);
 cJSON_AddNumberToObject(o,"intervalMax",t.intervalMax);
 cJSON_AddNumberToObject(o,"phyMbps",t.phyMbps);
 cJSON_AddNumberToObject(o,"packetBurst",t.packetBurst);
 cJSON_AddNumberToObject(o,"packetPauseMs",t.packetPauseMs);
 cJSON_AddNumberToObject(o,"retryCount",t.retryCount);
 cJSON_AddNumberToObject(o,"retryDelayMs",t.retryDelayMs);
 cJSON_AddNumberToObject(o,"frameRecoveryMs",t.frameRecoveryMs);
 cJSON_AddNumberToObject(o,"wsEnabled",t.wsEnabled);
 cJSON_AddNumberToObject(o,"wsMinHeap",t.wsMinHeap);
 cJSON_AddNumberToObject(o,"wsMinBlock",t.wsMinBlock);
}
