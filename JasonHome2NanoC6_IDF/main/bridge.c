/*
 * Jason Home 2 native Oracle bridge — signed-endpoint recovery candidate.
 *
 * Uses existing LittleFS/NVS credentials and the signed HTTPS endpoint file;
 * it never erases or formats existing user data.
 * Start after home Wi-Fi is available. Keep this build prerelease until
 * physical command ACK and playback acceptance are complete.
 */
#include "bridge.h"
#include "oracle_endpoint.h"
#include "esp_wifi.h"
#include "esp_coexist.h"
#include "esp_bt.h"
#include "nvs.h"
#include "native_ble.h"
#include "nano_tuning.h"

#include "native_slot_guard.h"
#include "signed_ota.h"
#include "asset_stream.h"
#include "native_slot_upload.h"
#include "native_commands.h"
#include "native_sequence.h"
#include "web_recovery.h"
#include "native_recovery.h"
#include "esp_ota_ops.h"
#include "mbedtls/base64.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "esp_err.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_event.h"
#include "esp_netif.h"
#include "esp_wifi.h"
#include "esp_http_client.h"
#include "esp_websocket_client.h"
#include "esp_heap_caps.h"
#include "freertos/queue.h"
#include "nvs.h"
#include "esp_littlefs.h"
#include "cJSON.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "freertos/event_groups.h"

extern const unsigned char tls_roots_pem_start[] asm("_binary_tls_roots_pem_start");

static const char *TAG="JH2_IDF_ORACLE";
// Recovery runtime: boot safely with automatic signed OTA OFF by default.
// Existing NVS is preserved; OTA may only be re-enabled explicitly after recovery.
static volatile bool firmware_auto_update=false;
static volatile bool firmware_auto_update_loaded=false;
// Read the persisted NVS value even before Oracle is linked; the local
// settings page must not show a false default and clear a saved checkbox.
bool jh2_bridge_auto_update_enabled(void){
    if(firmware_auto_update_loaded)return firmware_auto_update;
    nvs_handle_t n;
    uint8_t enabled=firmware_auto_update?1:0;
    if(nvs_open("jh2-fwcfg",NVS_READONLY,&n)==ESP_OK){
        if(nvs_get_u8(n,"auto",&enabled)==ESP_OK)
            firmware_auto_update=enabled==1;
        nvs_close(n);
    }
    firmware_auto_update_loaded=true;
    return firmware_auto_update;
}
bool jh2_bridge_set_auto_update_enabled(bool enabled){
    nvs_handle_t n;
    if(nvs_open("jh2-fwcfg",NVS_READWRITE,&n)!=ESP_OK)return false;
    esp_err_t error=nvs_set_u8(n,"auto",enabled?1:0);
    if(error==ESP_OK)error=nvs_commit(n);
    nvs_close(n);
    if(error!=ESP_OK)return false;
    firmware_auto_update=enabled;
    firmware_auto_update_loaded=true;
    ESP_LOGW(TAG,"AUTO_SIGNED_OTA_PERSISTED enabled=%d",enabled?1:0);
    return true;
}
static void jh2_load_auto_ota(void){
    nvs_handle_t n;
    uint8_t stored=0; // First signed update is manually installed.
    if(nvs_open("jh2-fwcfg",NVS_READONLY,&n)==ESP_OK){
        (void)nvs_get_u8(n,"auto",&stored);
        nvs_close(n);
    }
    // Do not replace an in-flight user change from a late Oracle startup.
    if(!firmware_auto_update_loaded)
        firmware_auto_update=stored==1;
    else firmware_auto_update= jh2_bridge_auto_update_enabled();
    firmware_auto_update_loaded=true;
    ESP_LOGW(TAG,"Signed OTA mode: %s (first install remains manual)",
             firmware_auto_update?"automatic enabled":"manual until first install");
}
#define WIFI_READY BIT0
#define MAX_ORACLE_BODY 65536
#define MAX_ACKS 16
#define MAX_ENDPOINT 208
#define MAX_NAME 64
#define MAX_TOKEN 65

static char endpoint[MAX_ENDPOINT]={0},bridge_token[MAX_TOKEN]={0},bridge_id[MAX_NAME]={0};
static void effective_endpoint(char out[MAX_ENDPOINT]){
    if(!jh2_endpoint_get(out,MAX_ENDPOINT))snprintf(out,MAX_ENDPOINT,"%s",endpoint);
}
static char ssid[33]={0},password[65]={0};
static char boot_id[17]={0};
static volatile bool bridge_active=false;
static volatile bool bridge_start_requested=false;
static volatile bool oracle_link_busy=false;
static volatile bool oracle_link_verified=false;
static const char *oracle_link_status="Server not linked. Automatic reconnect is available under recovery.";
static EventGroupHandle_t wifi_group;

typedef struct { uint64_t command_id; char *json; } ack_record;
static ack_record acks[MAX_ACKS]={0};
static size_t ack_count=0;
static uint64_t last_command=0;
static uint64_t restart_after_ack=0;
#define NATIVE_FW_VERSION "2.0.35"
/* Actual ESP32-C6 RF controls. Values are hardware read back, not web targets.
 * Never change Wi-Fi association or disconnect a BLE connection here.
 * Retained targets are reapplied after Wi-Fi/Bluetooth become ready.
 */
extern uint16_t jh2_ble_connection_handle(void);
static const int8_t radio_wifi_dbm[]={2,5,7,8,11,13,14,15,16,18,20};
static const int8_t radio_wifi_qdbm[]={8,20,28,34,44,52,56,60,66,72,80};
static const int8_t radio_ble_dbm[]={-15,-12,-9,-6,-3,0,3,6,9,12,15,18,20};
static const esp_power_level_t radio_ble_levels[]={
    ESP_PWR_LVL_N15,ESP_PWR_LVL_N12,ESP_PWR_LVL_N9,ESP_PWR_LVL_N6,
    ESP_PWR_LVL_N3,ESP_PWR_LVL_N0,ESP_PWR_LVL_P3,ESP_PWR_LVL_P6,
    ESP_PWR_LVL_P9,ESP_PWR_LVL_P12,ESP_PWR_LVL_P15,ESP_PWR_LVL_P18,
    ESP_PWR_LVL_P20
};
static bool radio_loaded=false;
static int radio_wifi_target=-1,radio_ble_target=-100;
static int radio_wifi_index(int val){
    for(size_t i=0;i<sizeof(radio_wifi_dbm);i++)
        if(radio_wifi_dbm[i]==val)return (int)i;
    return -1;
}
static int radio_ble_index(int val){
    for(size_t i=0;i<sizeof(radio_ble_dbm);i++)
        if(radio_ble_dbm[i]==val)return (int)i;
    return -1;
}
static int radio_ble_from_level(esp_power_level_t level){
    for(size_t i=0;i<sizeof(radio_ble_dbm);i++)
        if(radio_ble_levels[i]==level)return radio_ble_dbm[i];
    return -100;
}
static int radio_wifi_current(void){
    int8_t q=0;
    if(esp_wifi_get_max_tx_power(&q)!=ESP_OK)return -1;
    for(size_t i=0;i<sizeof(radio_wifi_qdbm);i++)
        if(q==radio_wifi_qdbm[i])return radio_wifi_dbm[i];
    return -1;
}
static int radio_ble_current(void){
    return radio_ble_from_level(esp_ble_tx_power_get_enhanced(
        ESP_BLE_ENHANCED_PWR_TYPE_DEFAULT,0));
}
static void radio_load_targets(void){
    if(radio_loaded)return;
    radio_loaded=true;
    nvs_handle_t h;
    if(nvs_open("jh2_tx_power",NVS_READONLY,&h)!=ESP_OK)return;
    int8_t value;
    if(nvs_get_i8(h,"wifi_dbm",&value)==ESP_OK&&radio_wifi_index(value)>=0)
        radio_wifi_target=value;
    if(nvs_get_i8(h,"ble_dbm",&value)==ESP_OK&&radio_ble_index(value)>=0)
        radio_ble_target=value;
    nvs_close(h);
}
static bool radio_save_target(bool wifi,int val){
    nvs_handle_t h;
    if(nvs_open("jh2_tx_power",NVS_READWRITE,&h)!=ESP_OK)return false;
    esp_err_t err=nvs_set_i8(h,wifi?"wifi_dbm":"ble_dbm",(int8_t)val);
    if(err==ESP_OK)err=nvs_commit(h);
    nvs_close(h);
    return err==ESP_OK;
}
static bool radio_apply_wifi(int dbm){
    const int i=radio_wifi_index(dbm);
    if(i<0||esp_wifi_set_max_tx_power(radio_wifi_qdbm[i])!=ESP_OK)return false;
    return radio_wifi_current()==dbm;
}
static bool radio_apply_ble(int dbm){
    const int i=radio_ble_index(dbm);
    if(i<0)return false;
    esp_power_level_t level=radio_ble_levels[i];
    if(esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_DEFAULT,0,level)!=ESP_OK)
        return false;
    if(esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_SCAN,0,level)!=ESP_OK)
        return false;
    if(esp_ble_tx_power_set_enhanced(ESP_BLE_ENHANCED_PWR_TYPE_INIT,0,level)!=ESP_OK)
        return false;
    uint16_t handle=jh2_ble_connection_handle();
    if(handle!=UINT16_MAX&&esp_ble_tx_power_set_enhanced(
        ESP_BLE_ENHANCED_PWR_TYPE_CONN,handle,level)!=ESP_OK)return false;
    return radio_ble_current()==dbm;
}
static void radio_restore(void){
    radio_load_targets();
    if(radio_wifi_target>=0&&radio_wifi_current()!=radio_wifi_target)
        (void)radio_apply_wifi(radio_wifi_target);
    if(radio_ble_target>=-15&&radio_ble_current()!=radio_ble_target)
        (void)radio_apply_ble(radio_ble_target);
}
static void radio_status(cJSON *status){
    radio_restore();
    cJSON *tx=cJSON_AddObjectToObject(status,"nanoTxPower");
    cJSON_AddBoolToObject(tx,"supported",true);
    cJSON_AddStringToObject(tx,"source","ESP32-C6 PHY readback");
    const int wifi=radio_wifi_current(),ble=radio_ble_current();
    if(wifi>=0)cJSON_AddNumberToObject(tx,"wifiAppliedDbm",wifi);
    else cJSON_AddNullToObject(tx,"wifiAppliedDbm");
    if(ble>=-15)cJSON_AddNumberToObject(tx,"bleAppliedDbm",ble);
    else cJSON_AddNullToObject(tx,"bleAppliedDbm");
    if(radio_wifi_target>=0)cJSON_AddNumberToObject(tx,"wifiTargetDbm",radio_wifi_target);
    else cJSON_AddNullToObject(tx,"wifiTargetDbm");
    if(radio_ble_target>=-15)cJSON_AddNumberToObject(tx,"bleTargetDbm",radio_ble_target);
    else cJSON_AddNullToObject(tx,"bleTargetDbm");
}
static bool radio_command(const cJSON *payload,char *message,size_t cap){
    if(!cJSON_IsObject(payload)){snprintf(message,cap,"Invalid radio payload");return false;}
    const cJSON *wifi=cJSON_GetObjectItemCaseSensitive(payload,"wifiDbm");
    const cJSON *ble=cJSON_GetObjectItemCaseSensitive(payload,"bleDbm");
    if((wifi!=NULL)==(ble!=NULL)){
        snprintf(message,cap,"Change exactly one radio at a time");return false;
    }
    const bool is_wifi=wifi!=NULL;
    const cJSON *value=is_wifi?wifi:ble;
    if(!cJSON_IsNumber(value)||value->valuedouble!=(double)value->valueint ||
       (is_wifi?radio_wifi_index(value->valueint):radio_ble_index(value->valueint))<0){
        snprintf(message,cap,"Unsupported TX power step");return false;
    }
    int dbm=value->valueint;
    const bool applied=is_wifi?radio_apply_wifi(dbm):radio_apply_ble(dbm);
    if(!applied){
        snprintf(message,cap,"%s PHY rejected setting or readback differs",is_wifi?"Wi-Fi":"BLE");
        return false;
    }
    if(!radio_save_target(is_wifi,dbm)){
        snprintf(message,cap,"%s power changed but NVS persistence FAILED",is_wifi?"Wi-Fi":"BLE");
        return false;
    }
    if(is_wifi)radio_wifi_target=dbm;else radio_ble_target=dbm;
    snprintf(message,cap,"%s TX power applied, read back, and persisted: %d dBm",
             is_wifi?"Wi-Fi":"BLE",dbm);
    return true;
}


