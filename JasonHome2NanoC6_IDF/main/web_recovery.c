/*
 * Jason Home 2 native recovery web and Wi-Fi provisioning.
 * Web UI is intentionally separate from Oracle/BLE tasks; even if the
 * transport fails the user can update from the original factory updater.
 * ONLY private LAN or the Jason-Home-2-Setup AP may initiate changes.
 * No direct in-place runtime flashing, no hidden auto updates.
 */
#include "web_recovery.h"
#include "oracle_endpoint.h"
#include "oracle_endpoint_parse.h"
#include "native_recovery.h"
#include "signed_ota.h"
#include "asset_stream.h"
#include "bridge.h"
#include "native_ble.h"
#include "native_commands.h"
#include "native_sequence.h"
#include "nvs.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_wifi.h"
#include "esp_netif.h"
#include "esp_event.h"
#include "esp_http_server.h"
#include "esp_littlefs.h"
#include "esp_partition.h"
#include "mbedtls/sha256.h"
#include "mdns.h"
#include "lwip/sockets.h"
#include "lwip/apps/sntp.h"
#include "cJSON.h"
#include "freertos/task.h"
#include "stack_watermark.h"
#include "freertos/semphr.h"
#include "freertos/event_groups.h"
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#define WEB_WIFI_READY BIT0
static const char *TAG="JH2_WEB_RECOVERY";
static EventGroupHandle_t net_event=NULL;
static esp_netif_t *sta_netif=NULL,*ap_netif=NULL;
static bool creds_ready=false,fs_ready=false,ap_enabled=false;
static volatile bool recovery_request=false;
static httpd_handle_t web_server=NULL;
static char saved_ssid[33]={0},saved_pass[65]={0};
static char saved_oracle_endpoint[176]={0};
static int64_t wifi_down_since=0;
static volatile uint32_t wifi_retry_attempts=0;
static volatile uint32_t wifi_disconnect_reason=0;
// AP association diagnostics, independent of the home Wi-Fi station.
static volatile uint32_t ap_client_count=0;
static volatile uint32_t ap_join_events=0;
static volatile uint32_t ap_leave_events=0;
static volatile uint32_t ap_last_leave_reason=0;
static volatile bool ap_broadcasting=false;
static volatile bool setup_ap_shutdown_requested=false;
static volatile int64_t sta_ip_since_us=0;
static bool sntp_started=false,mdns_started=false;

static const char *HOME_HTML=
"<!doctype html><html lang=\"en\"><head><meta charset=\"utf-8\"><meta name=\"viewport\" content=\"width=device-width,initial-scale=1\"><title>Jason Home 2 Nano</title><style>\n"
"*{box-sizing:border-box}body{font:15px system-ui,sans-serif;background:#101820;color:#fff;margin:0 auto;padding:18px;max-width:570px}header{display:flex;align-items:center;gap:12px;margin-bottom:20px}h1{font-size:23px;margin:0}h2{font-size:14px;color:#67dcd0;letter-spacing:.08em;margin:0 0 14px}p{margin:8px 0}.muted,small{color:#98aab9}section{background:#1c2934;border-radius:13px;padding:16px;margin:14px 0}label{display:block;margin:8px 0}.row{display:flex;justify-content:space-between;gap:8px;align-items:center;margin:11px 0}.good{color:#70dca1}.bad{color:#efbd7c}.pill{margin-left:auto;padding:6px 10px;background:#245344;border-radius:20px;color:#b0f4d2;font-size:12px}.grid{display:grid;grid-template-columns:1fr 1fr;gap:8px}button,.btn{font:inherit;color:#b6e5e0;border:1px solid #526773;border-radius:8px;background:transparent;padding:11px;text-align:center;display:block;width:100%;text-decoration:none;cursor:pointer}.primary{background:#16796e;color:#fff;border:0;font-weight:650}.warn{color:#efbd7c;border-color:#805c36}button:disabled{opacity:.4;cursor:default}input:not([type=checkbox]),select{font:inherit;width:100%;padding:10px;background:#101820;border:1px solid #526773;border-radius:7px;color:white;margin:5px 0}input[type=checkbox]{accent-color:#218e70;width:20px;height:20px}hr{border:0;border-top:1px solid #344653;margin:14px 0}.metric{font-size:27px;font-weight:650;margin:3px 0}.wide{grid-column:1/-1}details{margin:10px 0}summary{cursor:pointer;color:#b6e5e0}#message{white-space:pre-wrap;overflow-wrap:anywhere}footer{text-align:center;color:#98aab9;font-size:12px}\n"
"</style></head><body><header><div style=\"font-size:30px;color:#67dcd0\">&#9638;</div><div><h1>JASON HOME 2</h1><small>Nano C6 &middot; Configuration</small></div><span class=\"pill\" id=\"online\">Checking</span></header>\n"
"<section><h2>CONNECTIONS</h2><div class=\"row\"><span>Wi-Fi</span><b id=\"wifi\">Checking</b></div><div class=\"row\"><span>JH2 &middot; Contabo</span><b id=\"server\">Checking</b></div><div class=\"row\"><span>SmartDawn curtain</span><b id=\"ble\">Checking</b></div><hr><div class=\"grid\"><button onclick=\"openPanel('wifiSetup')\">Wi-Fi setup</button><button onclick=\"openPanel('serverSetup')\">Server setup</button><button class=\"wide\" onclick=\"act('/api/ble/reconnect-last')\">Reconnect Bluetooth</button></div>\n"
"<details id=\"wifiSetup\"><summary>Wi-Fi configuration</summary><p class=\"muted\" id=\"network\"></p><form method=\"POST\" action=\"/setup\"><label>Home Wi-Fi name<input name=\"ssid\" maxlength=\"32\" required></label><label>Password<input name=\"password\" type=\"password\" maxlength=\"63\" autocomplete=\"new-password\"></label><input type=\"hidden\" name=\"oracleEndpoint\" value=\"\"><input type=\"hidden\" name=\"oracleBridgeId\" value=\"\"><input type=\"hidden\" name=\"oracleBridgeToken\" value=\"\"><button class=\"primary\">Save Wi-Fi &amp; restart</button></form></details>\n"
"<details id=\"serverSetup\"><summary>Server configuration</summary><button onclick=\"act('/api/server/autolink')\">Connect automatically</button><form method=\"POST\" action=\"/settings/server\"><input type=\"hidden\" name=\"ssid\" value=\"\"><input type=\"hidden\" name=\"password\" value=\"\"><label>JH2 HTTPS base URL<input name=\"oracleEndpoint\" maxlength=\"175\" placeholder=\"https://server/jason-home-2\"></label><label>Bridge ID<input name=\"oracleBridgeId\" maxlength=\"63\"></label><label>Bridge token<input type=\"password\" name=\"oracleBridgeToken\" maxlength=\"64\" autocomplete=\"off\"></label><small>Blank fields retain existing settings. Saved secrets are never displayed.</small><button class=\"primary\">Save server &amp; restart</button></form></details>\n"
"<details id=\"btSetup\"><summary>Bluetooth setup</summary><button onclick=\"act('/api/ble/scan')\">Scan for controllers</button><label>Select controller<select id=\"controllers\"><option value=\"\">No devices reported</option></select></label><button onclick=\"selectController()\">Connect selected controller</button></details></section>\n"
"<section><h2>SYSTEM HEALTH</h2><div class=\"grid\"><div><small>Free RAM</small><div class=\"metric\" id=\"free\">--</div></div><div><small>Minimum RAM</small><div class=\"metric\" id=\"minimum\">--</div></div></div><hr><div class=\"row\"><span class=\"muted\">Crash resets</span><b id=\"crashes\">--</b></div><div class=\"row\"><span class=\"muted\">System warnings</span><b id=\"warnings\">Checking</b></div><div class=\"row\"><span class=\"muted\">Uptime</span><span id=\"uptime\">--</span></div><div class=\"row\"><span class=\"muted\">Animation cache available</span><span id=\"cache\">--</span></div></section>\n"
"<section><h2>FIRMWARE</h2><div class=\"row\"><span>Installed version</span><b id=\"version\">--</b></div><label class=\"row\"><span class=\"muted\">Automatic updates</span><input type=\"checkbox\" id=\"auto\" onchange=\"setAuto()\"></label><div class=\"row\"><span class=\"muted\">Check interval</span><span>30 minutes (when idle)</span></div><button class=\"primary\" id=\"check\" onclick=\"checkUpdate()\">Check for firmware update</button><p class=\"muted\" id=\"ota\">Checking status...</p><button id=\"install\" disabled onclick=\"installUpdate()\">Install verified update</button></section>\n"
"<section><h2>MAINTENANCE</h2><button onclick=\"if(confirm('Reboot Nano? Settings are retained.'))act('/api/nano/reboot')\">Reboot Nano</button><p></p><button class=\"warn\" onclick=\"if(confirm('Enter independent factory recovery? The Nano will reboot.'))act('/firmware/recovery')\">Firmware recovery</button><p id=\"message\" role=\"status\" class=\"muted\"></p></section><a class=\"btn primary\" id=\"home\" href=\"/\">Open Jason Home 2 &#8599;</a><footer><p>Local configuration &middot; Curtain bridge</p></footer>\n"
"<script>\n"
"const $=id=>document.getElementById(id);const show=(id,v)=>{$(id).textContent=v};const fmt=n=>typeof n==='number'?(n/1024).toFixed(1)+' KiB':'--';let busy=false,stageBusy=false;\n"
"function state(id,ok){show(id,ok?'Connected':'Disconnected');$(id).className=ok?'good':'bad'}\n"
"function openPanel(id){$(id).open=true;$(id).scrollIntoView({block:'nearest'})}\n"
"async function request(path,method='GET',body){const r=await fetch(path,{method,cache:'no-store',headers:body?{'Content-Type':'application/x-www-form-urlencoded'}:{},body});const d=await r.json();if(!r.ok||d.ok===false)throw Error(d.message||'Request failed');return d}\n"
"async function act(path,body){try{let d=await request(path,'POST',body);show('message',d.message||'Request accepted');return d}catch(e){show('message',e.message)}}\n"
"async function refresh(){if(busy||document.hidden)return;busy=true;try{let d=await request('/api/status'),c=d.curtain||{};show('online','Online');state('wifi',d.wifi);state('server',d.serverConnected);state('ble',c.connected);show('network',(d.homeWifiSSID||'Not configured')+' '+(d.homeIp||''));show('version',(d.version||'').split('-')[0]);show('free',fmt(d.freeHeapBytes));show('minimum',fmt(d.minimumFreeHeapBytes));show('crashes',(typeof d.consecutiveCrashResets==='number'?d.consecutiveCrashResets:'--'));let warn=[];if(!d.serverConnected)warn.push('Server disconnected');if(!c.connected)warn.push('Bluetooth disconnected');if(d.minimumFreeHeapBytes<8192||d.freeHeapBytes<40000)warn.push('Low RAM');if(d.consecutiveCrashResets>0)warn.push('Crash reset');show('warnings',warn.join('; ')||'None');$('warnings').className=warn.length?'bad':'good';show('uptime',Math.floor((d.runtimeUptimeSeconds||0)/60)+' min');show('cache',fmt(c.nanoLocalCacheAvailableBytes));if(document.activeElement!==$('auto'))$('auto').checked=!!d.signedAutoUpdate;if(d.serverWebUrl&&d.serverWebUrl.startsWith('https://'))$('home').href=d.serverWebUrl;let list=$('controllers');if(document.activeElement!==list&&$('btSetup').open){let old=list.value;list.replaceChildren(new Option('Choose controller',''));for(let x of c.nativeDiscoveredDevices||[])list.add(new Option((x.name||'Controller')+' '+x.mac,x.mac));if([...list.options].some(o=>o.value===old))list.value=old;}}catch(e){show('online','Offline')}finally{busy=false}}\n"
"async function stage(){if(stageBusy||document.hidden)return;stageBusy=true;try{let d=await request('/api/firmware/stage');$('install').disabled=d.installReady!==true;$('check').disabled=!!d.checking||d.state==='downloading';show('ota',d.installReady?'Verified update ready to install':d.checking?'Checking signed firmware...':d.state==='downloading'?'Downloading '+(d.downloadedBytes||0)+' bytes':d.message||d.checkMessage||d.state||'No update available')}catch(e){show('ota','Firmware status unavailable')}finally{stageBusy=false}}\n"
"async function checkUpdate(){try{await request('/api/firmware/check');show('ota','Checking signed firmware...');$('check').disabled=true}catch(e){show('ota',e.message)}stage()}\n"
"async function installUpdate(){if(confirm('Install signed firmware and reboot Nano?'))await act('/api/firmware/install')}\n"
"async function setAuto(){await act('/api/firmware/auto','enabled='+($('auto').checked?'1':'0'));refresh()}\n"
"function selectController(){let mac=$('controllers').value;if(mac)act('/api/ble/select','mac='+encodeURIComponent(mac))}\n"
"refresh();stage();setInterval(refresh,5000);setInterval(stage,3000);\n"
"</script></body></html>\n";

