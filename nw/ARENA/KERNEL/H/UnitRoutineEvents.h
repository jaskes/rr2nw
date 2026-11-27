#pragma once
#include "kernel/h/ArenaMovement.h"
#include "kernel/h/context.h"
#include "message/unitmsg.h"
#include "graph.h"
#include <cstring>

// Shared by People and Tank. Resolve the companion name at event delivery;
// a saved mission can reconstruct Arena object IDs before dispatching it.
inline void ReceiveUnitRoutine(SimulationContext& context,KR_Event& event) {
  if (!context.movement || !context.movement->Owns(event.destination)) return;
  auto& data=event.data.open(EDO_READ);
  if ((event.label==unit_EV_GUARD_POST || event.label==unit_EV_MOVE_TO) && data.remaining()==sizeof(int)+4*sizeof(double)) {
    int sequence=0;
    CFVector3 post;
    double radius=0;
    data.getInt(sequence).getDouble(post.x).getDouble(post.y).getDouble(post.z).getDouble(radius);
    const auto duty=event.label==unit_EV_GUARD_POST ? PointDuty::GuardPost : PointDuty::MoveTo;
    if (sequence>0) context.movement->MoveTo(event.destination,sequence,post,radius,duty);
  }
  const bool lead=event.label==unit_EV_LEAD_ROUTE && data.remaining()>int(2*sizeof(double));
  const bool follow=event.label==unit_EV_FOLLOW_UNIT && data.remaining()>int(sizeof(int)+sizeof(double));
  if (lead || follow) {
    GuideSpacing spacing{};
    int sequence=0;
    double clearance=0;
    if (lead) data.getDouble(spacing.resumeWithin).getDouble(spacing.waitBeyond);
    else data.getInt(sequence).getDouble(clearance);
    const int count=data.remaining();
    char name[s_EventData::BUFF_SIZE];
    if (count>1 && count<=int(sizeof(name))) {
      data.get(name,count);
      if (std::memchr(name,0,count)==name+count-1 && context.isExist(name)) {
        const auto partner=context.searchObject(name);
        if (lead) context.movement->LeadAlongRoute(event.destination,partner,spacing);
        else if (sequence>0) context.movement->FollowUnit(event.destination,sequence,partner,clearance);
      }
    }
  }
  data.close();
}
