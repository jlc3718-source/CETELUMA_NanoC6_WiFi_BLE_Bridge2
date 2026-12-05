#pragma once
#include <stdint.h>

// One radio owner at a time. A handoff may take several loop ticks; neither
// system may emit commands while the old transport drains and disconnects.
// Persistence is performed only after the previous owner is fully stopped.
enum class LightingSystem : uint8_t { Old=0, New=1 };
class LightingOwnership {
 public:
  explicit LightingOwnership(LightingSystem saved=LightingSystem::Old):active_(saved),desired_(saved){}
  LightingSystem active()const{return active_;}
  LightingSystem desired()const{return desired_;}
  bool switching()const{return switching_;}
  bool permits(LightingSystem who)const{return !switching_&&active_==who;}
  // Reject overlapping or contradictory handoff requests while draining.
  bool request(LightingSystem next){
    if(next!=LightingSystem::Old&&next!=LightingSystem::New)return false;
    if(switching_)return next==desired_;
    if(next==active_)return true;
    desired_=next;switching_=true;return true;
  }
  // Call only after all prior connections, scans, writes and worker results
  // are drained. save must verify the new persistent owner before starting it.
  template<class Save> bool complete(bool drained,Save save){
    if(!switching_||!drained)return false;
    if(!save(desired_)){desired_=active_;switching_=false;return false;}
    active_=desired_;switching_=false;return true;
  }
 private:
  LightingSystem active_,desired_;
  bool switching_=false;
};