/* ESP32-C6 Wi-Fi/BLE coex: software API ACK, not physical airtime readback.
 * Balanced is the safe default; Bluetooth Preferred is opt-in. Both settings
 * survive reboots in a separate NVS namespace. Avoid any Wi-Fi reconnect.
 */
static bool coex_loaded=false,coex_accepted=false;
static int coex_target=0,coex_wifi_ps_target=0;
static const char *coex_name(int v){return v==1?"bluetooth":"balanced";}
static const char *coex_ps_name(int v){return v==1?"minModem":"off";}
static void coex_load(void){
    if(coex_loaded)return;
    coex_loaded=true;
    nvs_handle_t n;
    if(nvs_open("jh2_coex",NVS_READONLY,&n)!=ESP_OK)return;
    uint8_t b=0;
    if(nvs_get_u8(n,"prefer",&b)==ESP_OK&&b<=1)coex_target=b;
    if(nvs_get_u8(n,"wifi_ps",&b)==ESP_OK&&b<=1)coex_wifi_ps_target=b;
    nvs_close(n);
}
static bool coex_save(const char *key,int value){
    nvs_handle_t n;
    if(nvs_open("jh2_coex",NVS_READWRITE,&n)!=ESP_OK)return false;
    esp_err_t e=nvs_set_u8(n,key,(uint8_t)value);
    if(e==ESP_OK)e=nvs_commit(n);
    nvs_close(n);
    return e==ESP_OK;
}
static int coex_wifi_ps_actual(void){
    wifi_ps_type_t mode=WIFI_PS_NONE;
    if(esp_wifi_get_ps(&mode)!=ESP_OK)return -1;
    return mode==WIFI_PS_NONE?0:mode==WIFI_PS_MIN_MODEM?1:2;
}
static void coex_restore(void){
    coex_load();
    if(!coex_accepted){
        if(esp_coex_preference_set(coex_target==1?ESP_COEX_PREFER_BT:ESP_COEX_PREFER_BALANCE)==ESP_OK)
            coex_accepted=true;
    }
    if(coex_wifi_ps_actual()!=coex_wifi_ps_target)
        (void)esp_wifi_set_ps(coex_wifi_ps_target?WIFI_PS_MIN_MODEM:WIFI_PS_NONE);
}
static void coex_status(cJSON *status){
    coex_restore();
    cJSON *c=cJSON_AddObjectToObject(status,"nanoCoexistence");
    if(!c)return;
    cJSON_AddBoolToObject(c,"supported",true);
    cJSON_AddBoolToObject(c,"preferenceAccepted",coex_accepted);
    cJSON_AddStringToObject(c,"preferenceTarget",coex_name(coex_target));
    if(coex_accepted)cJSON_AddStringToObject(c,"preferenceApplied",coex_name(coex_target));
    else cJSON_AddNullToObject(c,"preferenceApplied");
    cJSON_AddStringToObject(c,"wifiPowerSaveTarget",coex_ps_name(coex_wifi_ps_target));
    const int actual=coex_wifi_ps_actual();
    if(actual<=1&&actual>=0)cJSON_AddStringToObject(c,"wifiPowerSaveApplied",coex_ps_name(actual));
    else cJSON_AddNullToObject(c,"wifiPowerSaveApplied");
    cJSON_AddStringToObject(c,"source","ESP-IDF preference API success; Wi-Fi PS readback");
    cJSON_AddBoolToObject(c,"backgroundSurveyPausedForStreaming",true);
}
static bool coex_command(const cJSON *payload,char *message,size_t size){
    if(!cJSON_IsObject(payload)||!payload->child||payload->child->next){
        snprintf(message,size,"Exactly one coexistence setting required");return false;
    }
    const cJSON *pref=cJSON_GetObjectItemCaseSensitive(payload,"preference");
    const cJSON *ps=cJSON_GetObjectItemCaseSensitive(payload,"wifiPowerSave");
    if((pref!=NULL)==(ps!=NULL)){
        snprintf(message,size,"Unknown or conflicting coexistence setting");return false;
    }
    const cJSON *v=pref?pref:ps;
    if(!cJSON_IsString(v)||!v->valuestring){
        snprintf(message,size,"Invalid coexistence setting");return false;
    }
    const int choice=pref?(strcmp(v->valuestring,"bluetooth")==0?1:
        strcmp(v->valuestring,"balanced")==0?0:-1):
        (strcmp(v->valuestring,"minModem")==0?1:
         strcmp(v->valuestring,"off")==0?0:-1);
    if(choice<0){snprintf(message,size,"Unsupported coexistence mode");return false;}
    coex_load();
    if(pref){
        esp_err_t err=esp_coex_preference_set(choice?ESP_COEX_PREFER_BT:ESP_COEX_PREFER_BALANCE);
        if(err!=ESP_OK){
            snprintf(message,size,"ESP-IDF coexistence API rejected mode: %s",esp_err_to_name(err));
            return false;
        }
        coex_accepted=true;
        if(!coex_save("prefer",choice)){
            snprintf(message,size,"Coexistence API accepted but NVS persistence failed");return false;
        }
        coex_target=choice;
        snprintf(message,size,"ESP-IDF coexistence mode accepted and persisted: %s",coex_name(choice));
        return true;
    }
    esp_err_t err=esp_wifi_set_ps(choice?WIFI_PS_MIN_MODEM:WIFI_PS_NONE);
    if(err!=ESP_OK||coex_wifi_ps_actual()!=choice){
        snprintf(message,size,"Wi-Fi power-save change rejected or hardware readback differed");return false;
    }
    if(!coex_save("wifi_ps",choice)){
        snprintf(message,size,"Wi-Fi PS changed but NVS persistence failed");return false;
    }
    coex_wifi_ps_target=choice;
    snprintf(message,size,"Wi-Fi power save verified and persisted: %s",coex_ps_name(choice));
    return true;
}

static uint32_t committed_notice_cursor=0;
static SemaphoreHandle_t ack_lock;

