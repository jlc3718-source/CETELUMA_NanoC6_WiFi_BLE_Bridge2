#include "Scheduler.h"
#include "EventCatalog.h"
#include "EventState.h"
#include <math.h>
extern Theme applyEventOverrideByIndex(size_t i,const Theme& base);
extern bool eventAllowedInActiveSchedule(size_t i);

static constexpr double ANDERSON_LATITUDE_DEG=42.0529; // ZIP 14738 (Frewsburg, NY) center
static constexpr double ANDERSON_LONGITUDE_DEG=-79.0576;
static constexpr double SUNRISE_SUNSET_ZENITH_DEG=90.833;
static constexpr int SOLAR_LIGHTING_OFFSET_MINUTES=15;
static constexpr double RAD_PER_DEG=3.14159265358979323846/180.0;
static constexpr size_t MAX_ACTIVE_TIER_EVENTS=64;

static double normalizeDegrees(double v){while(v<0.0)v+=360.0;while(v>=360.0)v-=360.0;return v;}
static double normalizeHours(double v){while(v<0.0)v+=24.0;while(v>=24.0)v-=24.0;return v;}
static int localUtcOffsetMinutes(const tm& l){
  // Solar events use the requested date's offset, including its DST rules.
  // Noon avoids using the pre-transition offset for that day's dawn/dusk.
  tm local=l;local.tm_hour=12;local.tm_min=0;local.tm_sec=0;local.tm_isdst=-1;
  time_t epoch=mktime(&local);tm utc{};gmtime_r(&epoch,&utc);
  int localMin=local.tm_hour*60+local.tm_min,utcMin=utc.tm_hour*60+utc.tm_min;
  int dayDiff=local.tm_yday-utc.tm_yday;if(dayDiff>1)dayDiff=-1;else if(dayDiff<-1)dayDiff=1;
  return constrain(localMin-utcMin+dayDiff*1440,-840,840);
}
static bool localLeapYear(int y){return (y%4==0&&y%100!=0)||y%400==0;}
static int localDaysInMonth(int y,int m){static const uint8_t days[]={31,28,31,30,31,30,31,31,30,31,30,31};return m==2?days[1]+(localLeapYear(y)?1:0):days[m-1];}
// Existing dusk/dawn API names are retained for settings compatibility;
// automatic lighting now uses sunset minus 15 and sunrise plus 15 minutes.
static uint16_t civilSolarEventMinutes(const tm& l,bool dawn){
  const int year=l.tm_year+1900,yday=l.tm_yday,offset=localUtcOffsetMinutes(l);
  struct SolarCache{int year=-1,yday=-1,offset=99999;uint16_t minutes=0;};
  static SolarCache cache[2];
  SolarCache& c=cache[dawn?0:1];
  if(c.year==year&&c.yday==yday&&c.offset==offset)return c.minutes;
  const int n=l.tm_yday+1;const double lngHour=ANDERSON_LONGITUDE_DEG/15.0,approxHour=dawn?6.0:18.0,t=n+((approxHour-lngHour)/24.0),M=0.9856*t-3.289;
  double L=normalizeDegrees(M+1.916*sin(M*RAD_PER_DEG)+0.020*sin(2.0*M*RAD_PER_DEG)+282.634),RA=normalizeDegrees(atan(0.91764*tan(L*RAD_PER_DEG))/RAD_PER_DEG);
  const double lq=floor(L/90.0)*90.0,rq=floor(RA/90.0)*90.0;RA=(RA+(lq-rq))/15.0;
  const double sd=0.39782*sin(L*RAD_PER_DEG),cd=cos(asin(sd)),ch=(cos(SUNRISE_SUNSET_ZENITH_DEG*RAD_PER_DEG)-sd*sin(ANDERSON_LATITUDE_DEG*RAD_PER_DEG))/(cd*cos(ANDERSON_LATITUDE_DEG*RAD_PER_DEG));
  uint16_t minutes=dawn?360:18*60;
  if(ch<=1.0&&ch>=-1.0){
    const double hDeg=dawn?360.0-(acos(ch)/RAD_PER_DEG):(acos(ch)/RAD_PER_DEG),H=hDeg/15.0,lh=normalizeHours(H+RA-(0.06571*t)-6.622-lngHour+(offset/60.0));
    int m=(int)lround(lh*60.0)+(dawn?SOLAR_LIGHTING_OFFSET_MINUTES:-SOLAR_LIGHTING_OFFSET_MINUTES);if(m>=1440)m-=1440;if(m<0)m+=1440;minutes=(uint16_t)m;
  }
  c.year=year;c.yday=yday;c.offset=offset;c.minutes=minutes;return minutes;
}
static uint16_t schedule1StartMinutes(const tm& l,const AppSettings* cfg){return cfg->schedule1StartAtDusk?civilSolarEventMinutes(l,false):cfg->onMinutes;}