// User-requested local-controller access policy: no client IP, subnet,
// LAN-origin, or host restrictions. The setup AP is intentionally open.
// NOTE: keep this controller's port 80 off public WAN port forwards.
static bool local_only(httpd_req_t *r){
    (void)r;
    return true;
}
static esp_err_t send_json(httpd_req_t *r,cJSON *o){
    if(!o)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");
    char *p=cJSON_PrintUnformatted(o);cJSON_Delete(o);
    if(!p)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"No memory");
    httpd_resp_set_type(r,"application/json");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    esp_err_t e=httpd_resp_send(r,p,HTTPD_RESP_USE_STRLEN);
    free(p);return e;
}
static esp_err_t denied(httpd_req_t *r){
    return httpd_resp_send_err(r,HTTPD_403_FORBIDDEN,"Only private LAN or Setup Wi-Fi may manage the Nano");
}
static esp_err_t health_get(httpd_req_t *r){
    cJSON *o=cJSON_CreateObject();
    cJSON_AddBoolToObject(o,"ok",true);
    cJSON_AddStringToObject(o,"version","2.0.39-native-contabo-curtain");
    jh2_stack_report(o);
    cJSON_AddBoolToObject(o,"webRecoveryAvailable",true);
    jh2_runtime_boot_diagnostics(o);
    return send_json(r,o);
}
static esp_err_t status_get(httpd_req_t *r){
    if(!local_only(r))return denied(r);
    jh2_stack_mark(JH2_STACK_HTTP);
    cJSON *o=cJSON_CreateObject();
    cJSON_AddBoolToObject(o,"ok",true);
    cJSON_AddStringToObject(o,"version","2.0.39-native-contabo-curtain");
    cJSON_AddBoolToObject(o,"webRecoveryAvailable",true);
    jh2_runtime_boot_diagnostics(o);
    cJSON_AddBoolToObject(o,"oracleConfigured",creds_ready);
    // The endpoint is a public web URL; the private API/bridge tokens never leave the Nano.
    char discovered_endpoint[176]={0};
    cJSON_AddStringToObject(o,"oracleWebUrl",jh2_endpoint_get(discovered_endpoint,sizeof(discovered_endpoint))?discovered_endpoint:saved_oracle_endpoint);
    cJSON_AddNumberToObject(o,"oracleEndpointRevision",(double)jh2_endpoint_revision());
    cJSON_AddBoolToObject(o,"oracleRunning",jh2_bridge_ready());
    // Preserve legacy JSON names for existing server/firmware compatibility.
    cJSON_AddStringToObject(o,"serverWebUrl",discovered_endpoint[0]?discovered_endpoint:saved_oracle_endpoint);
    cJSON_AddBoolToObject(o,"serverConnected",jh2_bridge_autolink_verified());
    cJSON_AddBoolToObject(o,"storageReady",fs_ready);
    cJSON_AddBoolToObject(o,"setupAP",ap_enabled);
    cJSON_AddBoolToObject(o,"setupApAutoShutdownEnabled",true);
    cJSON_AddBoolToObject(o,"setupApWillResumeOnWifiFailure",true);
    cJSON_AddBoolToObject(o,"setupApBroadcasting",ap_broadcasting);
    cJSON_AddBoolToObject(o,"setupApOnlyMode",saved_ssid[0]==0);
    cJSON_AddNumberToObject(o,"setupApClientCount",ap_client_count);
    cJSON_AddNumberToObject(o,"setupApJoinEvents",ap_join_events);
    cJSON_AddNumberToObject(o,"setupApLeaveEvents",ap_leave_events);
    cJSON_AddNumberToObject(o,"setupApLastLeaveReason",ap_last_leave_reason);
    cJSON_AddStringToObject(o,"setupSSID","JH2-Nano-Fresh");
    cJSON_AddBoolToObject(o,"homeWifiConfigured",saved_ssid[0]!=0);
    cJSON_AddStringToObject(o,"homeWifiSSID",saved_ssid);
    const bool ip_ready=net_event && (xEventGroupGetBits(net_event)&WEB_WIFI_READY);
    cJSON_AddBoolToObject(o,"wifi",ip_ready);
    char assigned_ip[20]="";
    if(ip_ready&&sta_netif){
        esp_netif_ip_info_t info={0};
        if(esp_netif_get_ip_info(sta_netif,&info)==ESP_OK)
            snprintf(assigned_ip,sizeof(assigned_ip),IPSTR,IP2STR(&info.ip));
    }
    cJSON_AddStringToObject(o,"homeIp",assigned_ip);
    char local_url[48]="";
    if(assigned_ip[0])
        snprintf(local_url,sizeof(local_url),"http://%s/",assigned_ip);
    cJSON_AddStringToObject(o,"localWebUrl",local_url);
    cJSON_AddNumberToObject(o,"homeWifiRetryAttempts",wifi_retry_attempts);
    cJSON_AddNumberToObject(o,"lastWifiDisconnectReason",wifi_disconnect_reason);
    const double disconnected_seconds=ip_ready||wifi_down_since<=0?0:
        (double)(esp_timer_get_time()-wifi_down_since)/1000000.0;
    cJSON_AddNumberToObject(o,"homeWifiDisconnectedSeconds",disconnected_seconds);
    cJSON_AddBoolToObject(o,"signedAutoUpdate",jh2_bridge_auto_update_enabled());
    cJSON *curtain=cJSON_AddObjectToObject(o,"curtain");
    jh2_ble_status(curtain);
    jh2_ble_playback_status(o);
    return send_json(r,o);
}
// On-device manual BLE controls. Restrict target playback to a controller-
// reported slot matching 83928; never accept arbitrary CID or an unverified slot.
static bool form_value(const char *form,const char *field,char *out,size_t cap);
static esp_err_t ble_control_post(httpd_req_t *r){
    if(!local_only(r))return denied(r);
    cJSON *o=cJSON_CreateObject();if(!o)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Memory");
    bool ok=false;const char *message="Unknown command";
    if(strcmp(r->uri,"/api/ble/connect")==0 ||
       strcmp(r->uri,"/api/ble/reconnect-last")==0){
        ok=jh2_ble_reconnect_last();
        message=ok?"Reconnecting last saved Bluetooth device":"No saved device, or Bluetooth not ready; run Full Scan";
    }else if(strcmp(r->uri,"/api/ble/scan")==0){
        ok=jh2_ble_full_scan();
        message=ok?"Full 15-second Bluetooth scan started; choose a device":"BLE unavailable; connect home Wi-Fi first";
    }else if(strcmp(r->uri,"/api/ble/disconnect")==0){
        ok=jh2_ble_disconnect();message=ok?"BLE disconnected; scanning paused":"Disconnect request failed";
    }else if(strcmp(r->uri,"/api/bridge/resume")==0){
        if(!jh2_bridge_ready())jh2_bridge_start();
        ok=jh2_bridge_ready();message=ok?"Server receiver active; commands arrive by sync":"Server receiver unavailable; review saved key";
    }else if(strcmp(r->uri,"/api/ble/select")==0){
        if(r->content_len<=0 || r->content_len>100){cJSON_Delete(o);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid request body");}
        char form[101]={0};int used=0;
        while(used<r->content_len){
            int n=httpd_req_recv(r,form+used,r->content_len-used);
            if(n<=0){cJSON_Delete(o);return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Body unavailable");}
            used+=n;
        }
        char mac[18]={0};
        ok=form_value(form,"mac",mac,sizeof(mac))&&jh2_ble_select_target(mac);
        message=ok?"Controller selected; reconnecting and retaining MAC":"MAC not found in BLE scan";
    }
    cJSON_AddBoolToObject(o,"ok",ok);
    cJSON_AddStringToObject(o,"message",message);
    return send_json(r,o);
}

// Exact user-selected public launch route. Match the HTTP Host name rather
// than getsockname(): routers can NAT/proxy the connection to any Nano IP.
// A redirect is read-only, safe even if the browser appears external to the
// Nano's private-LAN authorization check. Do not require Wi-Fi credentials,
// Oracle pairing, BLE connection or active bridge availability.
static bool is_jason_public_launch(httpd_req_t *r){
    if(strcmp(r->uri,"/")!=0)return false;
    char host[128]={0};
    if(httpd_req_get_hdr_value_str(r,"Host",host,sizeof(host))!=ESP_OK)return false;
    // Accept the DDNS hostname with an optional HTTP :port; never compare
    // suffixes which could match an attacker's lookalike hostname.
    char *port=strchr(host,':');
    if(port)*port=0;
    return strcasecmp(host,"craumer.tplinkdns.com")==0;
}
// Preserve the standalone, OPEN factory AP's root landing page. Every
// explicit Nano diagnostics/setup/recovery URL is served locally.
static bool home_lan_request(httpd_req_t *r){
    char host[128]={0};
    if(httpd_req_get_hdr_value_str(r,"Host",host,sizeof(host))==ESP_OK&&host[0]){
        if(strncmp(host,"192.168.4.1",11)==0 &&
            (host[11]==0 || host[11]==':'))return false;
        return saved_ssid[0]!=0;
    }
    struct sockaddr_storage local={0};
    socklen_t len=sizeof(local);
    if(getsockname(httpd_req_to_sockfd(r),(struct sockaddr *)&local,&len)==0 &&
       local.ss_family==AF_INET){
        const uint32_t ip=ntohl(((const struct sockaddr_in *)&local)->sin_addr.s_addr);
        if(ip==0xc0a80401UL)return false;
    }
    return saved_ssid[0]!=0;
}
static esp_err_t launch_oracle(httpd_req_t *r){
    char endpoint[JH2_ENDPOINT_CAP+2]={0};
    if(!jh2_endpoint_get(endpoint,sizeof(endpoint)-1)){
        httpd_resp_set_status(r,"503 Service Unavailable");
        httpd_resp_set_hdr(r,"Cache-Control","no-store");
        httpd_resp_set_hdr(r,"Retry-After","10");
        httpd_resp_set_type(r,"text/html; charset=utf-8");
        return httpd_resp_sendstr(r,"<!doctype html><meta http-equiv='refresh' content='10'><title>Jason Home 2</title><p>Discovering the current secure Jason Home 2 address. Retrying in 10 seconds.</p>");
    }
    strcat(endpoint,"/");
    httpd_resp_set_status(r,"302 Found");
    httpd_resp_set_hdr(r,"Location",endpoint);
    httpd_resp_set_hdr(r,"Cache-Control","no-store, no-cache, must-revalidate");
    httpd_resp_set_hdr(r,"Pragma","no-cache");
    return httpd_resp_send(r,NULL,0);
}
static esp_err_t html_get(httpd_req_t *r){
    // DDNS launch runs before any local-only authorization or setup-status
    // check. An HTTPS-hosted Jason Home interface should be shown even when
    // the Nano's NVS Wi-Fi profile has not loaded.
    if(is_jason_public_launch(r))return launch_oracle(r);
    if(!local_only(r))return denied(r);
    if(strcmp(r->uri,"/")==0 && home_lan_request(r))
        return launch_oracle(r);
    const char *page=HOME_HTML;
    httpd_resp_set_type(r,"text/html; charset=utf-8");
    httpd_resp_set_hdr(r,"Cache-Control","no-store");
    return httpd_resp_send(r,page,HTTPD_RESP_USE_STRLEN);
}
static bool unescape(const char *start,size_t n,char *out,size_t cap){
    size_t w=0;
    for(size_t i=0;i<n;i++){
        unsigned char c=(unsigned char)start[i];
        if(c=='+')c=' ';
        else if(c=='%'){
            if(i+2>=n||!isxdigit((unsigned char)start[i+1])||!isxdigit((unsigned char)start[i+2]))return false;
            char h[3]={start[i+1],start[i+2],0};
            c=(unsigned char)strtoul(h,NULL,16);i+=2;
        }
        if(!c||c<32||w+1>=cap)return false;
        out[w++]=(char)c;
    }
    out[w]=0;return true;
}
static bool form_value(const char *form,const char *field,char *out,size_t cap){
    size_t wanted=strlen(field);
    const char *p=form;
    while(p && *p){
        const char *next=strchr(p,'&');
        size_t n=next?(size_t)(next-p):strlen(p);
        if(n>wanted&&strncmp(p,field,wanted)==0&&p[wanted]=='=')
            return unescape(p+wanted+1,n-wanted-1,out,cap);
        p=next?next+1:NULL;
    }
    return false;
}
static bool valid_https(const char *s){
    if(strncmp(s,"https://",8)!=0||strlen(s)>175)return false;
    for(const char *p=s;*p;p++)if((unsigned char)*p<33||*p=='#'||*p=='?'||*p=='@')return false;
    return true;
}
static bool valid_hex(const char *s){
    if(strlen(s)!=64)return false;
    for(const char *p=s;*p;p++)if(!isxdigit((unsigned char)*p))return false;
    return true;
}
static bool mount_store(void){
    const esp_vfs_littlefs_conf_t c={.base_path="/littlefs",.partition_label="storage",
                                     .format_if_mount_failed=false,.dont_mount=false};
    esp_err_t err=esp_vfs_littlefs_register(&c);
    if(err==ESP_OK||err==ESP_ERR_INVALID_STATE)return true;
    // A brand-new FULL FLASH leaves the new 192KB storage partition erased.
    // Format ONLY if the entire partition is demonstrably blank; never wipe
    // damaged or previously populated settings after a routine OTA update.
    const esp_partition_t *p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,ESP_PARTITION_SUBTYPE_DATA_SPIFFS,"storage");
    if(p&&p->size==0x2f000){
        uint8_t sample[256];bool blank=true;
        for(size_t offset=0;offset<p->size;offset+=sizeof(sample)){
            if(esp_partition_read(p,offset,sample,sizeof(sample))!=ESP_OK){blank=false;break;}
            for(size_t i=0;i<sizeof(sample);i++)if(sample[i]!=0xff){blank=false;break;}
            if(!blank)break;
        }
        if(blank){
            const esp_vfs_littlefs_conf_t first={.base_path="/littlefs",.partition_label="storage",
                .format_if_mount_failed=true,.dont_mount=false};
            ESP_LOGW(TAG,"Formatting ONLY confirmed blank new 188KB LittleFS partition");
            err=esp_vfs_littlefs_register(&first);
            if(err==ESP_OK||err==ESP_ERR_INVALID_STATE)return true;
        }
    }
    ESP_LOGE(TAG,"Existing settings storage unavailable; no automatic format (%s)",esp_err_to_name(err));
    return false;
}
static cJSON *old_config(void){
    FILE *f=fopen("/littlefs/secrets.json","rb");if(!f)return cJSON_CreateObject();
    char buf[2049]={0};
    size_t n=fread(buf,1,sizeof(buf)-1,f);fclose(f);
    if(n==0||n>=sizeof(buf)-1)return cJSON_CreateObject();
    cJSON *o=cJSON_Parse(buf);
    if(!cJSON_IsObject(o)){cJSON_Delete(o);return cJSON_CreateObject();}
    return o;
}
static void setstr(cJSON *o,const char *key,const char *value){
    cJSON_DeleteItemFromObjectCaseSensitive(o,key);
    cJSON_AddStringToObject(o,key,value);
}
static void read_saved(void){
    // Even when LittleFS cannot mount, restore manually saved home Wi-Fi
    // directly from NVS. A damaged filesystem must never disable setup AP.
    cJSON *d=fs_ready?old_config():cJSON_CreateObject();
    if(!d)return;
    const cJSON *v=cJSON_GetObjectItemCaseSensitive(d,"ssid");
    if(cJSON_IsString(v)&&v->valuestring&&strlen(v->valuestring)<=32)
        strcpy(saved_ssid,v->valuestring);
    v=cJSON_GetObjectItemCaseSensitive(d,"wifiPassword");
    if(cJSON_IsString(v)&&v->valuestring&&strlen(v->valuestring)<=64)
        strcpy(saved_pass,v->valuestring);
    const cJSON *e=cJSON_GetObjectItemCaseSensitive(d,"oracleEndpoint");
    const cJSON *t=cJSON_GetObjectItemCaseSensitive(d,"oracleBridgeToken");
    const cJSON *b=cJSON_GetObjectItemCaseSensitive(d,"oracleBridgeId");
    creds_ready=cJSON_IsString(e)&&e->valuestring&&valid_https(e->valuestring) &&
        cJSON_IsString(t)&&t->valuestring&&valid_hex(t->valuestring) &&
        cJSON_IsString(b)&&b->valuestring&&strlen(b->valuestring)>0;
    saved_oracle_endpoint[0]=0;
    if(creds_ready)snprintf(saved_oracle_endpoint,sizeof(saved_oracle_endpoint),"%s",e->valuestring);
    cJSON_Delete(d);
    if(!saved_ssid[0]){
        nvs_handle_t n;
        if(nvs_open("jh2-network",NVS_READONLY,&n)==ESP_OK){
            size_t size=sizeof(saved_ssid);
            if(nvs_get_str(n,"ssid",saved_ssid,&size)!=ESP_OK)saved_ssid[0]=0;
            size=sizeof(saved_pass);
            if(nvs_get_str(n,"password",saved_pass,&size)!=ESP_OK)saved_pass[0]=0;
            nvs_close(n);
        }
    }
    if(!saved_ssid[0]){
        // Preserve the 1.1.79 Wi-Fi-only runtime NVS namespace on upgrade.
        nvs_handle_t legacy=0;
        if(nvs_open("jh2basic",NVS_READONLY,&legacy)==ESP_OK){
            size_t n=sizeof(saved_ssid);
            if(nvs_get_str(legacy,"ssid",saved_ssid,&n)!=ESP_OK)saved_ssid[0]=0;
            n=sizeof(saved_pass);
            if(nvs_get_str(legacy,"password",saved_pass,&n)!=ESP_OK)saved_pass[0]=0;
            nvs_close(legacy);
        }
    }
}
static bool save_config(cJSON *d){
    if(!fs_ready)return false;
    char *json=cJSON_PrintUnformatted(d);if(!json)return false;
    FILE *f=fopen("/littlefs/secrets.json.tmp","wb");
    if(!f){free(json);return false;}
    size_t n=strlen(json),written=fwrite(json,1,n,f);
    int flush_rc=fflush(f);
    int close_rc=fclose(f);
    bool ok=written==n && flush_rc==0 && close_rc==0;
    free(json);
    if(!ok){unlink("/littlefs/secrets.json.tmp");return false;}
    if(rename("/littlefs/secrets.json.tmp","/littlefs/secrets.json")!=0){
        unlink("/littlefs/secrets.json.tmp");return false;
    }
    return true;
}
/*
 * Jason Home 2 2.0.0 personalization marker.
 * The public build ships with a deliberately invalid placeholder; a private
 * finalization step replaces EXACTLY these 64 bytes inside the runtime BIN,
 * then refreshes ESP image integrity metadata.
 * Never place a real bridge token in Git or public CI artifacts.
 * The array is writable so a token supplied during private personalization
 * cannot be optimized away by the compiler.
 */
static char jh2_builtin_oracle_token[65] __attribute__((used)) =
    "JH2V200PRIVATEORACLETOKENREPLACEME______________________________";
static const char jh2_builtin_oracle_bridge_id[] = "c6e361f91c250cbb";

static bool seed_embedded_oracle_if_missing(void){
    if(!fs_ready || !valid_hex(jh2_builtin_oracle_token))return false;
    cJSON *cfg=old_config();
    if(!cfg)return false;
    const cJSON *existing_token=cJSON_GetObjectItemCaseSensitive(cfg,"oracleBridgeToken");
    const cJSON *existing_id=cJSON_GetObjectItemCaseSensitive(cfg,"oracleBridgeId");
    const cJSON *existing_endpoint=cJSON_GetObjectItemCaseSensitive(cfg,"oracleEndpoint");
    // A previously saved complete pairing always wins over the factory
    // fallback; never silently rotate or reset a user's working identity.
    if(cJSON_IsString(existing_token)&&existing_token->valuestring&&
       valid_hex(existing_token->valuestring)&&
       cJSON_IsString(existing_id)&&existing_id->valuestring&&existing_id->valuestring[0]&&
       cJSON_IsString(existing_endpoint)&&existing_endpoint->valuestring&&
       valid_https(existing_endpoint->valuestring)){
        cJSON_Delete(cfg);return true;
    }
    char verified_endpoint[176]={0};
    if(!jh2_endpoint_get(verified_endpoint,sizeof(verified_endpoint))){
        cJSON_Delete(cfg);return false;
    }
    setstr(cfg,"oracleEndpoint",verified_endpoint);
    setstr(cfg,"oracleBridgeId",jh2_builtin_oracle_bridge_id);
    setstr(cfg,"oracleBridgeToken",jh2_builtin_oracle_token);
    const bool ok=save_config(cfg);
    cJSON_Delete(cfg);
    if(ok){ESP_LOGI(TAG,"Embedded Oracle pairing loaded (token redacted)");}
    else{ESP_LOGW(TAG,"Embedded Oracle pairing storage failed");}
    return ok;
}
/*
 * User-specific full-flash credentials live in a separate 4KB provisioning
 * flash sector. Source and public CI carry NO Wi-Fi or Oracle secrets.
 * It is only read on first boot when /littlefs/secrets.json is missing.
 * Routine OTA never overwrites this sector or existing settings.
 * Wire format: 8-byte magic, LE payload bytes, SHA256, UTF-8 JSON.
 */
static bool import_factory_provision(void){
    if(!fs_ready)return false;
    struct stat existing={0};
    if(stat("/littlefs/secrets.json",&existing)==0 && existing.st_size>0)
        return true;
    const esp_partition_t *p=esp_partition_find_first(ESP_PARTITION_TYPE_DATA,0x40,"provision");
    if(!p||p->address!=0x3ff000||p->size!=0x1000){
        ESP_LOGW(TAG,"Factory provisioning partition unavailable");return false;
    }
    uint8_t header[44]={0};
    if(esp_partition_read(p,0,header,sizeof(header))!=ESP_OK ||
       memcmp(header,"JH2CFG01",8)!=0)return false;
    uint32_t bytes=(uint32_t)header[8]|((uint32_t)header[9]<<8)|
                   ((uint32_t)header[10]<<16)|((uint32_t)header[11]<<24);
    if(bytes<64||bytes>0x1000-sizeof(header)-1)return false;
    char *json=calloc((size_t)bytes+1,1);
    if(!json)return false;
    if(esp_partition_read(p,sizeof(header),json,bytes)!=ESP_OK){free(json);return false;}
    uint8_t sha[32]={0};
    if(mbedtls_sha256((const unsigned char *)json,bytes,sha,0)!=0 ||
       memcmp(sha,header+12,32)!=0){free(json);return false;}
    cJSON *cfg=cJSON_Parse(json);free(json);
    if(!cJSON_IsObject(cfg)){cJSON_Delete(cfg);return false;}
    const char *names[]={"ssid","wifiPassword","oracleEndpoint","oracleBridgeId","oracleBridgeToken"};
    const unsigned limits[]={32,63,175,63,64};
    bool ok=true;
    for(unsigned i=0;i<5;i++){
        cJSON *item=cJSON_GetObjectItemCaseSensitive(cfg,names[i]);
        if(!cJSON_IsString(item)||!item->valuestring||!item->valuestring[0]||
           strlen(item->valuestring)>limits[i]){ok=false;break;}
    }
    if(ok){
        const char *token=cJSON_GetObjectItemCaseSensitive(cfg,"oracleBridgeToken")->valuestring;
        const char *endpoint=cJSON_GetObjectItemCaseSensitive(cfg,"oracleEndpoint")->valuestring;
        ok=valid_hex(token)&&valid_https(endpoint);
    }
    if(ok)ok=save_config(cfg);
    if(ok){
        nvs_handle_t n=0;
        if(nvs_open("jh2-network",NVS_READWRITE,&n)==ESP_OK){
            const char *ssid=cJSON_GetObjectItemCaseSensitive(cfg,"ssid")->valuestring;
            const char *password=cJSON_GetObjectItemCaseSensitive(cfg,"wifiPassword")->valuestring;
            esp_err_t rc=nvs_set_str(n,"ssid",ssid);
            if(rc==ESP_OK)rc=nvs_set_str(n,"password",password);
            if(rc==ESP_OK)rc=nvs_commit(n);
            nvs_close(n);
            ok=rc==ESP_OK;
        }
    }
    cJSON_Delete(cfg);
    if(ok){ESP_LOGI(TAG,"Saved embedded Nano provisioning (values hidden)");}
    else{ESP_LOGW(TAG,"Embedded provisioning could not be restored");}
    return ok;
}
static esp_err_t oracle_link_status_get(httpd_req_t *r){
    cJSON *out=cJSON_CreateObject();
    const bool online=net_event&&((xEventGroupGetBits(net_event)&WEB_WIFI_READY)!=0);
    cJSON_AddBoolToObject(out,"ok",true);
    cJSON_AddBoolToObject(out,"wifiConnected",online);
    cJSON_AddBoolToObject(out,"verified",jh2_bridge_autolink_verified());
    cJSON_AddBoolToObject(out,"bridgeRunning",jh2_bridge_ready());
    cJSON_AddStringToObject(out,"state",jh2_bridge_autolink_status());
    return send_json(r,out);
}
static esp_err_t oracle_autolink_post(httpd_req_t *r){
    const bool online=net_event&&((xEventGroupGetBits(net_event)&WEB_WIFI_READY)!=0);
    cJSON *out=cJSON_CreateObject();
    const bool accepted=online&&jh2_bridge_autolink_request();
    cJSON_AddBoolToObject(out,"ok",accepted);
    cJSON_AddStringToObject(out,"message",online?
       (accepted?"Server bridge verification queued":"Server pairing already underway or unavailable"):
       "Connect home Wi-Fi first; the open setup AP stays available");
    return send_json(r,out);
}
static esp_err_t setup_post(httpd_req_t *r){
    if(!local_only(r))return denied(r);
    if(r->content_len<=0||r->content_len>1600)
        return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid setup length");
    char form[1601]={0};int consumed=0;
    while(consumed<r->content_len){
        int n=httpd_req_recv(r,form+consumed,r->content_len-consumed);
        if(n<=0)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Setup body unavailable");
        consumed+=n;
    }
    char ssid[33]={0},pass[65]={0},endpoint[176]={0},token[65]={0},bridge[64]={0};
    if(!form_value(form,"ssid",ssid,sizeof(ssid)) ||
       !form_value(form,"password",pass,sizeof(pass)) ||
       !form_value(form,"oracleEndpoint",endpoint,sizeof(endpoint)) ||
       !form_value(form,"oracleBridgeId",bridge,sizeof(bridge)) ||
       !form_value(form,"oracleBridgeToken",token,sizeof(token)))
        return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Invalid characters or oversized field");
    if(strlen(pass)>63)return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Wi-Fi password exceeds 63 characters");
    if(endpoint[0]&&!valid_https(endpoint))
        return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Server endpoint must use HTTPS");
    if(token[0]&&!valid_hex(token))
        return httpd_resp_send_err(r,HTTPD_400_BAD_REQUEST,"Bridge token must be 64 hex characters");
    cJSON *d=old_config();
    if(!d)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,"Insufficient memory");
    if(ssid[0])setstr(d,"ssid",ssid);
    if(pass[0])setstr(d,"wifiPassword",pass);
    if(endpoint[0])setstr(d,"oracleEndpoint",endpoint);
    if(bridge[0])setstr(d,"oracleBridgeId",bridge);
    if(token[0])setstr(d,"oracleBridgeToken",token);
    bool ok=save_config(d);
    cJSON_Delete(d);
    if(!ok)return httpd_resp_send_err(r,HTTPD_500_INTERNAL_SERVER_ERROR,
        "Settings storage unavailable; do not erase partitions. Use /firmware to restore.");
    if(ssid[0]||pass[0]){
        nvs_handle_t n;
        if(nvs_open("jh2-network",NVS_READWRITE,&n)==ESP_OK){
            if(ssid[0])nvs_set_str(n,"ssid",ssid);
            if(pass[0])nvs_set_str(n,"password",pass);
            nvs_commit(n);nvs_close(n);
        }
    }
    const char *result="<html><body><h2>Settings saved.</h2><p>Restarting. Rejoin home Wi-Fi or open JH2-Nano-Fresh.</p><p><a href='/'>Home</a></p></body></html>";
    httpd_resp_set_type(r,"text/html; charset=utf-8");
    httpd_resp_send(r,result,HTTPD_RESP_USE_STRLEN);
    vTaskDelay(pdMS_TO_TICKS(450));esp_restart();return ESP_OK;
}
static esp_err_t recovery_post(httpd_req_t *r){
    if(!local_only(r))return denied(r);
    if(!httpd_req_get_hdr_value_len(r,"Origin")){ /* Local app and same-origin browser allowed */ }
    const char *message="{\"ok\":true,\"rebootingToFactoryUploader\":true}";
    httpd_resp_set_type(r,"application/json");
    httpd_resp_send(r,message,HTTPD_RESP_USE_STRLEN);
    // Must enter the ORIGINAL factory updater, not write runtime in-place.
    if(!jh2_enter_local_recovery())ESP_LOGE(TAG,"Cannot select factory updater");
    return ESP_OK;
}
// Signed A/B OTA: Check predownloads to inactive slot; Install activates
// only after signature, SHA-256 and image validation.
static esp_err_t firmware_auto_post(httpd_req_t *req){
    if(!local_only(req))return denied(req);
    if(req->content_len!=9)return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid setting");
    char form[12]={0};
    if(httpd_req_recv(req,form,req->content_len)!=req->content_len)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid form");
    bool enabled=false;
    if(strcmp(form,"enabled=1")==0)enabled=true;
    else if(strcmp(form,"enabled=0")!=0)
        return httpd_resp_send_err(req,HTTPD_400_BAD_REQUEST,"Invalid setting");
    bool ok=jh2_bridge_set_auto_update_enabled(enabled);
    cJSON *out=cJSON_CreateObject();
    cJSON_AddBoolToObject(out,"ok",ok);
    cJSON_AddBoolToObject(out,"enabled",jh2_bridge_auto_update_enabled());
    cJSON_AddStringToObject(out,"message",ok?"Signed OTA preference saved":"OTA preference save failed");
    return send_json(req,out);
}
static esp_err_t firmware_stage_get(httpd_req_t *req){
    cJSON *o=cJSON_CreateObject();
    cJSON_AddBoolToObject(o,"ok",true);
    jh2_ota_status(o);
    jh2_bridge_ota_discovery_status(o);
    return send_json(req,o);
}
static esp_err_t firmware_check(httpd_req_t *req){
    bool queued=jh2_bridge_request_ota_check();
    cJSON *j=cJSON_CreateObject();
    cJSON_AddBoolToObject(j,"ok",queued);
    jh2_bridge_ota_discovery_status(j);
    if(!queued)cJSON_AddStringToObject(j,"message","Nano server link unavailable; reconnect before checking");
    return send_json(req,j);
}
static void update_reboot(void *unused){
    (void)unused;
    vTaskDelay(pdMS_TO_TICKS(1400));
    esp_restart();
    vTaskDelete(NULL);
}
static esp_err_t nano_reboot_post(httpd_req_t *req){
    if(!local_only(req))return denied(req);
    cJSON *j=cJSON_CreateObject();
    if(jh2_ota_download_active()||jh2_asset_preparing()){
        cJSON_AddBoolToObject(j,"ok",false);
        cJSON_AddStringToObject(j,"message","Finish active download before rebooting");
    }else{
        bool queued=xTaskCreate(update_reboot,"jh2-nano-reboot",3072,NULL,3,NULL)==pdPASS;
        cJSON_AddBoolToObject(j,"ok",queued);
        cJSON_AddStringToObject(j,"message",queued?"Nano restart requested; settings retained":"Reboot worker unavailable");
    }
    return send_json(req,j);
}
static esp_err_t firmware_install(httpd_req_t *req){
    // Local install only activates a verified A/B slot. Do not block the
    // Nano's single HTTP worker on the Oracle/GitHub release feed.
    if(!jh2_ota_staged_ready()){
        cJSON *j=cJSON_CreateObject();
        cJSON_AddBoolToObject(j,"ok",false);
        cJSON_AddStringToObject(j,"message","Signed image not yet verified; check OTA progress");
        return send_json(req,j);
    }
    char version[32]={0},error[170]={0};
    const bool ready=jh2_ota_install_staged(error,sizeof(error));
    if(!ready){
        cJSON *j=cJSON_CreateObject();
        cJSON_AddBoolToObject(j,"ok",false);
        cJSON_AddStringToObject(j,"message",error[0]?error:"Signed update unavailable");
        return send_json(req,j);
    }
    // First explicitly installed signed update opts in to subsequent
    // automatic signed releases, with preference persisted in NVS.
    if(!jh2_bridge_set_auto_update_enabled(true))
        ESP_LOGW(TAG,"Signed OTA selected but auto-update preference could not be persisted");
    if(xTaskCreate(update_reboot,"jh2-signed-ota-boot",3072,NULL,3,NULL)!=pdPASS){
        // NVS already has pending signed update, and factory is selected.
        // Return an explicit failure rather than claiming a restart.
        cJSON *j=cJSON_CreateObject();
        cJSON_AddBoolToObject(j,"ok",false);
        cJSON_AddStringToObject(j,"message","Signed update queued; restart the Nano to install");
        return send_json(req,j);
    }
    cJSON *j=cJSON_CreateObject();
    cJSON_AddBoolToObject(j,"ok",true);
    cJSON_AddStringToObject(j,"version",version);
    cJSON_AddStringToObject(j,"message","Verified inactive A/B image selected; rebooting with rollback protection");
    return send_json(req,j);
}
static void update_time(void){
    if(sntp_started)return;
    sntp_started=true;
    sntp_setoperatingmode(SNTP_OPMODE_POLL);
    sntp_setservername(0,"pool.ntp.org");
    sntp_init();
}
static void event_handler(void *arg,esp_event_base_t event,int32_t id,void *data){
    (void)arg;
    if(event==WIFI_EVENT&&id==WIFI_EVENT_AP_START){
        ap_broadcasting=true;
        ESP_LOGW(TAG,"SETUP_AP_BROADCASTING open SSID JH2-Nano-Fresh channel 6; use http://192.168.4.1");
    }
    if(event==WIFI_EVENT&&id==WIFI_EVENT_AP_STOP){
        ap_broadcasting=false;
        ap_enabled=false;
        if(setup_ap_shutdown_requested)
            ESP_LOGW(TAG,"SETUP_AP_DISABLED home Wi-Fi connected; local LAN UI remains online");
        else
            ESP_LOGE(TAG,"SETUP_AP_STOPPED unexpectedly; recovery monitoring will restore if needed");
    }
    if(event==WIFI_EVENT&&id==WIFI_EVENT_AP_STACONNECTED){
        const wifi_event_ap_staconnected_t *joined=(const wifi_event_ap_staconnected_t *)data;
        ++ap_join_events;
        ++ap_client_count;
        ESP_LOGW(TAG,"SETUP_AP_CLIENT_JOINED aid=%u clients=%lu",
                 joined?(unsigned)joined->aid:0U,(unsigned long)ap_client_count);
    }
    if(event==WIFI_EVENT&&id==WIFI_EVENT_AP_STADISCONNECTED){
        const wifi_event_ap_stadisconnected_t *left=(const wifi_event_ap_stadisconnected_t *)data;
        if(ap_client_count) --ap_client_count;
        ++ap_leave_events;
        ap_last_leave_reason=left?left->reason:0;
        ESP_LOGW(TAG,"SETUP_AP_CLIENT_LEFT reason=%lu clients=%lu",
                 (unsigned long)ap_last_leave_reason,(unsigned long)ap_client_count);
    }
    if(event==WIFI_EVENT&&id==WIFI_EVENT_STA_START){
        // Unlike 2.0.0, never connect with a blank or stale Wi-Fi profile.
        if(saved_ssid[0]){
            esp_err_t rc=esp_wifi_connect();
            if(rc!=ESP_OK&&rc!=ESP_ERR_WIFI_CONN)
                ESP_LOGW(TAG,"First home Wi-Fi connect failed: %s",esp_err_to_name(rc));
        }
    }
    if(event==WIFI_EVENT&&id==WIFI_EVENT_STA_DISCONNECTED){
        if(net_event)xEventGroupClearBits(net_event,WEB_WIFI_READY);
        wifi_down_since=esp_timer_get_time();
        sta_ip_since_us=0;
        if(data){
            const wifi_event_sta_disconnected_t *reason=(const wifi_event_sta_disconnected_t *)data;
            wifi_disconnect_reason=reason->reason;
        }
        // No immediate reconnect here. 1.1.79's bounded 15-second retry
        // prevents Wi-Fi driver starvation and keeps the open AP responsive.
    }
    if(event==IP_EVENT&&id==IP_EVENT_STA_GOT_IP){
        if(net_event)xEventGroupSetBits(net_event,WEB_WIFI_READY);
        wifi_down_since=0;
        sta_ip_since_us=esp_timer_get_time();
        wifi_disconnect_reason=0;
        update_time();
        if(!mdns_started){
            if(mdns_init()==ESP_OK){
                mdns_hostname_set("jason-home-2");
                mdns_instance_name_set("Jason Home 2 NanoC6");
                mdns_service_add(NULL,"_http","_tcp",80,NULL,0);
                mdns_started=true;
            }
        }
        if(sta_netif){
            esp_netif_ip_info_t info={0};
            if(esp_netif_get_ip_info(sta_netif,&info)==ESP_OK)
                ESP_LOGW(TAG,"HOME_LAN_WEB=http://" IPSTR "/ (use /api/health or /settings/oracle)",
                         IP2STR(&info.ip));
        }
        ESP_LOGW(TAG,"Home Wi-Fi connected; setup AP will stop after 20 seconds of stable IP");
    }
}
static bool start_setup_ap(void){
    if(!ap_netif)return false; // Netif must exist before esp_wifi_start.
    wifi_config_t cfg={0};
    strlcpy((char *)cfg.ap.ssid,"JH2-Nano-Fresh",sizeof(cfg.ap.ssid));
    cfg.ap.password[0]=0;
    cfg.ap.ssid_len=strlen("JH2-Nano-Fresh");
    cfg.ap.channel=6;
    cfg.ap.max_connection=4;
    cfg.ap.authmode=WIFI_AUTH_OPEN;
    cfg.ap.pmf_cfg.required=false;
    // Full-flash first boot has no home credentials. AP ONLY prevents
    // background STA/channel scans from disturbing the phone's association.
    // After Wi-Fi provisioning, the next boot uses APSTA normally.
    const wifi_mode_t mode=saved_ssid[0]?WIFI_MODE_APSTA:WIFI_MODE_AP;
    if(esp_wifi_set_mode(mode)!=ESP_OK)return false;
    if(esp_wifi_set_config(WIFI_IF_AP,&cfg)!=ESP_OK)return false;
    ap_enabled=true;
    return true;
}
// Keep setup AP available until DHCP succeeds; then disable the OPEN network.
// Restore it if the home network remains unavailable for 45 seconds.
// Do NOT toggle the AP for short router roaming outages.
static void setup_ap_guard_task(void *arg){
    (void)arg;
    for(;;){
        jh2_stack_mark(JH2_STACK_SETUP_AP);
        vTaskDelay(pdMS_TO_TICKS(5000));
        if(!saved_ssid[0] || !net_event)continue;
        const bool home_ok=(xEventGroupGetBits(net_event)&WEB_WIFI_READY)!=0;
        const int64_t now=esp_timer_get_time();
        if(home_ok&&ap_enabled&&sta_ip_since_us>0&&
           now-sta_ip_since_us>=20000000LL){
            setup_ap_shutdown_requested=true;
            const esp_err_t rc=esp_wifi_set_mode(WIFI_MODE_STA);
            if(rc!=ESP_OK){
                setup_ap_shutdown_requested=false;
                ESP_LOGW(TAG,"SETUP_AP_DISABLE_FAILED %s",esp_err_to_name(rc));
            }
        }else if(!home_ok&&!ap_enabled&&wifi_down_since>0&&
                 now-wifi_down_since>=45000000LL){
            setup_ap_shutdown_requested=false;
            const esp_err_t rc=esp_wifi_set_mode(WIFI_MODE_APSTA);
            if(rc==ESP_OK)
                ESP_LOGW(TAG,"SETUP_AP_RECOVERY_RESTORED open JH2-Nano-Fresh; home Wi-Fi unavailable");
            else ESP_LOGW(TAG,"SETUP_AP_RECOVERY_FAILED %s",esp_err_to_name(rc));
        }
    }
}
static void wifi_retry_task(void *arg){
    (void)arg;
    for(;;){
        jh2_stack_mark(JH2_STACK_WIFI_RETRY);
        vTaskDelay(pdMS_TO_TICKS(15000));
        if(!saved_ssid[0] || !net_event ||
           (xEventGroupGetBits(net_event)&WEB_WIFI_READY))continue;
        ++wifi_retry_attempts;
        esp_err_t rc=esp_wifi_connect();
        if(rc!=ESP_OK&&rc!=ESP_ERR_WIFI_CONN)
            ESP_LOGW(TAG,"Home Wi-Fi retry %lu: %s",
                     (unsigned long)wifi_retry_attempts,esp_err_to_name(rc));
    }
}
static bool start_net(void){
    net_event=xEventGroupCreate();
    if(!net_event)return false;
    if(esp_netif_init()!=ESP_OK || esp_event_loop_create_default()!=ESP_OK)return false;
    // Match the working 1.1.79 bootstrap order: create AP first, then STA.
    ap_netif=esp_netif_create_default_wifi_ap();
    sta_netif=esp_netif_create_default_wifi_sta();
    if(!ap_netif || !sta_netif)return false;
    wifi_init_config_t init=WIFI_INIT_CONFIG_DEFAULT();
    if(esp_wifi_init(&init)!=ESP_OK)return false;
    // Match the known-working 1.1.79 Wi-Fi storage behavior. The explicit
    // station configuration, when present, overrides any SDK-saved profile.
    if(esp_event_handler_register(WIFI_EVENT,ESP_EVENT_ANY_ID,event_handler,NULL)!=ESP_OK ||
       esp_event_handler_register(IP_EVENT,IP_EVENT_STA_GOT_IP,event_handler,NULL)!=ESP_OK)
        return false;
    if(!start_setup_ap())return false;
    if(saved_ssid[0]){
        wifi_config_t sta={0};
        const size_t len=strlen(saved_ssid);
        if(len==0||len>sizeof(sta.sta.ssid) || strlen(saved_pass)>63)return false;
        // 32-character SSIDs need all 32 octets; strcpy would overflow.
        memcpy(sta.sta.ssid,saved_ssid,len);
        strlcpy((char*)sta.sta.password,saved_pass,sizeof(sta.sta.password));
        sta.sta.threshold.authmode=WIFI_AUTH_OPEN;
        sta.sta.pmf_cfg.capable=true;
        if(esp_wifi_set_config(WIFI_IF_STA,&sta)!=ESP_OK)return false;
    }
    if(esp_wifi_start()!=ESP_OK)return false;
    esp_err_t power=esp_wifi_set_ps(WIFI_PS_NONE);
    if(power!=ESP_OK)ESP_LOGW(TAG,"Wi-Fi power-save configuration: %s",esp_err_to_name(power));
    ESP_LOGW(TAG,"SETUP_AP_READY mode=%s open JH2-Nano-Fresh; homeWiFiConfigured=%s",
             saved_ssid[0]?"APSTA":"AP-ONLY",saved_ssid[0]?"yes":"no");
    if(xTaskCreate(wifi_retry_task,"jh2-wifi-retry",3072,NULL,2,NULL)!=pdPASS)
        ESP_LOGE(TAG,"Wi-Fi reconnect task unavailable; manual setup AP remains active");
    if(xTaskCreate(setup_ap_guard_task,"jh2-setup-ap",3072,NULL,2,NULL)!=pdPASS)
        ESP_LOGE(TAG,"Setup AP control task unavailable; open AP remains available");
    return true;
}
EventGroupHandle_t jh2_web_wifi_group(void){return net_event;}
bool jh2_web_has_oracle_credentials(void){return creds_ready;}
void jh2_web_request_recovery(void){recovery_request=true;}
bool jh2_web_recovery_requested(void){return recovery_request;}
bool jh2_web_start(void){
    // A working setup AP must exist before any LittleFS or Oracle access.
    // Initially read only NVS, preserving 1.1.79 Wi-Fi credentials.
    read_saved();
    if(!start_net()){ESP_LOGE(TAG,"Wi-Fi/AP setup failed");return false;}
    jh2_endpoint_start();
    httpd_config_t cfg=HTTPD_DEFAULT_CONFIG();
    cfg.server_port=80;
    cfg.max_uri_handlers=30; // 29 registered routes plus one spare.
    cfg.stack_size=7168;
    cfg.lru_purge_enable=true;
    cfg.max_open_sockets=5; // Single lightweight configuration page, bounded clients.
    cfg.recv_wait_timeout=5;
    cfg.send_wait_timeout=5;
    if(httpd_start(&web_server,&cfg)!=ESP_OK)return false;
    const httpd_uri_t routes[]={
        {.uri="/",.method=HTTP_GET,.handler=html_get},
        {.uri="/setup",.method=HTTP_GET,.handler=html_get},
        {.uri="/settings/nano",.method=HTTP_GET,.handler=html_get},
        {.uri="/settings/server",.method=HTTP_GET,.handler=html_get},
        {.uri="/settings/bluetooth",.method=HTTP_GET,.handler=html_get},
        {.uri="/settings/server",.method=HTTP_POST,.handler=setup_post},
        {.uri="/api/server/link-status",.method=HTTP_GET,.handler=oracle_link_status_get},
        {.uri="/api/server/autolink",.method=HTTP_POST,.handler=oracle_autolink_post},
        {.uri="/setup",.method=HTTP_POST,.handler=setup_post},
        {.uri="/firmware",.method=HTTP_GET,.handler=html_get},
        {.uri="/recovery",.method=HTTP_GET,.handler=html_get},
        {.uri="/firmware/recovery",.method=HTTP_POST,.handler=recovery_post},
        {.uri="/api/firmware/check",.method=HTTP_GET,.handler=firmware_check},
        {.uri="/api/firmware/stage",.method=HTTP_GET,.handler=firmware_stage_get},
        {.uri="/api/firmware/auto",.method=HTTP_POST,.handler=firmware_auto_post},
        {.uri="/api/firmware/install",.method=HTTP_POST,.handler=firmware_install},
        {.uri="/api/nano/reboot",.method=HTTP_POST,.handler=nano_reboot_post},
        {.uri="/jason-home-2/firmware",.method=HTTP_GET,.handler=html_get},
        {.uri="/jason-home-2/recovery",.method=HTTP_GET,.handler=html_get},
        {.uri="/status",.method=HTTP_GET,.handler=html_get},
        {.uri="/api/status",.method=HTTP_GET,.handler=status_get},
        {.uri="/api/curtain/status",.method=HTTP_GET,.handler=status_get},
        {.uri="/api/health",.method=HTTP_GET,.handler=health_get},
        {.uri="/api/ble/connect",.method=HTTP_POST,.handler=ble_control_post},
        {.uri="/api/ble/reconnect-last",.method=HTTP_POST,.handler=ble_control_post},
        {.uri="/api/ble/scan",.method=HTTP_POST,.handler=ble_control_post},
        {.uri="/api/ble/select",.method=HTTP_POST,.handler=ble_control_post},
        {.uri="/api/ble/disconnect",.method=HTTP_POST,.handler=ble_control_post},
        {.uri="/api/bridge/resume",.method=HTTP_POST,.handler=ble_control_post}
    };
    for(size_t i=0;i<sizeof(routes)/sizeof(routes[0]);i++)
        if(httpd_register_uri_handler(web_server,&routes[i])!=ESP_OK)return false;
    ESP_LOGW(TAG,"2.0.39 OPEN SETUP WIFI AND HTTP READY; server sync starts asynchronously");
    // After the AP is broadcasting and HTTP routes are registered, recover
    // old Oracle secrets and optional Wi-Fi profiles. Failure is nonfatal.
    fs_ready=mount_store();
    if(fs_ready){
        import_factory_provision();
        seed_embedded_oracle_if_missing();
        bool had_ssid=saved_ssid[0]!=0;
        read_saved();
        if(!had_ssid&&saved_ssid[0]){
            // A preexisting Wi-Fi profile may have been restored from a
            // legacy LittleFS partition after the new open AP had started.
            // Transition to APSTA only when credentials really exist.
            if(esp_wifi_set_mode(WIFI_MODE_APSTA)!=ESP_OK)
                ESP_LOGW(TAG,"Deferred STA mode unavailable; setup AP retained");
            wifi_config_t sta={0};
            size_t n=strlen(saved_ssid);
            if(n<=sizeof(sta.sta.ssid)&&strlen(saved_pass)<=63){
                memcpy(sta.sta.ssid,saved_ssid,n);
                strlcpy((char*)sta.sta.password,saved_pass,sizeof(sta.sta.password));
                sta.sta.threshold.authmode=WIFI_AUTH_OPEN;
                sta.sta.pmf_cfg.capable=true;
                if(esp_wifi_set_config(WIFI_IF_STA,&sta)==ESP_OK)
                    esp_wifi_connect();
            }
        }
    }else ESP_LOGW(TAG,"LittleFS unavailable: Wi-Fi AP and manual recovery remain active");
    return true;
}