typedef struct {char *data; size_t len,cap; bool exceeded;} http_output;
static esp_err_t receive_http(esp_http_client_event_t *event){
    if(event->event_id!=HTTP_EVENT_ON_DATA || !event->user_data)return ESP_OK;
    http_output *out=event->user_data;
    if(event->data_len<=0)return ESP_OK;
    size_t n=(size_t)event->data_len;
    if(out->len+n>=MAX_ORACLE_BODY){out->exceeded=true;return ESP_FAIL;}
    if(out->len+n+1>out->cap){
        size_t next=out->cap?out->cap*2:2048;
        while(next<out->len+n+1)next*=2;
        if(next>MAX_ORACLE_BODY)next=MAX_ORACLE_BODY;
        char *ptr=realloc(out->data,next);
        if(!ptr){out->exceeded=true;return ESP_ERR_NO_MEM;}
        out->data=ptr;out->cap=next;
    }
    memcpy(out->data+out->len,event->data,n);
    out->len+=n;out->data[out->len]=0;
    return ESP_OK;
}
static bool safe_hex64(const char *s){
    if(!s||strlen(s)!=64)return false;
    for(size_t i=0;i<64;i++)if(!isxdigit((unsigned char)s[i]))return false;
    return true;
}
static bool safe_https_endpoint(const char *s){
    if(!s || strncmp(s,"https://",8)!=0 || strlen(s)>MAX_ENDPOINT-50)return false;
    for(const char *p=s;*p;p++)if((unsigned char)*p<0x21 || *p=='#'||*p=='?'||*p=='@')return false;
    return true;
}
static bool json_string(cJSON *root,const char *name,char *dest,size_t cap){
    cJSON *value=cJSON_GetObjectItemCaseSensitive(root,name);
    if(!cJSON_IsString(value)||!value->valuestring)return false;
    const size_t n=strlen(value->valuestring);
    if(n>=cap)return false;
    memcpy(dest,value->valuestring,n+1);return n>0;
}
static cJSON *load_json(const char *path){
    FILE *f=fopen(path,"rb");
    if(!f)return NULL;
    if(fseek(f,0,SEEK_END)!=0){fclose(f);return NULL;}
    long size=ftell(f);
    if(size<=0||size>16384 || fseek(f,0,SEEK_SET)!=0){fclose(f);return NULL;}
    char *b=calloc((size_t)size+1,1);
    if(!b){fclose(f);return NULL;}
    size_t read=fread(b,1,(size_t)size,f);
    fclose(f);
    if(read!=(size_t)size){free(b);return NULL;}
    cJSON *result=cJSON_Parse(b);
    free(b);return result;
}
static bool load_saved_settings(void){
    const esp_vfs_littlefs_conf_t options={
       .base_path="/littlefs",.partition_label="storage",
       .format_if_mount_failed=false,.dont_mount=false,
    };
    esp_err_t err=esp_vfs_littlefs_register(&options);
    if(err!=ESP_OK && err!=ESP_ERR_INVALID_STATE){
        ESP_LOGE(TAG,"Unable to read existing LittleFS without formatting (err=%s)",esp_err_to_name(err));
        return false;
    }
    cJSON *secrets=load_json("/littlefs/secrets.json");
    if(!secrets){
        ESP_LOGE(TAG,"Existing secrets.json not readable; refusing to reset or re-pair");
        return false;
    }
    bool e=json_string(secrets,"oracleEndpoint",endpoint,sizeof(endpoint));
    bool t=json_string(secrets,"oracleBridgeToken",bridge_token,sizeof(bridge_token));
    bool b=json_string(secrets,"oracleBridgeId",bridge_id,sizeof(bridge_id));
    (void)json_string(secrets,"ssid",ssid,sizeof(ssid));
    (void)json_string(secrets,"wifiPassword",password,sizeof(password));
    cJSON_Delete(secrets);
    if(!e||!t||!b||!safe_https_endpoint(endpoint)||!safe_hex64(bridge_token)){
        ESP_LOGE(TAG,"Saved Oracle credentials missing/invalid; no secrets were changed");
        return false;
    }
    // Existing production firmware mirrors Wi-Fi credentials into NVS. Use
    // the same backup when the legacy LittleFS secrets omit Wi-Fi details.
    if(!ssid[0]){
        nvs_handle_t handle;
        if(nvs_open("jh2-network",NVS_READONLY,&handle)==ESP_OK){
            size_t len=sizeof(ssid);
            if(nvs_get_str(handle,"ssid",ssid,&len)!=ESP_OK)ssid[0]=0;
            len=sizeof(password);
            if(nvs_get_str(handle,"password",password,&len)!=ESP_OK)password[0]=0;
            nvs_close(handle);
        }
    }
    if(!ssid[0]){ESP_LOGE(TAG,"No stored Wi-Fi; no AP/reset triggered");return false;}
    return true;
}
// Server credential rotation is a two-phase exchange. Save the new bridge
// token atomically BEFORE using it, then connect on the following sync to
// confirm the pending token. A failed file write keeps the old token active.
static bool accept_rotated_credentials(const cJSON *credential){
    if(!cJSON_IsObject(credential))return true;
    char next_endpoint[MAX_ENDPOINT]={0},next_token[MAX_TOKEN]={0},next_id[MAX_NAME]={0};
    if(!json_string((cJSON*)credential,"endpoint",next_endpoint,sizeof(next_endpoint))||
       !json_string((cJSON*)credential,"token",next_token,sizeof(next_token))||
       !json_string((cJSON*)credential,"bridgeId",next_id,sizeof(next_id))||
       !safe_https_endpoint(next_endpoint)||!safe_hex64(next_token)){
        ESP_LOGE(TAG,"Received invalid bridge credential rotation; preserving current token");
        return false;
    }
    char active[MAX_ENDPOINT]={0};
    if(jh2_endpoint_get(active,sizeof(active))){
        if(strcmp(active,next_endpoint)){
            // The signed endpoint file is authoritative. Older server builds
            // may still return their previous public URL during token rotation.
            ESP_LOGW(TAG,"Credential rotation returned a stale endpoint; retaining signed discovery");
            snprintf(next_endpoint,sizeof(next_endpoint),"%s",active);
        }
    }else if(strcmp(endpoint,next_endpoint)){
        ESP_LOGW(TAG,"Credential rotation differs from the saved endpoint before signed discovery; preserving current pairing");
        return false;
    }
    cJSON *secrets=load_json("/littlefs/secrets.json");
    if(!secrets)return false;
    cJSON_DeleteItemFromObjectCaseSensitive(secrets,"oracleEndpoint");
    cJSON_DeleteItemFromObjectCaseSensitive(secrets,"oracleBridgeToken");
    cJSON_DeleteItemFromObjectCaseSensitive(secrets,"oracleBridgeId");
    cJSON_AddStringToObject(secrets,"oracleEndpoint",next_endpoint);
    cJSON_AddStringToObject(secrets,"oracleBridgeToken",next_token);
    cJSON_AddStringToObject(secrets,"oracleBridgeId",next_id);
    char *encoded=cJSON_PrintUnformatted(secrets);
    cJSON_Delete(secrets);
    if(!encoded)return false;
    size_t count=strlen(encoded);
    bool saved=false;
    if(count>0&&count<16384){
        FILE *f=fopen("/littlefs/secrets.json.tmp","wb");
        if(f){
            size_t written=fwrite(encoded,1,count,f);
            bool flushed=written==count && fflush(f)==0 && fsync(fileno(f))==0;
            int closed=fclose(f);f=NULL;
            if(flushed && closed==0 &&
               rename("/littlefs/secrets.json.tmp","/littlefs/secrets.json")==0)
                saved=true;
            if(!saved)remove("/littlefs/secrets.json.tmp");
        }
    }
    free(encoded);
    if(!saved){
        ESP_LOGE(TAG,"Credential rotation persistence failed; old token retained");
        return false;
    }
    strcpy(endpoint,next_endpoint);
    strcpy(bridge_token,next_token);
    strcpy(bridge_id,next_id);
    ESP_LOGI(TAG,"Oracle rotated bridge credentials; token redacted and persisted");
    return true;
}
// Native web/recovery service OWNS Wi-Fi, AP fallback, mDNS and DHCP.
// The Oracle transport shares its connection; never initialize Wi-Fi twice.
static bool wifi_setup(void){
    wifi_group=jh2_web_wifi_group();
    if(!wifi_group){
        ESP_LOGE(TAG,"Native Wi-Fi service unavailable; Oracle bridge not started");
        return false;
    }
    return true;
}
// Performance-safe Oracle ↔ Nano sync transport. Only the long-lived bridge
// task uses this handle; all firmware/recovery/bootstrap calls retain independent
// HTTP clients. Holding one handle keeps TCP/TLS alive between 1.1 s syncs,
// eliminating repeated handshakes. No binary asset/SmartDawn BLE changes.
static uint32_t sync_latency_ms=0;
static esp_http_client_handle_t sync_http=NULL;
static http_output response={0};
static char connected_url[MAX_ENDPOINT+80]={0};
static esp_err_t receive_sync_http(esp_http_client_event_t *event){
    // The borrowed handle may be reading a binary asset, not a JSON response.
    if(jh2_asset_preparing())return ESP_OK;
    return receive_http(event);
}
static cJSON *https_json_sync(const char *request_text){
    if(!request_text)return NULL;
    static uint32_t request_count=0;
    char url[MAX_ENDPOINT+80];
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    int written=snprintf(url,sizeof(url),"%s/api/curtain-bridge/sync",active);
    if(written<=0||written>=(int)sizeof(url))return NULL;
    if(sync_http && strcmp(connected_url,url)!=0){
        esp_http_client_cleanup(sync_http);
        sync_http=NULL;connected_url[0]=0;
    }
    bool new_connection=sync_http==NULL;
    if(!sync_http){
        // Keep the response buffer too, avoiding repeated 2–8KiB allocations.
        esp_http_client_config_t cfg={
            .url=url,.cert_pem=(const char *)tls_roots_pem_start,
            .event_handler=receive_sync_http,.user_data=&response,
            .timeout_ms=13000,.buffer_size=2048,.buffer_size_tx=2048,.disable_auto_redirect=true,
            .keep_alive_enable=true,.keep_alive_idle=15,
            .keep_alive_interval=5,.keep_alive_count=3,
        };
        sync_http=esp_http_client_init(&cfg);
        if(!sync_http)return NULL;
        memcpy(connected_url,url,(size_t)written+1);
    }
    // A returned asset handle may still have its GET path. Restore the
    // authenticated sync URL on the same origin before sending JSON.
    if(esp_http_client_set_url(sync_http,url)!=ESP_OK){
        esp_http_client_cleanup(sync_http);sync_http=NULL;connected_url[0]=0;return NULL;
    }
    response.len=0;response.exceeded=false;
    char auth[75];
    snprintf(auth,sizeof(auth),"Bearer %s",bridge_token);
    esp_http_client_set_header(sync_http,"Authorization",auth);
    esp_http_client_set_header(sync_http,"X-JH2-Bridge-Token",bridge_token);
    esp_http_client_set_header(sync_http,"Content-Type","application/json");
    esp_http_client_set_method(sync_http,HTTP_METHOD_POST);
    esp_http_client_set_post_field(sync_http,request_text,(int)strlen(request_text));
    const int64_t start_us=esp_timer_get_time();
    esp_err_t rc=esp_http_client_perform(sync_http);
    sync_latency_ms=(uint32_t)((esp_timer_get_time()-start_us)/1000);
    int code=esp_http_client_get_status_code(sync_http);
    cJSON *result=NULL;
    if(rc==ESP_OK&&code==200&&!response.exceeded&&response.data&&response.len)
        result=cJSON_ParseWithLength(response.data,response.len);
    if(!result){
        ESP_LOGW(TAG,"Oracle sync HTTPS failure rc=%s code=%d bytes=%u",
            esp_err_to_name(rc),code,(unsigned)response.len);
        // Never reuse an uncertain socket/response boundary.
        esp_http_client_cleanup(sync_http);
        sync_http=NULL;connected_url[0]=0;
    }
    // Report cadence every 32 iterations, without credentials or payload data.
    if((++request_count&31U)==0U){
        int64_t elapsed_us=esp_timer_get_time()-start_us;
        ESP_LOGI(TAG,"JH2_SYNC_TRANSPORT ms=%u reusedHandle=%u bodyBytes=%u ok=%u",
            (unsigned)(elapsed_us>0?elapsed_us/1000:0),new_connection?0U:1U,
            (unsigned)response.len,result?1U:0U);
    }
    return result;
}

// Persistent authenticated WSS; no TLS bypass, bounded receive memory, and
// matching report IDs required before the existing ACK/notice commit path.
#define JH2_WS_LIMIT 16384
static esp_websocket_client_handle_t ws_client;
static QueueHandle_t ws_inbox;
static char *ws_partial;
static int ws_partial_len;
static volatile bool ws_fault;
static int64_t ws_retry_at;
static uint32_t ws_report_id,ws_fallbacks;
static char ws_url[MAX_ENDPOINT+80],ws_headers[200];
static uint64_t ws_endpoint_revision;
static void ws_event(void *arg,esp_event_base_t event_base,int32_t event_id,void *event_data){
    (void)arg;(void)event_base;
    if(event_id==WEBSOCKET_EVENT_DISCONNECTED||event_id==WEBSOCKET_EVENT_ERROR||event_id==WEBSOCKET_EVENT_CLOSED){ws_fault=true;return;}
    if(event_id!=WEBSOCKET_EVENT_DATA)return;
    esp_websocket_event_data_t *d=event_data;
    if(!d||d->op_code!=1)return;
    if(d->payload_offset==0){
        free(ws_partial);ws_partial=NULL;ws_partial_len=0;
        if(d->payload_len<=0||d->payload_len>JH2_WS_LIMIT){ws_fault=true;return;}
        ws_partial=malloc((size_t)d->payload_len+1);
        if(!ws_partial){ws_fault=true;return;}
        ws_partial_len=d->payload_len;
    }
    if(!ws_partial||d->data_len<0||d->payload_offset<0||d->payload_offset>ws_partial_len||d->data_len>ws_partial_len-d->payload_offset){ws_fault=true;return;}
    memcpy(ws_partial+d->payload_offset,d->data_ptr,d->data_len);
    if(d->payload_offset+d->data_len==ws_partial_len){
        ws_partial[ws_partial_len]=0;
        char *message=ws_partial;ws_partial=NULL;ws_partial_len=0;
        if(xQueueSend(ws_inbox,&message,0)!=pdTRUE){free(message);ws_fault=true;}
    }
}
static void ws_close(bool fallback){
    if(ws_client){esp_websocket_client_destroy(ws_client);ws_client=NULL;}
    free(ws_partial);ws_partial=NULL;ws_partial_len=0;
    if(ws_inbox){char *p=NULL;while(xQueueReceive(ws_inbox,&p,0)==pdTRUE)free(p);}
    ws_fault=false;
    if(fallback){++ws_fallbacks;ws_retry_at=esp_timer_get_time()+60000000LL;}
}
static bool ws_ready(void){
    const jh2_tuning tune=jh2_tuning_get();
    if(!tune.wsEnabled||jh2_ota_download_active()){if(ws_client)ws_close(false);return false;}
    if(ws_client&&ws_endpoint_revision!=jh2_endpoint_revision())ws_close(false);
    if(ws_client&&(!esp_websocket_client_is_connected(ws_client)||ws_fault))ws_close(true);
    if(ws_client)return true;
    if(esp_timer_get_time()<ws_retry_at)return false;
    if(jh2_asset_preparing()||esp_get_free_heap_size()<tune.wsMinHeap||
       heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)<tune.wsMinBlock){
        ws_retry_at=esp_timer_get_time()+30000000LL;return false;
    }
    // Release the alternative TLS session before allocating another.
    if(sync_http){esp_http_client_cleanup(sync_http);sync_http=NULL;connected_url[0]=0;}
    free(response.data);response=(http_output){0};
    if(!ws_inbox)ws_inbox=xQueueCreate(4,sizeof(char *));
    if(!ws_inbox){ws_retry_at=esp_timer_get_time()+60000000LL;return false;}
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    if(strncmp(active,"https://",8)!=0)return false;
    snprintf(ws_url,sizeof(ws_url),"wss://%s/api/curtain-bridge/channel",active+8);
    snprintf(ws_headers,sizeof(ws_headers),"Authorization: Bearer %s\r\nX-JH2-Bridge-Token: %s\r\n",bridge_token,bridge_token);
    ws_endpoint_revision=jh2_endpoint_revision();ws_fault=false;
    esp_websocket_client_config_t config={
        .uri=ws_url,.headers=ws_headers,.cert_pem=(const char*)tls_roots_pem_start,
        .disable_auto_reconnect=true,.network_timeout_ms=4000,.buffer_size=2048,
        .task_stack=6144,.ping_interval_sec=15,.pingpong_timeout_sec=15
    };
    ws_client=esp_websocket_client_init(&config);
    if(!ws_client){ws_close(true);return false;}
    if(esp_websocket_register_events(ws_client,WEBSOCKET_EVENT_ANY,ws_event,NULL)!=ESP_OK||
       esp_websocket_client_start(ws_client)!=ESP_OK){ws_close(true);return false;}
    int64_t deadline=esp_timer_get_time()+4500000LL;
    while(!ws_fault&&!esp_websocket_client_is_connected(ws_client)&&esp_timer_get_time()<deadline)
        vTaskDelay(pdMS_TO_TICKS(50));
    if(ws_fault||!esp_websocket_client_is_connected(ws_client)){ws_close(true);return false;}
    ESP_LOGI(TAG,"JH2_WSS_CONNECTED");
    return true;
}
static cJSON *ws_sync(const char *data){
    if(!data||!ws_ready())return NULL;
    // sync_document supplies the report envelope for both HTTPS and WSS.
    // Reuse the single serialized document: no duplicate cJSON tree or wire buffer.
    int n=(int)strlen(data);
    int64_t started=esp_timer_get_time();
    int sent=n<=JH2_WS_LIMIT?esp_websocket_client_send_text(ws_client,data,n,pdMS_TO_TICKS(4000)):-1;
    if(sent==n){
        while(!ws_fault&&esp_timer_get_time()-started<5000000LL){
            char *p=NULL;
            if(xQueueReceive(ws_inbox,&p,pdMS_TO_TICKS(100))!=pdTRUE)continue;
            cJSON *reply=cJSON_Parse(p);free(p);
            cJSON *id=cJSON_GetObjectItemCaseSensitive(reply,"reportId");
            if(cJSON_IsNumber(id)&&id->valuedouble==ws_report_id){
                sync_latency_ms=(uint32_t)((esp_timer_get_time()-started)/1000);
                return reply;
            }
            cJSON_Delete(reply);
        }
    }
    ws_close(true);return NULL;
}
static bool ws_live(void){return ws_client&&!ws_fault&&esp_websocket_client_is_connected(ws_client);}

