#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <errno.h>

#define JH2_ENDPOINT_CAP 176
#define JH2_ENDPOINT_PRODUCT "product=jason-home-2-oracle-endpoint\nrevision="
/* Canonical payload only: exactly three newline-terminated fields, in order.
 * DNS names and IP literals are accepted; no userinfo, ports, query or fragment.
 * Restrict paths to the established JH2 gateway. */
static inline bool jh2_endpoint_url_valid(const char *url){
    const char *prefix="https://", *suffix="/jason-home-2";
    if(!url || strncmp(url,prefix,8)!=0)return false;
    size_t n=strlen(url),s=strlen(suffix);
    if(n>=JH2_ENDPOINT_CAP||n<=8+s||strcmp(url+n-s,suffix))return false;
    const char *host=url+8,*end=url+n-s;
    if(end-host>253||*host=='.'||*host=='-'||end[-1]=='.'||end[-1]=='-')return false;
    size_t label=0;
    for(const char *p=host;p<end;p++){
        unsigned char x=(unsigned char)*p;
        if(x=='.'){
            if(!label||label>63||p[-1]=='-'||p+1==end||p[1]=='-')return false;
            label=0;
        }else{
            if(!((x>='a'&&x<='z')||(x>='A'&&x<='Z')||(x>='0'&&x<='9')||x=='-'))return false;
            if(++label>63)return false;
        }
    }
    return label>0;
}
static inline bool jh2_endpoint_parse(const char *p,uint64_t *revision,char out[JH2_ENDPOINT_CAP]){
    const char *prefix=JH2_ENDPOINT_PRODUCT;
    if(!p||!revision||!out||strlen(p)>400||strncmp(p,prefix,strlen(prefix)))return false;
    p+=strlen(prefix);
    const char *start=p;
    if(*p<'1'||*p>'9')return false;
    while(*p>='0'&&*p<='9')p++;
    if(p-start>15||strncmp(p,"\nendpoint=",10))return false;
    char num[16]={0};memcpy(num,start,(size_t)(p-start));
    errno=0;unsigned long long r=strtoull(num,NULL,10);
    if(errno||!r)return false;
    p+=10;
    size_t n=strlen(p);
    if(n<2||n>JH2_ENDPOINT_CAP||p[n-1]!='\n')return false;
    char url[JH2_ENDPOINT_CAP]={0};memcpy(url,p,n-1);
    if(!jh2_endpoint_url_valid(url))return false;
    *revision=(uint64_t)r;memcpy(out,url,n);
    return true;
}
