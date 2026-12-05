#include "SurplifeProtocol.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <initializer_list>
using namespace AndersonSurplife;
int main(){
 uint8_t buf[MAX_FRAME]={};
 const uint8_t q[]={0,1,0x80,0,0,4,5,0x0A,0xEA,0x81,0x8A,0x8B};
 assert(query(buf,sizeof buf,1)==sizeof q&&!memcmp(buf,q,sizeof q));
 const uint8_t on[]={0,0,0x80,0,0,13,14,0x0B,0x3B,0x23,0,0,0,0,0,0,0,0x32,0,0,0x90};
 assert(power(buf,sizeof buf,0,true)==sizeof on&&!memcmp(buf,on,sizeof on));
 assert(power(buf,sizeof buf,0,false)==21&&buf[9]==0x24&&buf[20]==0x91);
 uint8_t red[3];hsv(0xFF0000,100,red);assert(red[0]==0&&red[1]==0x64&&red[2]==0x64);
 const uint8_t sceneRef[]={0xE1,1,0,0x32,1,0,1,0x64,0x3C,0,0xA1,0,0,0,1,0xA1,0,0x64,0x64};
 assert(scene(buf,sizeof buf,5,1,0,1,100,60,50,red,1)==27&&!memcmp(buf+8,sceneRef,sizeof sceneRef));
 const uint8_t packed[]={0x58,0xDE,0x61,0x3C,0x64,0x64,0x68,0xE4,0x64,0x96,0x64,0x64};
 const uint8_t nativeRef[]={0xE1,1,0,0x64,1,0,1,0x64,0x50,0,0xA1,0,0,0,4,0xA1,0x58,0xDE,0x61,0xA1,0x3C,0x64,0x64,0xA1,0x68,0xE4,0x64,0xA1,0x96,0x64,0x64};
 assert(scene(buf,sizeof buf,0,1,0,1,100,80,100,packed,4)==39&&!memcmp(buf+8,nativeRef,sizeof nativeRef));
 uint32_t color=0xFF0000;assert(segments(buf,sizeof buf,0,&color,1,100)==95);
 const uint8_t first[]={0xE1,3,0,0x14,0,0,20,0xA1,0,0x64,0x64};
 assert(!memcmp(buf+8,first,sizeof first)&&!memcmp(buf+91,first+7,4));
 assert(music(buf,sizeof buf,0,26,50,100)==62&&buf[12]==26);
 assert(!scene(buf,sizeof buf,0,23,0,1,100,80,100,red,1));
 assert(!scene(buf,sizeof buf,0,1,0,0,100,80,100,red,1));
 assert(!scene(buf,sizeof buf,0,1,0,1,100,80,100,red,9));
 assert(!segments(buf,94,0,&color,1,100));
 for(int mode=1;mode<=22;++mode)assert(scene(buf,sizeof buf,255,mode,0,6,100,1,100,red,1)==27);
 for(int mode: {101,102})assert(scene(buf,sizeof buf,0,mode,0,1,100,1,100,red,1)==27);
 puts("Surplife protocol: Android reference vectors, 24 modes, frame limits and rejection passed");
}
