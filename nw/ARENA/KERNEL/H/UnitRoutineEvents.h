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
  if (event.label==unit_EV_GUARD_POST && data.remaining()==sizeof(int)+4*sizeof(double)) {
    int sequence=0;
    CFVector3 post;
    double radius=0;
    data.getInt(sequence).getDouble(post.x).getDouble(post.y).getDouble(post.z).getDouble(radius);
    if (sequence>0) context.movement->MoveTo(event.destination,sequence,post,radius,PointDuty::GuardPost);
  }
  if (event.label==unit_EV_LEAD_ROUTE && data.remaining()>int(2*sizeof(double))) {
    GuideSpacing spacing;
    data.getDouble(spacing.resumeWithin).getDouble(spacing.waitBeyond);
    const int count=data.remaining();
    char name[s_EventData::BUFF_SIZE];
    if (count>1 && count<=int(sizeof(name))) {
      data.get(name,count);
      if (std::memchr(name,0,count)==name+count-1 && context.isExist(name))
        context.movement->LeadAlongRoute(event.destination,context.searchObject(name),spacing);
    }
  }
  data.close();
}