static cJSON *https_json(const char *path,const char *request_text){
    if(strcmp(path,"/api/curtain-bridge/sync")==0){
        cJSON *reply=ws_sync(request_text);
        return reply?reply:https_json_sync(request_text);
    }
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    const size_t endpoint_len=strlen(active),path_len=strlen(path);
    if(endpoint_len+path_len+1>MAX_ENDPOINT+256)return NULL;
    char *url=malloc(endpoint_len+path_len+1);
    if(!url)return NULL;
    const bool public_firmware=strcmp(path,"/api/public-signed-manifest")==0;
    static const char FIRMWARE_URL[]=
        "https://raw.githubusercontent.com/jlc3718-source/CETELUMA_NanoC6_WiFi_BLE_Bridge2/jh2-nanoc6-ota/latest.json";
    if(public_firmware){
        free(url);url=strdup(FIRMWARE_URL);if(!url)return NULL;
    }else{
        memcpy(url,active,endpoint_len);
        memcpy(url+endpoint_len,path,path_len+1);
    }
    http_output out={0};
    esp_http_client_config_t config={
        .url=url,.cert_pem=(const char *)tls_roots_pem_start,
        .event_handler=receive_http,.user_data=&out,
        .timeout_ms=13000,.buffer_size=2048,.buffer_size_tx=2048,.disable_auto_redirect=true,
    };
    esp_http_client_handle_t http=esp_http_client_init(&config);
    free(url);
    if(!http)return NULL;
    char auth[75];
    snprintf(auth,sizeof(auth),"Bearer %s",bridge_token);
    // Never send a private Oracle bridge credential to the public release channel.
    if(!public_firmware){
        esp_http_client_set_header(http,"Authorization",auth);
        esp_http_client_set_header(http,"X-JH2-Bridge-Token",bridge_token);
    }
    esp_http_client_set_header(http,"Content-Type","application/json");
    if(request_text){
        esp_http_client_set_method(http,HTTP_METHOD_POST);
        esp_http_client_set_post_field(http,request_text,(int)strlen(request_text));
    }else esp_http_client_set_method(http,HTTP_METHOD_GET);
    esp_err_t rc=esp_http_client_perform(http);
    int code=esp_http_client_get_status_code(http);
    cJSON *result=NULL;
    if(rc==ESP_OK&&code==200&&!out.exceeded&&out.data&&out.len){
        result=cJSON_ParseWithLength(out.data,out.len);
    }else{
        ESP_LOGW(TAG,"Oracle HTTPS request failed rc=%s code=%d bytes=%u",esp_err_to_name(rc),code,(unsigned)out.len);
    }
    esp_http_client_cleanup(http);
    free(out.data);
    return result;
}
// Small, read-only manufacturer thumbnail tunnel using the existing pinned
// Oracle TLS CA and Nano bridge credentials. No credentials reach the phone.
bool jh2_bridge_factory_preview(uint8_t effect,uint8_t **bytes,size_t *length){
    if(bytes)*bytes=NULL;
    if(length)*length=0;
    if(!bytes||!length||effect>87||!jh2_bridge_ready())return false;
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    char url[MAX_ENDPOINT+80];
    const int n=snprintf(url,sizeof(url),"%s/api/curtain-bridge/preview/%u",
                         active,(unsigned)effect);
    if(n<1||(size_t)n>=sizeof(url))return false;
    http_output out={0};
    const esp_http_client_config_t cfg={
        .url=url,.cert_pem=(const char *)tls_roots_pem_start,
        .event_handler=receive_http,.user_data=&out,
        .timeout_ms=11000,.buffer_size=2048,.buffer_size_tx=1024,.disable_auto_redirect=true,
    };
    esp_http_client_handle_t http=esp_http_client_init(&cfg);
    if(!http)return false;
    char auth[75];snprintf(auth,sizeof(auth),"Bearer %s",bridge_token);
    esp_http_client_set_header(http,"Authorization",auth);
    esp_http_client_set_header(http,"X-JH2-Bridge-Token",bridge_token);
    esp_http_client_set_method(http,HTTP_METHOD_GET);
    const esp_err_t rc=esp_http_client_perform(http);
    const int status=esp_http_client_get_status_code(http);
    const bool valid=rc==ESP_OK&&status==200&&!out.exceeded&&
       out.data&&out.len>=64&&out.len<=16000&&
       memcmp(out.data,"RIFF",4)==0&&memcmp(out.data+8,"WEBP",4)==0;
    esp_http_client_cleanup(http);
    if(valid){*bytes=(uint8_t *)out.data;*length=out.len;return true;}
    free(out.data);
    ESP_LOGW(TAG,"Factory preview unavailable id=%u status=%d",
       (unsigned)effect,status);
    return false;
}
typedef struct {bool requested,busy,available;char version[32],message[170];} ota_discovery_state;
static ota_discovery_state discovery={.message="No signed update check performed"};
static portMUX_TYPE discovery_mux=portMUX_INITIALIZER_UNLOCKED;
static cJSON *discovered_manifest=NULL;
static bool manual_stage_requested=false;
bool jh2_bridge_request_ota_check(void){
    if(!jh2_bridge_ready())return false;
    portENTER_CRITICAL(&discovery_mux);
    discovery.requested=true;
    portEXIT_CRITICAL(&discovery_mux);
    return true;
}
void jh2_bridge_ota_discovery_status(cJSON *out){
    portENTER_CRITICAL(&discovery_mux);
    ota_discovery_state s=discovery;
    portEXIT_CRITICAL(&discovery_mux);
    cJSON_AddBoolToObject(out,"checking",s.requested||s.busy);
    cJSON_AddBoolToObject(out,"available",s.available);
    cJSON_AddStringToObject(out,"availableVersion",s.version);
    cJSON_AddStringToObject(out,"checkMessage",s.message);
}
static bool ota_check_requested(void){
    portENTER_CRITICAL(&discovery_mux);
    bool requested=discovery.requested;
    portEXIT_CRITICAL(&discovery_mux);
    return requested;
}
static void discover_signed_ota(bool manual){
    portENTER_CRITICAL(&discovery_mux);
    discovery.requested=false;discovery.busy=true;
    portEXIT_CRITICAL(&discovery_mux);
    // Never allocate a competing command TLS connection for discovery.
    ws_close(false);
    if(sync_http){esp_http_client_cleanup(sync_http);sync_http=NULL;connected_url[0]=0;}
    free(response.data);response=(http_output){0};
    // Measure after releasing the old transport, before starting another TLS handshake.
    if(esp_get_free_heap_size()<105000 ||
       heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)<32768){
        portENTER_CRITICAL(&discovery_mux);
        discovery.busy=false;
        snprintf(discovery.message,sizeof(discovery.message),"Update check deferred: insufficient TLS memory headroom; retry when idle");
        portEXIT_CRITICAL(&discovery_mux);
        return;
    }
    cJSON *manifest=https_json("/api/curtain/firmware-manifest",NULL);
    char version[32]={0},error[170]={0};
    bool available=manifest&&jh2_validate_signed_manifest(manifest,NATIVE_FW_VERSION,version,sizeof(version),error,sizeof(error));
    cJSON_Delete(discovered_manifest);discovered_manifest=available?manifest:NULL;
    if(!available)cJSON_Delete(manifest);
    manual_stage_requested=(manual_stage_requested||manual)&&available;
    portENTER_CRITICAL(&discovery_mux);
    discovery.available=available;discovery.busy=false;
    snprintf(discovery.version,sizeof(discovery.version),"%s",version);
    snprintf(discovery.message,sizeof(discovery.message),"%s",available?"New signed firmware available":(error[0]?error:"Signed firmware manifest unavailable; retry Check"));
    portEXIT_CRITICAL(&discovery_mux);
}
bool jh2_bridge_signed_firmware(bool install,char *version,size_t version_size,
                                char *error,size_t error_size){
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    if(error&&error_size)error[0]=0;
    if(version&&version_size)version[0]=0;
    // Once SHA-256 verified and staged, Install requires no further network.
    if(install&&jh2_ota_staged_ready())
        return jh2_ota_install_staged(error,error_size);
    // Signed releases are public and do not require the administrator token.
    // Use the authenticated Oracle manifest when linked, otherwise the
    // independent signed GitHub channel. No secrets sent to public GitHub.
    cJSON *manifest=NULL;
    if(jh2_bridge_ready())
        manifest=https_json("/api/curtain/firmware-manifest",NULL);
    if(!manifest)
        manifest=https_json("/api/public-signed-manifest",NULL);
    if(!manifest){
        if(error&&error_size)snprintf(error,error_size,
            "Signed release feed unavailable; existing firmware retained");
        return false;
    }
    char fetched[32]={0};
    bool available=jh2_validate_signed_manifest(manifest,NATIVE_FW_VERSION,
        fetched,sizeof(fetched),error,error_size);
    if(available&&version&&version_size)
        snprintf(version,version_size,"%s",fetched);
    if(available){
        if(install){
            // No flashing in the HTTP handler: Check downloads and verifies
            // in the background, Install only changes boot selection.
            if(!jh2_ota_staged_ready()){
                (void)jh2_ota_stage_signed_via_oracle(manifest,NATIVE_FW_VERSION,active,bridge_token,error,error_size);
                available=false;
                if(error&&error_size&&jh2_ota_download_active())
                    snprintf(error,error_size,"Downloading signed firmware; please wait");
            }else available=jh2_ota_install_staged(error,error_size);
        }else{
            // A click on Check starts the download automatically.
            if(!jh2_ota_staged_ready()&&!jh2_ota_download_active())
                available=jh2_ota_stage_signed_via_oracle(manifest,NATIVE_FW_VERSION,active,bridge_token,error,error_size);
            else available=true;
        }
    }
    cJSON_Delete(manifest);
    return available;
}
static void append_ack(uint64_t command_id,const char *state,const char *message,bool ble_transmitted){
    cJSON *record=cJSON_CreateObject();
    if(!record)return;
    cJSON_AddNumberToObject(record,"id",(double)command_id);
    cJSON_AddStringToObject(record,"state",state);
    cJSON *result=cJSON_AddObjectToObject(record,"result");
    cJSON_AddBoolToObject(result,"ok",strcmp(state,"failed")!=0);
    cJSON_AddStringToObject(result,"message",message);
    cJSON_AddBoolToObject(result,"bleTransmitted",ble_transmitted);
    cJSON_AddBoolToObject(result,"connected",ble_transmitted);
    cJSON_AddBoolToObject(result,"physicalPlaybackConfirmed",false);
    char *json=cJSON_PrintUnformatted(record);
    cJSON_Delete(record);
    if(!json)return;
    xSemaphoreTake(ack_lock,portMAX_DELAY);
    if(ack_count<MAX_ACKS){
        acks[ack_count++]=(ack_record){.command_id=command_id,.json=json};
    }else{
        // Never falsely ACK a command. Stop buffering new commands until
        // the Oracle sync has confirmed the prior ACK batch.
        free(json);
        ESP_LOGE(TAG,"ACK_BUFFER_FULL: refusing command; existing ACKs retained");
    }
    xSemaphoreGive(ack_lock);
}
static void asset_report(uint64_t id,const char *state,const char *message,bool ble){
    append_ack(id,state,message,ble);
}
// Stop is asynchronous because the worker may be in an HTTPS read. Do not
// acknowledge a clean Stop or accept a replacement until that worker exits.
static bool stop_image_stream_and_wait(void){
    jh2_asset_stream_stop();
    for(int attempt=0;attempt<160&&jh2_asset_stream_active();attempt++)
        vTaskDelay(pdMS_TO_TICKS(100));
    return !jh2_asset_stream_active();
}
#if CONFIG_JH2_NATIVE_READONLY_ACCEPTANCE
#define NATIVE_SLOT_READ_ONLY true
#else
#define NATIVE_SLOT_READ_ONLY false
#endif
static jh2_slot_session native_slot_session={0};
static char staged_native_sha[65]={0};
static uint32_t staged_native_cid=0,staged_native_size=0;