static void schedulePosition(const tm& l,const AppSettings* cfg,int& elapsed,int& span){
  int nowSec=l.tm_hour*3600+l.tm_min*60+l.tm_sec,onSec=(int)schedule1StartMinutes(l,cfg)*60,offSec=(int)cfg->offMinutes*60;
  span=offSec-onSec;if(span<=0)span+=24*3600;elapsed=nowSec-onSec;if(elapsed<0)elapsed+=24*3600;if(elapsed>=span)elapsed=span-1;if(elapsed<0)elapsed=0;
}
static uint16_t tierPickAt(const uint16_t* items,size_t count,int elapsed,int span){
  if(!count)return 0;if(count==1)return items[0];if(span<=0)span=1;elapsed=constrain(elapsed,0,span-1);
  size_t slot=(size_t)(((int64_t)elapsed*(int64_t)count)/(int64_t)span);if(slot>=count)slot=count-1;return items[slot];
}
// Split one Schedule-1 night evenly among same-priority events. Schedule 2 clamps
// to the final Schedule-1 slot, preserving the last scene at the configured overnight brightness.
static uint16_t timedTierPick(const uint16_t* items,size_t count,const tm& l,const AppSettings* cfg){int elapsed=0,span=1;schedulePosition(l,cfg,elapsed,span);return tierPickAt(items,count,elapsed,span);}

static uint32_t enabledEventHash(){
  uint32_t h=2166136261u;
  for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){h^=(uint32_t)(eventStateEnabled(i)&&eventAllowedInActiveSchedule(i)?(i+1):0);h*=16777619u;}h^=eventEffectiveScheduleGeneration();h*=16777619u;
  return h;
}
static uint8_t higherPriorityCountOn(const tm& day,const AppSettings* cfg){
  uint8_t count=0;
  for(size_t i=0;i<EVENT_COUNT&&i<MAX_BUILTIN_EVENTS;i++){
    if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i))continue;const auto&e=EVENTS[i];if(eventEffectiveUsesMonthTier(i))continue;
    bool active=eventEffectiveActiveOn(i,day);if(active){if(count<255)count++;continue;}
    if(e.kind==EventKind::Holiday&&(cfg->leadDays||cfg->trailDays)&&eventEffectiveWindowActiveOn(i,day,cfg->leadDays,cfg->trailDays)){if(count<255)count++;}
  }
  return count;
}
struct MonthlyEligibilityCache{
  int year=-1,month=-1;uint8_t lead=255,trail=255;uint32_t enabledHash=0;bool eligible[32]={false};uint8_t total=0,forcedDay=0;
};
static MonthlyEligibilityCache monthlyEligibilityCache;
static void monthlyEligiblePosition(const tm& l,const AppSettings* cfg,size_t& ordinal,size_t& total,uint8_t& forcedDay){
  int year=l.tm_year+1900,month=l.tm_mon+1;uint32_t stateHash=enabledEventHash();auto& c=monthlyEligibilityCache;
  if(c.year!=year||c.month!=month||c.lead!=cfg->leadDays||c.trail!=cfg->trailDays||c.enabledHash!=stateHash){
    c=MonthlyEligibilityCache();c.year=year;c.month=month;c.lead=cfg->leadDays;c.trail=cfg->trailDays;c.enabledHash=stateHash;
    int days=localDaysInMonth(year,month);uint8_t lowest=255;
    for(int d=1;d<=days;d++){
      tm probe=l;probe.tm_mday=d;probe.tm_hour=12;probe.tm_min=0;probe.tm_sec=0;probe.tm_isdst=-1;mktime(&probe);uint8_t high=higherPriorityCountOn(probe,cfg);
      c.eligible[d]=high==0;if(c.eligible[d])c.total++;
      // If every date is occupied, choose the least-conflicted date for one
      // protected monthly coverage slice. This is the only lower-tier exception.
      if(high<lowest){lowest=high;c.forcedDay=(uint8_t)d;}
    }
  }
  ordinal=0;for(int d=1;d<l.tm_mday&&d<32;d++)if(c.eligible[d])ordinal++;total=c.total;forcedDay=c.forcedDay;
}
static Theme combinedMonthlyTheme(const uint16_t* monthly,size_t monthlyCount){
  Theme t;t.name="Combined monthly events";t.effect=Effect::Jump;t.colorCount=0;
  for(size_t n=0;n<monthlyCount&&t.colorCount<8;n++){Theme q=applyEventOverrideByIndex(monthly[n],themeFromEvent(monthly[n]));for(uint8_t c=0;c<q.colorCount&&t.colorCount<8;c++)t.colors[t.colorCount++]=q.colors[c];}
  if(!t.colorCount){t.colors[0]=0xFFFFFA;t.colorCount=1;}return t;
}

