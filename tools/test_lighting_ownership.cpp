#include "LightingOwnership.h"
#include <assert.h>
#include <stdio.h>
int main(){
 LightingOwnership gate;
 int saves=0;LightingSystem persisted=LightingSystem::Old;
 auto save=[&](LightingSystem s){++saves;persisted=s;return true;};
 assert(gate.permits(LightingSystem::Old)&&!gate.permits(LightingSystem::New));
 assert(gate.request(LightingSystem::New)&&gate.switching());
 assert(!gate.permits(LightingSystem::Old)&&!gate.permits(LightingSystem::New));
 assert(gate.request(LightingSystem::New)&&!gate.request(LightingSystem::Old));
 assert(!gate.complete(false,save)&&saves==0);
 assert(gate.complete(true,save)&&saves==1&&persisted==LightingSystem::New);
 assert(gate.permits(LightingSystem::New)&&!gate.permits(LightingSystem::Old));
 LightingOwnership reboot(persisted);assert(reboot.permits(LightingSystem::New));
 assert(gate.request(LightingSystem::Old));
 assert(!gate.complete(true,[](LightingSystem){return false;}));
 assert(gate.permits(LightingSystem::New)&&!gate.permits(LightingSystem::Old));
 assert(gate.request(LightingSystem::Old)&&gate.complete(true,save)&&saves==2);
 assert(gate.permits(LightingSystem::Old)&&!gate.permits(LightingSystem::New));
 puts("Lighting ownership: exclusive modes, draining, persistence and reboot passed");
}
