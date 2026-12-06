#include "oracle_endpoint.h"
#include "oracle_endpoint_parse.h"
#include "web_recovery.h"
#include "asset_stream.h"
#include "signed_ota.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_system.h"
#include "nvs.h"
#include "cJSON.h"
#include "mbedtls/base64.h"
#include "mbedtls/pk.h"
#include "mbedtls/sha256.h"
#include "mbedtls/md.h"
#include <time.h>

extern const unsigned char ota_public_pem_start[] asm("_binary_ota_public_pem_start");
extern const unsigned char tls_roots_pem_start[] asm("_binary_tls_roots_pem_start");
static const char *TAG="JH2_ENDPOINT";
static const char MANIFEST_URL[]="https://raw.githubusercontent.com/jlc3718-source/CETELUMA_NanoC6_WiFi_BLE_Bridge2/jh2-nanoc6-ota/oracle-endpoint.json";
static SemaphoreHandle_t lock=NULL;
static char verified[JH2_ENDPOINT_CAP]={0};
static uint64_t sequence=0;
#define MAX_DOCUMENT 1024

typedef struct {char data[MAX_DOCUMENT];size_t used;bool overflow;} document;
static esp_err_t receive(esp_http_client_event_t *ev){
    if(ev->event_id!=HTTP_EVENT_ON_DATA||!ev->user_data||ev->data_len<=0)return ESP_OK;
    document *d=ev->user_data;
    size_t n=(size_t)ev->data_len;
    if(n>=sizeof(d->data)-d->used){d->overflow=true;return ESP_FAIL;}
    memcpy(d->data+d->used,ev->data,n);d->used+=n;d->data[d->used]=0;
    return ESP_OK;
}
static bool get_public(const char *url,document *d){
    memset(d,0,sizeof(*d));
    esp_http_client_config_t cfg={
        .url=url,.cert_pem=(const char*)tls_roots_pem_start,
        .event_handler=receive,.user_data=d,.timeout_ms=6500,
        .buffer_size=1024,.buffer_size_tx=512,.disable_auto_redirect=true,
    };
    esp_http_client_handle_t h=esp_http_client_init(&cfg);
    if(!h)return false;
    esp_http_client_set_header(h,"Accept","application/json");
    esp_http_client_set_header(h,"Cache-Control","no-cache");
    esp_err_t rc=esp_http_client_perform(h);
    int code=esp_http_client_get_status_code(h);
    esp_http_client_cleanup(h);
    return rc==ESP_OK&&code==200&&!d->overflow&&d->used>0;
}
static bool decode(const char *json,uint64_t *revision,char url[JH2_ENDPOINT_CAP]){
    cJSON *j=cJSON_ParseWithOpts(json,NULL,1);
    if(!j)return false;
    const cJSON *schema=cJSON_GetObjectItemCaseSensitive(j,"schema");
    const cJSON *p=cJSON_GetObjectItemCaseSensitive(j,"payload");
    const cJSON *sig=cJSON_GetObjectItemCaseSensitive(j,"signature");
    bool ok=false;
    unsigned char signature[128],digest[32];size_t count=0;
    if(cJSON_IsNumber(schema)&&schema->valuedouble==1&&cJSON_IsString(p)&&
       cJSON_IsString(sig)&&jh2_endpoint_parse(p->valuestring,revision,url)&&
       mbedtls_base64_decode(signature,sizeof(signature),&count,
           (const unsigned char*)sig->valuestring,strlen(sig->valuestring))==0&&
       mbedtls_sha256((const unsigned char*)p->valuestring,strlen(p->valuestring),digest,0)==0){
        mbedtls_pk_context pk;mbedtls_pk_init(&pk);
        int rc=mbedtls_pk_parse_public_key(&pk,ota_public_pem_start,
            strlen((const char*)ota_public_pem_start)+1);
        if(!rc)rc=mbedtls_pk_verify(&pk,MBEDTLS_MD_SHA256,digest,sizeof(digest),signature,count);
        mbedtls_pk_free(&pk);ok=rc==0;
    }
    cJSON_Delete(j);return ok;
}
static bool health(const char *url){
    char target[JH2_ENDPOINT_CAP+32];
    int n=snprintf(target,sizeof(target),"%s/api/health",url);
    if(n<=0||(size_t)n>=sizeof(target))return false;
    document d;
    if(!get_public(target,&d))return false;
    cJSON *j=cJSON_ParseWithOpts(d.data,NULL,1);
    if(!j)return false;
    const cJSON *service=cJSON_GetObjectItemCaseSensitive(j,"service");
    bool ok=cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(j,"ok"))&&
        cJSON_IsString(service)&&strcmp(service->valuestring,"jason-home-2-web")==0;
    cJSON_Delete(j);return ok;
}
bool jh2_endpoint_get(char *out,size_t capacity){
    if(!out||!capacity||!lock)return false;
    bool ok=false;
    if(xSemaphoreTake(lock,pdMS_TO_TICKS(100))==pdTRUE){
        size_t n=strlen(verified);
        if(n&&n<capacity){memcpy(out,verified,n+1);ok=true;}
        xSemaphoreGive(lock);
    }
    return ok;
}
uint64_t jh2_endpoint_revision(void){
    uint64_t r=0;
    if(lock&&xSemaphoreTake(lock,pdMS_TO_TICKS(100))==pdTRUE){
        r=sequence;xSemaphoreGive(lock);
    }
    return r;
}
static void activate(const char *url,uint64_t r){
    if(xSemaphoreTake(lock,portMAX_DELAY)==pdTRUE){
        if(r>sequence){
            memcpy(verified,url,strlen(url)+1);sequence=r;
        }
        xSemaphoreGive(lock);
    }
}
static void cached(void){
    nvs_handle_t h;
    if(nvs_open("jh2-endpoint",NVS_READONLY,&h)!=ESP_OK)return;
    document d={0};size_t n=sizeof(d.data);
    esp_err_t rc=nvs_get_blob(h,"signed",&d.data,&n);
    nvs_close(h);
    char url[JH2_ENDPOINT_CAP]={0};uint64_t r=0;
    if(rc==ESP_OK&&n>1&&n<=sizeof(d.data)&&d.data[n-1]==0&&decode(d.data,&r,url))
        activate(url,r);
}
static bool store(const document *d){
    nvs_handle_t h;
    if(nvs_open("jh2-endpoint",NVS_READWRITE,&h)!=ESP_OK)return false;
    esp_err_t rc=nvs_set_blob(h,"signed",d->data,d->used+1);
    if(rc==ESP_OK)rc=nvs_commit(h);
    nvs_close(h);return rc==ESP_OK;
}
static void worker(void *arg){
    (void)arg;
    while(true){
        EventGroupHandle_t wifi=jh2_web_wifi_group();
        if(!wifi||!(xEventGroupGetBits(wifi)&BIT0)||time(NULL)<1700000000||
           jh2_asset_stream_active()||jh2_ota_download_active()||esp_get_free_heap_size()<45000){
            vTaskDelay(pdMS_TO_TICKS(5000));continue;
        }
        document d;
        char url[JH2_ENDPOINT_CAP]={0};uint64_t r=0;
        if(get_public(MANIFEST_URL,&d)&&decode(d.data,&r,url)&&
           r>jh2_endpoint_revision()&&health(url)){
            if(store(&d)){
                activate(url,r);
                ESP_LOGI(TAG,"Verified Oracle endpoint revision %llu",(unsigned long long)r);
            }else ESP_LOGW(TAG,"Endpoint cache write failed; previous address retained");
        }
        vTaskDelay(pdMS_TO_TICKS(jh2_endpoint_revision()?300000:10000));
    }
}
void jh2_endpoint_start(void){
    if(lock)return;
    lock=xSemaphoreCreateMutex();
    if(!lock)return;
    cached();
    if(xTaskCreate(worker,"jh2-endpoint",8192,NULL,2,NULL)!=pdPASS)
        ESP_LOGW(TAG,"Endpoint polling task unavailable; cached address retained");
}
