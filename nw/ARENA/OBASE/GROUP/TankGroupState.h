#ifndef RR2NW_TANK_GROUP_STATE_H
#define RR2NW_TANK_GROUP_STATE_H

#include "kernel/h/krtypes.h"

#include <vector>

class SimulationContext;

struct STankGroupSchedulerProbeSummary
{
    int findEnemyCycles;
    int movingCycles;
};

void TankGroupState_Link();
int TankGroupState_LiveCount(SimulationContext *context);
int TankGroupState_MemberCount(SimulationContext *context,
                               const KR_ObjectID &group);
bool TankGroupState_HasMember(SimulationContext *context,
                              const KR_ObjectID &group,
                              const KR_ObjectID &member);
KR_ObjectID TankGroupState_Commander(SimulationContext *context,
                                     const KR_ObjectID &group);
unsigned long long TankGroupState_Fingerprint(SimulationContext *context);
bool TankGroupState_StableRoundTrip(SimulationContext *context,
                                    const KR_ObjectID &group);
bool TankGroupState_CaptureStable(
    SimulationContext *context, std::vector<unsigned char> *bytes);
bool TankGroupState_ValidateStable(
    const std::vector<unsigned char> &bytes);
bool TankGroupState_MatchesStable(
    SimulationContext *context, const std::vector<unsigned char> &bytes);
bool TankGroupState_CreateStableOwners(
    SimulationContext *context, const std::vector<unsigned char> &bytes,
    std::vector<KR_ObjectID> *created);
bool TankGroupState_CollectObsoleteOwners(
    SimulationContext *context, const std::vector<unsigned char> &target,
    std::vector<KR_ObjectID> *obsolete);
bool TankGroupState_ApplyStableReferences(
    SimulationContext *context, const std::vector<unsigned char> &bytes);
void TankGroupState_RemoveStableOwners(
    SimulationContext *context, std::vector<KR_ObjectID> *created);
bool TankGroupState_ProbeScheduler(
    SimulationContext *context, const KR_ObjectID &group, double timeStamp,
    STankGroupSchedulerProbeSummary *summary);

#endif
