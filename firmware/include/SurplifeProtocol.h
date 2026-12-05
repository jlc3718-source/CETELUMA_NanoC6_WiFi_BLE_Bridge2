#pragma once
// Surplife native packets ported from Anderson Test 0.6.9 (Surplife.java).
// This file is deliberately hardware independent for host-side byte-vector tests.
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <math.h>

namespace AndersonSurplife {
constexpr size_t MAX_FRAME=95;
constexpr uint8_t COMMAND_ID=0x0B;
constexpr uint8_t QUERY_ID=0x0A;
inline uint8_t clamp100(int n){return uint8_t(n<0?0:n>100?100:n);}
inline void hsv(uint32_t rgb,int level,uint8_t* out){
  const double r=((rgb>>16)&255)/255.0,g=((rgb>>8)&255)/255.0,b=(rgb&255)/255.0;
  const double hi=fmax(r,fmax(g,b)),lo=fmin(r,fmin(g,b)),d=hi-lo;
  double h=0;
  if(d!=0){if(hi==r)h=60*((g-b)/d);else if(hi==g)h=60*((b-r)/d+2);else h=60*((r-g)/d+4);if(h<0)h+=360;}
  const unsigned hs=(unsigned(lround(h))<<7)|(hi==0?0:unsigned(lround(100*d/hi)));
  out[0]=uint8_t(hs>>8);out[1]=uint8_t(hs);out[2]=uint8_t(lround(clamp100(level)*hi));
}
inline size_t wrap(uint8_t* out,size_t capacity,const uint8_t* payload,size_t n,uint8_t seq,uint8_t id=COMMAND_ID){
  if(!out||!payload||!n||n>87||capacity<n+8)return 0;
  const uint8_t header[]={0,seq,0x80,0,0,uint8_t(n),uint8_t(n+1),id};
  memcpy(out,header,8);memcpy(out+8,payload,n);return n+8;
}
inline void checksum(uint8_t* p,size_t n){uint8_t sum=0;for(size_t i=0;i<n;++i)sum+=p[i];p[n]=sum;}
inline size_t query(uint8_t* out,size_t cap,uint8_t seq){const uint8_t p[]={0xEA,0x81,0x8A,0x8B};return wrap(out,cap,p,sizeof(p),seq,QUERY_ID);}
inline size_t power(uint8_t* out,size_t cap,uint8_t seq,bool on){uint8_t p[]={0x3B,uint8_t(on?0x23:0x24),0,0,0,0,0,0,0,0x32,0,0,0};checksum(p,12);return wrap(out,cap,p,sizeof(p),seq);}
inline size_t brightness(uint8_t* out,size_t cap,uint8_t seq,int level){uint8_t v=clamp100(level);uint8_t p[]={0x3B,1,0,0,v,0,v,0,0,0,0,0,0};checksum(p,12);return wrap(out,cap,p,sizeof(p),seq);}
inline size_t scene(uint8_t* out,size_t cap,uint8_t seq,int mode,int variant,int direction,int density,int speed,int level,const uint8_t* packed,size_t n){
  if(!packed||!n||n>8||!((mode>=1&&mode<=22)||mode==101||mode==102)||variant<0||variant>255||direction<1||direction>6)return 0;
  uint8_t p[47]={0xE1,1,0,uint8_t(clamp100(level)?clamp100(level):1),uint8_t(mode),uint8_t(variant),uint8_t(direction),clamp100(density),uint8_t(clamp100(speed)?clamp100(speed):1),0,0xA1,0,0,0,uint8_t(n)};
  for(size_t i=0;i<n;++i){p[15+4*i]=0xA1;memcpy(p+16+4*i,packed+3*i,3);}
  return wrap(out,cap,p,15+4*n,seq);
}
inline size_t segments(uint8_t* out,size_t cap,uint8_t seq,const uint32_t* colors,size_t n,int level){
  if(!colors||!n||n>8)return 0;
  uint8_t p[87]={0xE1,3,0,0x14,0,0,20};
  for(size_t i=0;i<20;++i){p[7+4*i]=0xA1;hsv(colors[i*n/20],level,p+8+4*i);}
  return wrap(out,cap,p,sizeof(p),seq);
}
inline size_t music(uint8_t* out,size_t cap,uint8_t seq,int mode,int sensitivity,int level){
  if(mode<1||mode>26)return 0;uint8_t p[54]={0xE1,5,1,clamp100(level),uint8_t(mode),0,0,clamp100(sensitivity)};
  p[25]=0xA1;p[29]=6;const uint32_t colors[]={0xFF0000,0xFF00FF,0x0000FF,0x00FFFF,0x00FF00,0xFFFF00};
  for(size_t i=0;i<6;++i){p[30+4*i]=0xA1;hsv(colors[i],100,p+31+4*i);}
  return wrap(out,cap,p,sizeof(p),seq);
}
}