bool Scheduler::inRunWindow(const tm& l) const{
  int m=l.tm_hour*60+l.tm_min,a=schedule1StartMinutes(l,cfg),b=cfg->offMinutes;
  if(a==b)return true;if(a<b)return m>=a&&m<b;return m>=a||m<b;
}
uint16_t Scheduler::civilDawnMinutes(const tm& l) const{return civilSolarEventMinutes(l,true);}
uint16_t Scheduler::civilDuskMinutes(const tm& l) const{return civilSolarEventMinutes(l,false);}
bool Scheduler::inSchedule2Window(const tm& l) const{
  int m=l.tm_hour*60+l.tm_min,a=cfg->offMinutes,b=cfg->schedule2EndAtDawn?civilDawnMinutes(l):cfg->schedule2EndMinutes;
  if(a==b)return false;if(a<b)return m>=a&&m<b;return m>=a||m<b;
}
Theme Scheduler::resolve(const tm& l){
  Theme normal;normal.name="Off";normal.effect=Effect::Solid;normal.colors[0]=0x000000;normal.colorCount=1;
  uint16_t specific[MAX_ACTIVE_TIER_EVENTS],holidayWindows[MAX_ACTIVE_TIER_EVENTS],monthly[MAX_ACTIVE_TIER_EVENTS];
  size_t specificCount=0,holidayWindowCount=0,monthlyCount=0;
  for(size_t i=0;i<EVENT_COUNT;i++){
    if(i>=MAX_BUILTIN_EVENTS||!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i))continue;const auto&e=EVENTS[i];bool active=eventEffectiveActiveOn(i,l);
    if(active){
      if(eventEffectiveUsesMonthTier(i)){if(monthlyCount<MAX_ACTIVE_TIER_EVENTS)monthly[monthlyCount++]=(uint16_t)i;continue;}
      // Holiday, awareness, and seasonal dates all share the specific-event tier.
      // Same-tier collisions share Schedule 1 instead of silently starving later events.
      if(specificCount<MAX_ACTIVE_TIER_EVENTS)specific[specificCount++]=(uint16_t)i;continue;
    }
    if(e.kind==EventKind::Holiday&&(cfg->leadDays||cfg->trailDays)&&eventEffectiveWindowActiveOn(i,l,cfg->leadDays,cfg->trailDays)){
      if(holidayWindowCount<MAX_ACTIVE_TIER_EVENTS)holidayWindows[holidayWindowCount++]=(uint16_t)i;
    }
  }

  size_t monthlyOrdinal=0,monthlyEligibleTotal=0;uint8_t forcedCoverageDay=0;
  if(monthlyCount)monthlyEligiblePosition(l,cfg,monthlyOrdinal,monthlyEligibleTotal,forcedCoverageDay);
  const bool forcedMonthlyCoverage=monthlyCount&&monthlyEligibleTotal==0&&forcedCoverageDay==(uint8_t)l.tm_mday&&(specificCount||holidayWindowCount);
  if(forcedMonthlyCoverage){
    // Extremely rare case: a whole calendar month is occupied by higher-priority
    // specific dates/windows. Reserve only the first third of the least-conflicted
    // Schedule-1 night for monthly coverage. Higher-priority scenes keep the final
    // two thirds and therefore remain the scene continued by Schedule 2.
    int elapsed=0,span=1;schedulePosition(l,cfg,elapsed,span);int monthlySpan=max(1,span/3);
    if(elapsed<monthlySpan){
      if(cfg->overlap==2)return combinedMonthlyTheme(monthly,monthlyCount);
      uint16_t pick=tierPickAt(monthly,monthlyCount,elapsed,monthlySpan);return applyEventOverrideByIndex(pick,themeFromEvent(pick));
    }
    int highElapsed=elapsed-monthlySpan,highSpan=max(1,span-monthlySpan);
    if(holidayWindowCount&&specificCount){
      // Window events get the first third of the remaining high-priority span;
      // exact specific events finish the night and continue through Schedule 2.
      int windowSpan=max(1,highSpan/3);
      if(highElapsed<windowSpan){uint16_t pick=tierPickAt(holidayWindows,holidayWindowCount,highElapsed,windowSpan);return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
      uint16_t pick=tierPickAt(specific,specificCount,highElapsed-windowSpan,max(1,highSpan-windowSpan));return applyEventOverrideByIndex(pick,themeFromEvent(pick));
    }
    if(specificCount){uint16_t pick=tierPickAt(specific,specificCount,highElapsed,highSpan);return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
    uint16_t pick=tierPickAt(holidayWindows,holidayWindowCount,highElapsed,highSpan);return applyEventOverrideByIndex(pick,themeFromEvent(pick));
  }

  if(specificCount){uint16_t pick=timedTierPick(specific,specificCount,l,cfg);return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
  if(holidayWindowCount){uint16_t pick=timedTierPick(holidayWindows,holidayWindowCount,l,cfg);return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
  if(monthlyCount){
    if(cfg->overlap==0){
      if(!monthlyEligibleTotal){uint16_t pick=monthly[0];return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
      if(monthlyEligibleTotal>=monthlyCount){uint16_t pick=monthly[monthlyOrdinal%monthlyCount];return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
      size_t start=(monthlyOrdinal*monthlyCount)/monthlyEligibleTotal,end=((monthlyOrdinal+1)*monthlyCount)/monthlyEligibleTotal;
      if(end<=start)end=min(monthlyCount,start+1);uint16_t pick=timedTierPick(monthly+start,end-start,l,cfg);return applyEventOverrideByIndex(pick,themeFromEvent(pick));
    }
    if(cfg->overlap==1){uint16_t pick=timedTierPick(monthly,monthlyCount,l,cfg);return applyEventOverrideByIndex(pick,themeFromEvent(pick));}
    return combinedMonthlyTheme(monthly,monthlyCount);
  }
  return normal;
}

String Scheduler::nextEventLabel(const tm& l) const{
  const int year=l.tm_year+1900,offset=localUtcOffsetMinutes(l);const uint32_t stateHash=enabledEventHash();struct NextCache{int year=-1,yday=-1,hour=-1,minute=-1,offset=99999;uint32_t stateHash=0;String value;};static NextCache c;if(c.year==year&&c.yday==l.tm_yday&&c.hour==l.tm_hour&&c.minute==l.tm_min&&c.offset==offset&&c.stateHash==stateHash)return c.value;tm copy=l;time_t now=mktime(&copy),best=0;int bi=-1;for(size_t i=0;i<EVENT_COUNT;i++){if(!eventStateEnabled(i)||!eventAllowedInActiveSchedule(i)||eventEffectiveUsesMonthTier(i))continue;for(int yy=year;yy<=year+1;yy++){time_t s=eventEffectiveStartEpoch(i,yy);if(s>now&&(!best||s<best)){best=s;bi=i;}}}String value="-";if(bi>=0){tm out{};localtime_r(&best,&out);value=String(EVENTS[bi].name)+" - "+eventEffectiveWhen(bi,out.tm_year+1900);}c.year=year;c.yday=l.tm_yday;c.hour=l.tm_hour;c.minute=l.tm_min;c.offset=offset;c.stateHash=stateHash;c.value=value;return c.value;
}