static bool slot_write_ram(void *context,const uint8_t *packet,size_t len){
    (void)context;return jh2_ble_raw_write(JH2_SLOT_UPLOAD_UUID,packet,len,2000);
}
static bool slot_reply_ram(void *context,uint16_t opcode,uint8_t id,uint32_t parts,const char **error){
    return jh2_ble_upload_reply((uint32_t*)context,opcode,id,parts,12000,error);
}
static void slot_pace_ram(void *context){(void)context;vTaskDelay(pdMS_TO_TICKS(25));}
/* Native flash writes need controller processing time; the 25ms unthrottled
 * 1.1.70 transfer received controller final rejection code 251. Keep RAM test
 * uploader unchanged, pace registered files at 120ms plus true 2933 ACKs. */
static void slot_pace_native(void *context){(void)context;vTaskDelay(pdMS_TO_TICKS(120));}
static bool slot_progress_native(void *context,uint32_t parts,uint32_t minimum,
                                 const char **error){
    return jh2_ble_upload_progress((uint32_t*)context,parts,minimum,15000,error);
}
static void handle_command(const cJSON *row,const cJSON *assets){
    char active[MAX_ENDPOINT]={0};effective_endpoint(active);
    cJSON *id=cJSON_GetObjectItemCaseSensitive(row,"id");
    cJSON *action=cJSON_GetObjectItemCaseSensitive(row,"action");
    cJSON *payload=cJSON_GetObjectItemCaseSensitive(row,"payload");
    if(!cJSON_IsNumber(id)||!cJSON_IsString(action)||!action->valuestring)return;
    const uint64_t current=(uint64_t)id->valuedouble;
    if(current<=last_command)return;
#if CONFIG_JH2_NATIVE_READONLY_ACCEPTANCE
    // Stage-1 field acceptance: Oracle provides diagnostics and read-only
    // 205/167/2904 ONLY. Queued old visual, OTA, upload, or schedule actions
    // must not mutate the curtain during inventory recovery.
    if(strcmp(action->valuestring,"rawWrite")!=0 &&
       strcmp(action->valuestring,"status")!=0 &&
       strcmp(action->valuestring,"nanoInfo")!=0 &&
       strcmp(action->valuestring,"connect")!=0 &&
       strcmp(action->valuestring,"subscribeRaw")!=0 &&
       strcmp(action->valuestring,"nanoFirmwareCheck")!=0 &&
       strcmp(action->valuestring,"nanoInstallUpdate")!=0 &&
       strcmp(action->valuestring,"nanoEnterRecovery")!=0){
        append_ack(current,"failed","Native read-only acceptance: display writes and OTA disabled",false);
        last_command=current;
        return;
    }
#endif
    if(strcmp(action->valuestring,"nanoCoexistence")==0){
        char result[170]={0};
        bool ok=coex_command(payload,result,sizeof(result));
        append_ack(current,ok?"applied":"failed",result,false);
    }else if(strcmp(action->valuestring,"nanoTxPower")==0){
        char result[170]={0};
        bool ok=radio_command(payload,result,sizeof(result));
        append_ack(current,ok?"applied":"failed",result,false);
    }else if(strcmp(action->valuestring,"sequenceStart")==0){
        cJSON *items=cJSON_GetObjectItemCaseSensitive(payload,"effects");
        cJSON *interval=cJSON_GetObjectItemCaseSensitive(payload,"intervalSeconds");
        uint8_t effects[88]={0};int n=cJSON_IsArray(items)?cJSON_GetArraySize(items):0;
        bool valid=n>=2&&n<=88&&cJSON_IsNumber(interval)
            &&interval->valueint>=5&&interval->valueint<=3600;
        if(valid){
            for(int i=0;i<n;i++){
                cJSON *item=cJSON_GetArrayItem(items,i);
                if(!cJSON_IsNumber(item)||item->valueint<0||item->valueint>87){valid=false;break;}
                effects[i]=(uint8_t)item->valueint;
            }
        }
        bool idle=stop_image_stream_and_wait();
        bool started=idle&&valid&&jh2_native_sequence_start(effects,(size_t)n,(uint32_t)interval->valueint);
        append_ack(current,started?"applied":"failed",
            started?"Native effect sequence started":"Invalid sequence or BLE unavailable",started);
    }else if(strcmp(action->valuestring,"assetSpeed")==0){
        cJSON *percent=cJSON_GetObjectItemCaseSensitive(payload,"percent");
        const bool valid=cJSON_IsNumber(percent)&&percent->valuedouble==(double)percent->valueint &&
                         percent->valueint>=25&&percent->valueint<=300;
        const bool accepted=valid&&jh2_asset_stream_set_speed((uint16_t)percent->valueint);
        append_ack(current,accepted?"applied":"failed",
            accepted?"Nano animation speed adjusted locally without stopping playback":
                     "Invalid speed; use 25 to 300 percent",false);
    }else if(strcmp(action->valuestring,"assetStop")==0){
        bool idle=stop_image_stream_and_wait();
        append_ack(current,idle?"applied":"failed",
            idle?"Native image stream fully stopped; ready for next image":
                 "Image stream stop timed out; next image not yet safe",false);
    }else if(strcmp(action->valuestring,"asset")==0){
        jh2_native_sequence_stop();
        cJSON *requested=cJSON_GetObjectItemCaseSensitive(payload,"sha256");
        const char *sha=cJSON_IsString(requested)?requested->valuestring:NULL;
        uint32_t bytes=0;
        cJSON *entry=NULL;
        if(sha&&strlen(sha)==64){
            cJSON_ArrayForEach(entry,assets){
                cJSON *digest=cJSON_GetObjectItemCaseSensitive(entry,"sha256");
                cJSON *count=cJSON_GetObjectItemCaseSensitive(entry,"bytes");
                if(cJSON_IsString(digest)&&cJSON_IsNumber(count) &&
                   strcmp(digest->valuestring,sha)==0&&count->valuedouble>0 &&
                   count->valuedouble<=4194304){
                    bytes=(uint32_t)count->valuedouble;
                    break;
                }
            }
        }
        // New image replaces a previous loop atomically at the BLE worker
        // boundary. Do not make the caller send a separate Stop first.
        bool idle=stop_image_stream_and_wait();
        // The asset worker owns the sole TLS connection during cache preparation.
        esp_http_client_handle_t borrowed=NULL;
        if(idle&&bytes){
            ws_close(false);
            // Borrow only the existing same-endpoint HTTPS sync connection.
            // The bridge does no sync during asset_preparing.
            char expected[MAX_ENDPOINT+80];
            int n=snprintf(expected,sizeof(expected),"%s/api/curtain-bridge/sync",active);
            if(sync_http&&n>0&&n<(int)sizeof(expected)&&!strcmp(connected_url,expected)){
                borrowed=sync_http;sync_http=NULL;
            }else if(sync_http){
                esp_http_client_cleanup(sync_http);sync_http=NULL;connected_url[0]=0;
            }
            free(response.data);response=(http_output){0};
        }
        bool started=idle&&bytes&&jh2_asset_stream_start(active,bridge_token,sha,bytes,current,asset_report,borrowed);
        if(!started&&borrowed)sync_http=borrowed;
        append_ack(current,started?"downloaded":"failed",
           started?"Authenticated Oracle image stream started":
                    (!idle?"Previous image stream is still stopping":
                     "Requested image digest missing from Oracle sync or BLE worker unavailable"),false);

    }else if(strcmp(action->valuestring,"nativeSlotStage")==0){
        cJSON *digest=cJSON_GetObjectItemCaseSensitive(payload,"sha256");
        cJSON *target=cJSON_GetObjectItemCaseSensitive(payload,"cid");
        const char *sha=cJSON_IsString(digest)?digest->valuestring:NULL;
        uint32_t cid=cJSON_IsNumber(target)&&target->valuedouble>=1&&
            target->valuedouble<=4294967295.0?(uint32_t)target->valuedouble:0;
        uint32_t bytes=0;cJSON *entry=NULL;
        cJSON_ArrayForEach(entry,assets){
            cJSON *h=cJSON_GetObjectItemCaseSensitive(entry,"sha256");
            cJSON *count=cJSON_GetObjectItemCaseSensitive(entry,"bytes");
            cJSON *assigned=cJSON_GetObjectItemCaseSensitive(entry,"cid");
            if(sha&&cJSON_IsString(h)&&!strcmp(sha,h->valuestring)&&
               cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry,"native"))&&
               cJSON_IsNumber(assigned)&&assigned->valuedouble==(double)cid&&
               cJSON_IsNumber(count)&&count->valuedouble>=8192&&
               count->valuedouble<=JH2_NATIVE_LOCAL_LIMIT){
                bytes=(uint32_t)count->valuedouble;break;
            }
        }
        // No controller erase or BLE upload occurs during staging. Any
        // failure leaves the existing SmartDawn effect entirely untouched.
        staged_native_sha[0]=0;staged_native_size=0;staged_native_cid=0;
        bool ready=sha&&safe_hex64(sha)&&cid&&bytes&&!NATIVE_SLOT_READ_ONLY;
        if(ready){jh2_native_sequence_stop();ready=stop_image_stream_and_wait();}
        if(ready)ready=jh2_asset_stage_native(active,bridge_token,sha,bytes,cid);
        if(ready){
            memcpy(staged_native_sha,sha,64);staged_native_sha[64]=0;
            staged_native_size=bytes;staged_native_cid=cid;
        }
        append_ack(current,ready?"applied":"failed",
            ready?"Whole native .eff staged to Nano LittleFS and SHA-256/CID verified; old controller effect unchanged":
                  "Native local stage rejected: invalid CID, insufficient flash or authenticated download failed",false);
    }else if(strcmp(action->valuestring,"nativeSlotCommit")==0){
        cJSON *digest=cJSON_GetObjectItemCaseSensitive(payload,"sha256");
        cJSON *target=cJSON_GetObjectItemCaseSensitive(payload,"cid");
        const char *sha=cJSON_IsString(digest)?digest->valuestring:NULL;
        uint32_t cid=cJSON_IsNumber(target)&&target->valuedouble>=1&&
            target->valuedouble<=4294967295.0?(uint32_t)target->valuedouble:0;
        const char *error="No matching verified Nano-local native effect staged";
        bool ready=sha&&safe_hex64(sha)&&cid&&staged_native_size&&
                   cid==staged_native_cid&&!strcmp(sha,staged_native_sha)&&
                   !NATIVE_SLOT_READ_ONLY;
        if(ready){jh2_native_sequence_stop();ready=stop_image_stream_and_wait();}
        if(ready)ready=jh2_asset_native_verified(sha,staged_native_size,cid);
        if(ready){
            unsigned matches=0;uint16_t slot=0;
            bool known=jh2_ble_catalog_cid(cid,&matches,&slot);
            if(known&&matches==0){
                uint32_t cursor=jh2_ble_notice_cursor();
                jh2_slot_io io={.context=&cursor,.write=slot_write_ram,
                               .reply=slot_reply_ram,.pace=slot_pace_native,
                                .progress=slot_progress_native};
                ready=jh2_slot_transfer_file(jh2_native_local_path(),cid,(uint8_t)esp_random(),
                    (uint32_t)(esp_timer_get_time()/1000),known,matches,slot,&io,&error);
                jh2_ble_target_invalidate();
            }else{
                ready=false;error="Fresh complete SmartDawn catalog must show assigned CID empty";
            }
        }
        // One-shot commit. Explicit new stage required before any retry to
        // prevent accidental repeat writes after an uncertain BLE response.
        staged_native_sha[0]=0;staged_native_size=0;staged_native_cid=0;
        native_slot_session.active=false;
        append_ack(current,ready?"applied":"failed",ready?
            "Nano sent entire flash-cached native effect over BLE; controller final ACK received; verify catalog twice":
            (error?error:"Local native upload did not complete"),ready);
    }else if(strcmp(action->valuestring,"nativeSlotUpload")==0){
        cJSON *requested=cJSON_GetObjectItemCaseSensitive(payload,"sha256");
        const char *sha=cJSON_IsString(requested)?requested->valuestring:NULL;
        uint32_t bytes=0;cJSON *entry=NULL;
        cJSON_ArrayForEach(entry,assets){
            cJSON *digest=cJSON_GetObjectItemCaseSensitive(entry,"sha256");
            cJSON *count=cJSON_GetObjectItemCaseSensitive(entry,"bytes");
            if(sha&&cJSON_IsString(digest)&&!strcmp(sha,digest->valuestring)&&
               cJSON_IsTrue(cJSON_GetObjectItemCaseSensitive(entry,"native"))&&
               cJSON_IsNumber(count)&&count->valuedouble>=4096&&count->valuedouble<=JH2_NATIVE_RAM_LIMIT){
                bytes=(uint32_t)count->valuedouble;break;
            }
        }
        const char *error="Native asset missing or cannot fit in volatile RAM";
        unsigned matches=0;uint16_t slot=0;uint8_t *file=NULL;
        bool good=bytes&&safe_hex64(sha)&&!NATIVE_SLOT_READ_ONLY;
        if(good){jh2_native_sequence_stop();good=stop_image_stream_and_wait();}
        if(good)good=jh2_asset_fetch_ram(active,bridge_token,sha,bytes,&file);
        if(good){
            bool known=jh2_ble_target_section(&matches,&slot);
            uint32_t cursor=jh2_ble_notice_cursor();
            jh2_slot_io io={.context=&cursor,.write=slot_write_ram,.reply=slot_reply_ram,.pace=slot_pace_ram};
            good=jh2_slot_transfer(file,bytes,(uint8_t)esp_random(),
                (uint32_t)(esp_timer_get_time()/1000),known,matches,slot,&io,&error);
            jh2_ble_target_invalidate();
        }
        free(file);native_slot_session.active=false;
        append_ack(current,good?"applied":"failed",good?
            "Controller completed continuous native RAM upload; catalog verification required":
            (error?error:"Native RAM upload failed"),good);
    }else if(strcmp(action->valuestring,"eufyBleScan")==0||strcmp(action->valuestring,"eufyBle")==0){
        append_ack(current,"failed","Nano curtain-only firmware: Eufy BLE unavailable",false);
    }else if(strcmp(action->valuestring,"status")==0||strcmp(action->valuestring,"nanoInfo")==0){
        append_ack(current,"applied","Native ESP-IDF connected to Oracle",false);
    }else if(strcmp(action->valuestring,"curtainReboot")==0){
        // Typed operation, never passed through the raw native-slot validator.
        // Only restart the SmartDawn controller; no reset or settings erase.
        jh2_native_sequence_stop();
        bool idle=stop_image_stream_and_wait();
        bool sent=idle&&jh2_native_curtain_reboot();
        append_ack(current,sent?"applied":"failed",
            sent?"SmartDawn reboot command transmitted; await Bluetooth reconnect":
                 "SmartDawn reboot not acknowledged; no blind retry",sent);
    }else if(strcmp(action->valuestring,"nanoReboot")==0){
        // Select no new partition and retain all NVS/LittleFS settings.
        // Restart only after this command receipt has reached the server.
        if(jh2_ota_download_active()||jh2_ota_staged_ready()){
            append_ack(current,"failed","Nano reboot deferred during signed OTA",false);
        }else{
            jh2_native_sequence_stop();
            bool idle=stop_image_stream_and_wait();
            append_ack(current,idle?"applied":"failed",idle?
                "Nano reboot accepted; waiting for server receipt":"Nano animation did not stop safely",false);
            if(idle)restart_after_ack=current;
        }
    }else if(strcmp(action->valuestring,"nanoEnterRecovery")==0){
        // This command switches only to the trusted, existing factory
        // browser updater. It does not erase the display or flash partitions.
        append_ack(current,"applied","Entering local browser recovery updater",false);
        jh2_web_request_recovery();
        restart_after_ack=current;
    }else if(strcmp(action->valuestring,"nanoAutoUpdate")==0){
        cJSON *enabled=cJSON_GetObjectItemCaseSensitive(payload,"enabled");
        const bool valid=cJSON_IsTrue(enabled)||cJSON_IsFalse(enabled);
        const bool saved=valid&&jh2_bridge_set_auto_update_enabled(cJSON_IsTrue(enabled));
        append_ack(current,saved?"applied":"failed",saved?
            (cJSON_IsTrue(enabled)?"Automatic signed OTA enabled and saved":"Automatic signed OTA disabled"):
            "Invalid or unsaved auto-update preference",false);
    }else if(strcmp(action->valuestring,"nanoFirmwareCheck")==0){
        bool queued=jh2_bridge_request_ota_check();
        append_ack(current,queued?"applied":"failed",queued?"Immediate signed firmware discovery requested; see OTA check status":"Firmware check bridge unavailable",false);
    }else if(strcmp(action->valuestring,"nanoInstallUpdate")==0){
        char version[32]={0},error[160]={0};
        bool installed=jh2_bridge_signed_firmware(true,version,sizeof(version),error,sizeof(error));
        append_ack(current,installed?"applied":"failed",
          installed?"Verified signed A/B update staged and selected for reboot":error,false);
        if(installed)restart_after_ack=current;
    }else if(strcmp(action->valuestring,"connect")==0||
             strcmp(action->valuestring,"subscribeRaw")==0){
        append_ack(current,"applied","Native GATT connection managed by NimBLE central",false);
    }else if(strcmp(action->valuestring,"scan")==0){
        bool accepted=jh2_ble_scan_start();
        append_ack(current,accepted?"applied":"failed",
                   accepted?"Native scan requested":"Native scan failed",false);
    }else if(strcmp(action->valuestring,"disconnect")==0){
        bool accepted=jh2_ble_disconnect();
        append_ack(current,accepted?"applied":"failed",
                   accepted?"Native Bluetooth disconnect requested":"BLE disconnect failed",false);
    }else if(strcmp(action->valuestring,"selectController")==0){
        cJSON *mac=cJSON_GetObjectItemCaseSensitive(payload,"mac");
        bool accepted=cJSON_IsString(mac)&&
                      jh2_ble_select_target(mac->valuestring);
        append_ack(current,accepted?"applied":"failed",
                   accepted?"Bluetooth controller selected and persisted":
                            "Controller was not observed in Nano scan or cannot be persisted",false);
    }else if(strcmp(action->valuestring,"power")==0 ||
             strcmp(action->valuestring,"brightness")==0 ||
             strcmp(action->valuestring,"speed")==0 ||
             strcmp(action->valuestring,"layout")==0 ||
             strcmp(action->valuestring,"effect")==0 ||
             strcmp(action->valuestring,"nativePlay")==0 ||
             strcmp(action->valuestring,"solid")==0){
        // An explicit visual command supersedes an old long-running animation.
        jh2_native_sequence_stop();
        if(jh2_asset_stream_active())(void)stop_image_stream_and_wait();
        bool delivered=false;
        cJSON *value=cJSON_GetObjectItemCaseSensitive(payload,"value");
        const char *name=action->valuestring;
        if(!jh2_asset_stream_active()){
            if(strcmp(name,"power")==0){
                cJSON *on=cJSON_GetObjectItemCaseSensitive(payload,"on");
                if(cJSON_IsBool(on))delivered=jh2_native_power(cJSON_IsTrue(on));
            }else if(strcmp(name,"brightness")==0){
                if(cJSON_IsNumber(value))delivered=jh2_native_brightness(value->valueint);
            }else if(strcmp(name,"speed")==0){
                if(cJSON_IsNumber(value))delivered=jh2_native_speed(value->valueint);
            }else if(strcmp(name,"layout")==0){
                if(cJSON_IsNumber(value))delivered=jh2_native_layout(value->valueint);
            }else if(strcmp(name,"effect")==0){
                cJSON *id=cJSON_GetObjectItemCaseSensitive(payload,"id");
                if(cJSON_IsNumber(id))delivered=jh2_native_effect(id->valueint);
            }else if(strcmp(name,"nativePlay")==0){
                cJSON *cid=cJSON_GetObjectItemCaseSensitive(payload,"cid");
                cJSON *slot=cJSON_GetObjectItemCaseSensitive(payload,"slot");
                if(cJSON_IsNumber(cid)&&cJSON_IsNumber(slot)&&cid->valuedouble>=0&&slot->valuedouble>=0)
                    delivered=jh2_native_play((uint32_t)cid->valuedouble,(uint32_t)slot->valuedouble);
            }else if(strcmp(name,"solid")==0){
                cJSON *color=cJSON_GetObjectItemCaseSensitive(payload,"color");
                cJSON *level=cJSON_GetObjectItemCaseSensitive(payload,"brightness");
                if(cJSON_IsString(color)&&color->valuestring&&strlen(color->valuestring)==7
                   &&color->valuestring[0]=='#'){
                    bool valid=true;
                    for(int i=1;i<7;i++)
                        if(!isxdigit((unsigned char)color->valuestring[i]))valid=false;
                    if(valid)delivered=jh2_native_solid(
                        (uint32_t)strtoul(color->valuestring+1,NULL,16),
                        cJSON_IsNumber(level)?level->valueint:100);
                }
            }
        }
        append_ack(current,delivered?"applied":"failed",
          delivered?"Native SmartDawn command acknowledged by GATT; physical display unconfirmed":
          "Native SmartDawn command rejected or GATT unavailable",delivered);
    }else if(strcmp(action->valuestring,"sequenceStop")==0){
        jh2_native_sequence_stop();
        bool idle=stop_image_stream_and_wait();
        append_ack(current,idle?"applied":"failed",
            idle?"Native sequence and image stream fully stopped":
                 "Native sequence stopped, but image stream is still stopping",false);
    }else if(strcmp(action->valuestring,"nanoResumeOracle")==0){
        append_ack(current,"applied","Oracle scheduling resumed",false);
    }else if(strcmp(action->valuestring,"rawWrite")==0){
        cJSON *uuid=cJSON_GetObjectItemCaseSensitive(payload,"uuid");
        cJSON *data=cJSON_GetObjectItemCaseSensitive(payload,"data");
        const char *error="Missing native UUID or data";
        bool delivered=false;
        if(cJSON_IsString(uuid)&&cJSON_IsString(data)){
            uint8_t bytes[508];size_t n=0;
            if(mbedtls_base64_decode(bytes,sizeof(bytes),&n,
                (const unsigned char*)data->valuestring,strlen(data->valuestring))==0){
                unsigned matches=0;uint16_t slot=0;
                const uint16_t decoded_op=jh2_slot_command_opcode(bytes,n);
                const uint32_t assigned_cid=jh2_slot_packet_cid(&native_slot_session,
                    uuid->valuestring,bytes,n);
                // M_BOOKMARK_SAVE 2626 is allowed only with both existing
                // controller-stored trial effects, independently confirmed
                // by the Nano's complete, fresh catalog. The packet validator
                // additionally requires EXACTLY those CIDs and playlist 3.
                bool known=false;
                if(decoded_op==2626){
                    unsigned first_matches=0,second_matches=0;
                    uint16_t first_slot=0,second_slot=0;
                    const bool first=jh2_ble_catalog_cid(83928U,&first_matches,&first_slot);
                    const bool second=jh2_ble_catalog_cid(85397U,&second_matches,&second_slot);
                    known=first&&second&&first_matches==1&&second_matches==1&&
                        first_slot==33&&second_slot==35;
                    matches=known?1:0;slot=known?33:0;
                }else{
                    known=assigned_cid?
                        jh2_ble_catalog_cid(assigned_cid,&matches,&slot):
                        jh2_ble_target_section(&matches,&slot);
                }
                jh2_slot_session next=native_slot_session;
                if(jh2_slot_validate(&next,uuid->valuestring,bytes,n,
                    (uint32_t)(esp_timer_get_time()/1000),known,matches,slot,
                    NATIVE_SLOT_READ_ONLY,&error)){
                    const uint16_t op=jh2_slot_command_opcode(bytes,n);
                    const bool upload=strcmp(uuid->valuestring,JH2_SLOT_UPLOAD_UUID)==0;
                    if(upload){jh2_native_sequence_stop();}
                    if(!upload||!jh2_asset_stream_active()||stop_image_stream_and_wait()){
                        if(op==2904)jh2_ble_catalog_begin_read();
                        delivered=jh2_ble_raw_write(uuid->valuestring,bytes,n,12000);
                        if(delivered){native_slot_session=next;
                            if(op==2909||(upload&&!next.active))jh2_ble_target_invalidate();
                        }else{native_slot_session.active=false;error="Native GATT write was not acknowledged";}
                    }else error="Previous image stream is still stopping";
                }
            }else error="Invalid native packet encoding";
        }
        append_ack(current,delivered?"applied":"failed",
            delivered?"Validated native packet acknowledged by GATT":error,delivered);
    }else if(strcmp(action->valuestring,"nativeSlotWrite")==0){
        cJSON *packets=cJSON_GetObjectItemCaseSensitive(payload,"packets");
        int count=cJSON_IsArray(packets)?cJSON_GetArraySize(packets):0;
        bool valid=count>=1&&count<=8;
        const char *error="Native slot batch requires 1..8 packets";
        jh2_slot_session next=native_slot_session;
        uint8_t bytes[508];size_t n=0;
        // Validate the entire batch before transmitting its first packet.
        for(int i=0;valid&&i<count;i++){
            cJSON *item=cJSON_GetArrayItem(packets,i);
            valid=cJSON_IsString(item)&&mbedtls_base64_decode(bytes,sizeof(bytes),&n,
                (const unsigned char*)item->valuestring,strlen(item->valuestring))==0;
            if(!valid){error="Invalid native slot packet encoding";break;}
            if(n<9||((unsigned)bytes[5]*256+bytes[6])==((unsigned)bytes[1]*256+bytes[2])){
                valid=false;error="UploadRequest must be acknowledged before file-data batches";break;
            }
            valid=jh2_slot_validate(&next,JH2_SLOT_UPLOAD_UUID,bytes,n,
                (uint32_t)(esp_timer_get_time()/1000),false,0,0,NATIVE_SLOT_READ_ONLY,&error);
        }
        int sent=0;
        for(int i=0;valid&&i<count;i++){
            cJSON *item=cJSON_GetArrayItem(packets,i);
            if(mbedtls_base64_decode(bytes,sizeof(bytes),&n,(const unsigned char*)item->valuestring,
               strlen(item->valuestring))!=0||!jh2_ble_raw_write(JH2_SLOT_UPLOAD_UUID,bytes,n,12000)){
                valid=false;error="Native slot batch GATT write failed; do not replay the batch";break;
            }
            ++sent;vTaskDelay(pdMS_TO_TICKS(25));
        }
        if(valid){native_slot_session=next;if(!next.active)jh2_ble_target_invalidate();}
        else if(sent)native_slot_session.active=false;
        char message[160];
        if(valid)snprintf(message,sizeof(message),"Native slot batch: %d GATT packets acknowledged",sent);
        else snprintf(message,sizeof(message),"%s (%d packets transmitted)",error?error:"Native slot rejected",sent);
        append_ack(current,valid?"applied":"failed",message,valid);
    }else{
        append_ack(current,"failed","Native migration not yet accepted for display or upload commands",false);
    }
    last_command=current;
}
static void initial_boot_id(void){
    uint64_t n=((uint64_t)esp_random()<<32)|esp_random();
    snprintf(boot_id,sizeof(boot_id),"%016llx",(unsigned long long)n);
}
static cJSON *sync_document(void){
    cJSON *body=cJSON_CreateObject();
    if(!body)return NULL;
    cJSON_AddStringToObject(body,"bridgeId",bridge_id);
    cJSON_AddStringToObject(body,"bootId",boot_id);
    if(++ws_report_id==0)++ws_report_id;
    cJSON_AddStringToObject(body,"type","state");
    cJSON_AddNumberToObject(body,"reportId",ws_report_id);
    cJSON *status=cJSON_AddObjectToObject(body,"status");
    cJSON_AddStringToObject(status,"firmware",NATIVE_FW_VERSION);
    cJSON_AddNumberToObject(status,"syncLatencyMs",sync_latency_ms);
    cJSON_AddStringToObject(status,"commandTransport",ws_live()?"websocket":"https");
    cJSON_AddNumberToObject(status,"websocketFallbacks",ws_fallbacks);
    cJSON_AddNumberToObject(status,"bridgeStackFreeBytes",uxTaskGetStackHighWaterMark(NULL));
    radio_status(status);
    coex_status(status);
    cJSON_AddNumberToObject(status,"uptimeSeconds",(double)(esp_timer_get_time()/1000000));
    // Live reset diagnostics let Oracle distinguish a Nano reboot from
    // an ordinary Bluetooth connection cycle; no credentials included.
    jh2_runtime_boot_diagnostics(status);
    cJSON_AddBoolToObject(status,"autoUpdate",jh2_bridge_auto_update_enabled());
    // Always forward OTA state through existing Nano->Oracle sync, so OTA
    // failures can be diagnosed remotely without opening the local web UI.
    cJSON *firmware_status=cJSON_AddObjectToObject(status,"signedOta");
    jh2_ota_status(firmware_status);
    jh2_bridge_ota_discovery_status(firmware_status);
    #if CONFIG_JH2_NATIVE_READONLY_ACCEPTANCE
    cJSON_AddBoolToObject(status,"nativeReadOnlyAcceptance",true);
#else
    cJSON_AddBoolToObject(status,"nativeReadOnlyAcceptance",false);
#endif
    cJSON_AddBoolToObject(status,"relayStreaming",jh2_asset_stream_active());
    cJSON_AddStringToObject(status,"assetStorage","nano-local");
    cJSON_AddNumberToObject(status,"nanoAnimationSpeedPercent",jh2_asset_stream_get_speed());
    jh2_asset_diagnostics(status);
    jh2_tuning_status(status);
    cJSON *curtain=cJSON_AddObjectToObject(status,"curtain");
    jh2_ble_status(curtain);
    cJSON *external=cJSON_AddObjectToObject(status,"eufyLocalBle");
    cJSON_AddBoolToObject(external,"supported",false);
    cJSON_AddBoolToObject(curtain,"sequenceRunning",jh2_native_sequence_running());
    // Forward the Nano's own read-only power + playback decoder result to
    // Oracle alongside native GATT notices, so the APK can compare both.
    // This is passive; no new GATT request, lighting control or BLE reset.
    jh2_ble_playback_status(status);
    cJSON *notifications=cJSON_AddArrayToObject(body,"notifications");
    (void)jh2_ble_collect_notices(notifications,committed_notice_cursor);
    cJSON *batch=cJSON_AddArrayToObject(body,"acks");
    xSemaphoreTake(ack_lock,portMAX_DELAY);
    for(size_t i=0;i<ack_count;i++){
        cJSON *row=cJSON_Parse(acks[i].json);
        // A transmitted ACK batch must be a contiguous prefix of the queue.
        if(!row)break;
        if(!cJSON_AddItemToArray(batch,row)){cJSON_Delete(row);break;}
    }
    xSemaphoreGive(ack_lock);
    return body;
}
static void clear_sent_ack_batch(size_t sent){
    xSemaphoreTake(ack_lock,portMAX_DELAY);
    if(sent>ack_count)sent=ack_count;
    for(size_t i=0;i<sent;i++)free(acks[i].json);
    for(size_t i=sent;i<ack_count;i++)acks[i-sent]=acks[i];
    ack_count-=sent;
    xSemaphoreGive(ack_lock);
}
static void oracle_task(void *ctx){
    (void)ctx;
    if(!load_saved_settings() || !wifi_setup()){
        bridge_start_requested=false;
        ESP_LOGE(TAG,"Native bridge disabled; saved production settings unchanged");
        vTaskDelete(NULL);return;
    }
    initial_boot_id();
    bridge_active=true;
    uint32_t retry_ms=1000;
    int64_t next_auto_ota_check_us=esp_timer_get_time()+45000000LL;
    while(true){
        if(!(xEventGroupWaitBits(wifi_group,WIFI_READY,pdFALSE,pdTRUE,pdMS_TO_TICKS(12000))&WIFI_READY)){
            vTaskDelay(pdMS_TO_TICKS(1200));continue;
        }
        // A firmware download owns the network-memory budget just as asset preparation does.
        if(jh2_asset_preparing()||jh2_ota_download_active()){vTaskDelay(pdMS_TO_TICKS(100));continue;}
        esp_http_client_handle_t returned=jh2_asset_take_http();
        if(returned){
            if(sync_http)esp_http_client_cleanup(sync_http);
            sync_http=returned;
        }
        cJSON *body=sync_document();
        if(!body){vTaskDelay(pdMS_TO_TICKS(1500));continue;}
        int sent=cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(body,"acks"));
        cJSON *sent_notices=cJSON_GetObjectItemCaseSensitive(body,"notifications");
        uint32_t final_notice=committed_notice_cursor;
        if(cJSON_IsArray(sent_notices)){
            int count=cJSON_GetArraySize(sent_notices);
            if(count>0){
                cJSON *last=cJSON_GetArrayItem(sent_notices,count-1);
                cJSON *notice_id=cJSON_GetObjectItemCaseSensitive(last,"id");
                if(cJSON_IsNumber(notice_id))final_notice=(uint32_t)notice_id->valuedouble;
            }
        }
        bool restart_ack_included=false;
        if(restart_after_ack){
            cJSON *row=NULL;
            cJSON_ArrayForEach(row,cJSON_GetObjectItemCaseSensitive(body,"acks")){
                cJSON *id=cJSON_GetObjectItemCaseSensitive(row,"id");
                if(cJSON_IsNumber(id) && (uint64_t)id->valuedouble==restart_after_ack){
                    restart_ack_included=true;break;
                }
            }
        }
        // Typical sync documents exceed cJSON's default 256-byte initial buffer.
        char *data=cJSON_PrintBuffered(body,4096,0);
        cJSON_Delete(body);
        uint64_t before_revision=jh2_endpoint_revision();
        cJSON *reply=data?https_json("/api/curtain-bridge/sync",data):NULL;
        free(data);
        if(before_revision!=jh2_endpoint_revision()){
            cJSON_Delete(reply);reply=NULL;
        }
        if(!reply){
            oracle_link_verified=false;
            oracle_link_status="Server sync failed; queued acknowledgments are retained for retry.";
            vTaskDelay(pdMS_TO_TICKS(retry_ms));
            if(retry_ms<8000)retry_ms*=2;
            continue;
        }
        retry_ms=1000;
        oracle_link_verified=true;
        oracle_link_status="Authenticated Nano-to-server sync confirmed.";
        const cJSON *rotation=cJSON_GetObjectItemCaseSensitive(reply,"credential");
        if(cJSON_IsObject(rotation)&&accept_rotated_credentials(rotation)&&ws_client)ws_close(false);
        (void)jh2_tuning_apply(cJSON_GetObjectItemCaseSensitive(reply,"nanoTuning"));
        clear_sent_ack_batch((size_t)sent);
        committed_notice_cursor=final_notice;
        jh2_ble_mark_delivered(final_notice);
        if(restart_ack_included){
            ESP_LOGW(TAG,"Firmware maintenance acknowledged by Oracle");
            vTaskDelay(pdMS_TO_TICKS(300));
            // Signed update queue already selected factory. An explicit
            // nanoEnterRecovery action must select factory NOW.
            if(jh2_web_recovery_requested()){
                jh2_enter_local_recovery();
            }
            esp_restart();
        }
        cJSON *commands=cJSON_GetObjectItemCaseSensitive(reply,"commands");
        if(cJSON_IsArray(commands)){
            cJSON *row=NULL;
            cJSON_ArrayForEach(row,commands){
                handle_command(row,cJSON_GetObjectItemCaseSensitive(reply,"assets"));
                break; // Preserve sequential ACK and Oracle ordering
            }
        }
        const bool idle_commands=!cJSON_IsArray(commands)||cJSON_GetArraySize(commands)==0;
        cJSON_Delete(reply);
        // Periodic production OTA; never writes runtime in-place and never
        // interrupts an active animation, sequence, or pending command.
        const int64_t now_us=esp_timer_get_time();
        // Avoid periodic TLS teardown/reconnect during an active light show.
        // Explicit Check still works with the independent memory guard above.
        const bool manual_check=ota_check_requested();
        const bool quiet_for_ota=!jh2_asset_stream_active()&&!jh2_native_sequence_running();
        if(restart_after_ack==0&&!jh2_asset_preparing()&&!jh2_ota_download_active()&&
           (manual_check||(firmware_auto_update&&idle_commands&&quiet_for_ota&&now_us>=next_auto_ota_check_us))){
            next_auto_ota_check_us=now_us+1800000000LL;
            discover_signed_ota(manual_check);
        }
        static int64_t next_stage_attempt_us=0;
        if(discovered_manifest&&(firmware_auto_update||manual_stage_requested)&&
           idle_commands&&ack_count==0&&restart_after_ack==0&&
           !jh2_asset_stream_active()&&!jh2_native_sequence_running()&&
           !jh2_ota_download_active()&&!jh2_ota_staged_ready()&&now_us>=next_stage_attempt_us){
            next_stage_attempt_us=now_us+60000000LL;
            // Release command TLS before the downloader creates its own connection.
            ws_close(false);
            if(sync_http){esp_http_client_cleanup(sync_http);sync_http=NULL;connected_url[0]=0;}
            free(response.data);response=(http_output){0};
            char active[MAX_ENDPOINT]={0},err[170]={0};effective_endpoint(active);
            if(esp_get_free_heap_size()>=105000 &&
               heap_caps_get_largest_free_block(MALLOC_CAP_8BIT)>=32768 &&
               jh2_ota_stage_signed_via_oracle(discovered_manifest,NATIVE_FW_VERSION,active,bridge_token,err,sizeof(err)))
                manual_stage_requested=false;
        }
        // Only automatically activate an image AFTER HTTPS download, ECDSA
        // signature, SHA-256 and ESP-IDF image validation all succeeded.
        if(firmware_auto_update&&idle_commands&&ack_count==0&&restart_after_ack==0&&
           !jh2_asset_stream_active()&&!jh2_native_sequence_running()&&
           now_us>=300000000LL && jh2_ota_staged_ready()){
            char install_error[140]={0};
            if(jh2_ota_install_staged(install_error,sizeof(install_error))){
                ESP_LOGW(TAG,"Signed A/B update selected; rebooting into rollback-protected candidate");
                vTaskDelay(pdMS_TO_TICKS(1200));esp_restart();
            }else ESP_LOGW(TAG,"Automatic OTA activation refused: %s",install_error);
        }
        // If Oracle delivered a command, return its BLE ACK promptly and
        // request the next queued action without the former 1.1 s idle wait.
        // Idle connections retain the proven conservative polling cadence.
        if(!ws_live())vTaskDelay(pdMS_TO_TICKS(idle_commands?1100:150));
        else if(idle_commands){
            // Push delivery wakes the task immediately; execute in the same
            // ordered bridge task, then return its existing ACK in a report.
            for(int i=0;i<40&&ws_live();i++){
                xSemaphoreTake(ack_lock,portMAX_DELAY);
                bool pending=ack_count>0;xSemaphoreGive(ack_lock);
                if(pending)break;
                char *p=NULL;
                if(xQueueReceive(ws_inbox,&p,pdMS_TO_TICKS(100))==pdTRUE){
                    cJSON *push=cJSON_Parse(p);free(p);
                    cJSON *rows=cJSON_GetObjectItemCaseSensitive(push,"commands");
                    if(!cJSON_GetObjectItemCaseSensitive(push,"reportId")&&cJSON_GetArraySize(rows)>0){
                        handle_command(cJSON_GetArrayItem(rows,0),cJSON_GetObjectItemCaseSensitive(push,"assets"));
                        cJSON_Delete(push);break;
                    }
                    cJSON_Delete(push);
                }
            }
        }
    }
}
void jh2_bridge_start(void){
    if(bridge_active||bridge_start_requested)return;
    bridge_start_requested=true;
    jh2_load_auto_ota();
    if(!ack_lock)ack_lock=xSemaphoreCreateMutex();
    if(!ack_lock){bridge_start_requested=false;return;}
    if(xTaskCreate(oracle_task,"jh2-idf-oracle",12288,NULL,4,NULL)!=pdPASS){
        bridge_start_requested=false;
        ESP_LOGE(TAG,"Unable to start native Oracle task");
    }
}
bool jh2_bridge_ready(void){return bridge_active;}

// Connect Automatically uses the private device bridge token already saved
// on the Nano. A failed credential cannot create a new pairing on the open AP.
static void oracle_link_task(void *ctx){
    (void)ctx;
    bool success=false;
    EventGroupHandle_t group=jh2_web_wifi_group();
    if(!group || !(xEventGroupGetBits(group)&WIFI_READY)){
        oracle_link_status="Connect to home Wi-Fi first; setup AP remains available.";
    }else if(!load_saved_settings()){
        oracle_link_status="No valid bridge token saved. Use the signed-in Oracle pairing page.";
    }else{
        oracle_link_status="Starting authenticated sync against the signed Oracle endpoint...";
        jh2_bridge_start();
        success=bridge_active||bridge_start_requested;
        if(!success)
            oracle_link_status="Oracle sync task could not start; check Nano status.";
    }
    if(!success)oracle_link_verified=false;
    oracle_link_busy=false;
    vTaskDelete(NULL);
}
bool jh2_bridge_autolink_request(void){
    if(oracle_link_busy)return false;
    oracle_link_busy=true;
    oracle_link_status="Preparing encrypted Oracle verification...";
    if(xTaskCreate(oracle_link_task,"jh2-oracle-link",10240,NULL,3,NULL)!=pdPASS){
        oracle_link_busy=false;
        oracle_link_status="Cannot allocate Oracle link task. Wi-Fi remains available.";
        return false;
    }
    return true;
}
const char *jh2_bridge_autolink_status(void){return oracle_link_status;}
bool jh2_bridge_autolink_verified(void){return oracle_link_verified;}
