// Fountain.cpp is a CP866 archival source file. Keep it byte-identical while
// making its class-table registrars and explicit recovered linker anchor one
// indivisible object file.
#include "Fountain.cpp"

#include "FountainClassTableState.h"
#include "FountainSubjectState.h"
#include <algorithm>

void FountainClassTable_Link() {}

namespace {
Fountain* PortalBarrier(SimulationContext& context) {
  const auto id=context.searchObject("Portal.Arabesk");
  if (!context.isExist(id)) return nullptr;
  auto* object=static_cast<KR_Object*>(context.queryInterface(id,IUnknownIID));
  auto* fountain=dynamic_cast<Fountain*>(object);
  return fountain && fountain->m_attr && fountain->m_fountainAttrID==context.searchObject("Fount.Attr.Arab")
      ? fountain : nullptr;
}
}

bool FountainClassTable_CapturePortalArabesk(SimulationContext& context,SPortalFountain& state) {
  const auto* f=PortalBarrier(context);
  if (!f) return false;
  KR_Event move, branch;
  const auto id=f->getObjectID();
  if (context.copyEvents(fou_EVC_MOVING,id,&move,1)!=1 || move.destination!=id ||
      context.copyEvents(fou_EV_ADD_BRANCH,id,&branch,1)!=1 || branch.destination!=id) return false;
  state.position={f->m_fountainPosition.x,f->m_fountainPosition.y,f->m_fountainPosition.z};
  state.lastMove=f->m_prevTimeStamp; state.brightness=f->m_brightness; state.slipPeriod=f->m_addSlipPeriod;
  state.nextMove=move.timeStamp; state.nextBranch=branch.timeStamp;
  state.visible=f->m_isVisible; state.audible=f->m_audibleThisFrame;
  state.branches.clear();
  for (auto* b=f->m_branchList.m_next;b!=&f->m_branchList;b=b->m_next) {
    if (state.branches.size()>=Fountain::MAX_BRANCH) return false;
    const auto* colors=f->m_attr->m_color;
    int index=b->m_colorIndex;
    if (index<0) {
      const auto* match=std::find(colors,colors+AttributeFountain::MAX_COLOR,b->m_color);
      index=int(match-colors);
    }
    if (index>=AttributeFountain::MAX_COLOR) return false;
    state.branches.push_back({b->m_phase,b->xT,b->yT,b->zT,b->rA,b->rB,b->rC,b->m_timeOfLife,
        static_cast<unsigned>(index)});
  }
  return state.branches.size()==static_cast<unsigned>(f->m_branchCnt);
}

bool FountainClassTable_RestorePortalArabesk(SimulationContext& context,const SPortalFountain& state) {
  auto* f=PortalBarrier(context);
  if (!f || state.branches.size()>static_cast<unsigned>(f->m_attr->m_maxBranchCnt)) return false;
  auto available=static_cast<unsigned>(f->m_branchCnt);
  for (auto* node=Fountain::m_freeList;available<state.branches.size() && node;node=node->m_next) ++available;
  if (available<state.branches.size()) return false;
  for (const auto& b:state.branches) if (b.colorIndex>=AttributeFountain::MAX_COLOR) return false;
  const auto id=f->getObjectID();
  if (context.eventFreeCount()+context.copyEvents(fou_EVC_MOVING,id,nullptr,0)+
      context.copyEvents(fou_EV_ADD_BRANCH,id,nullptr,0)<2) return false;
  while (f->m_branchList.m_next!=&f->m_branchList) f->delBranch(f->m_branchList.m_next);
  for (auto it=state.branches.rbegin();it!=state.branches.rend();++it) {
    auto* b=f->addBranch(); // Allocates a list node without consuming gameplay RNG.
    b->m_phase=it->phase; b->xT=it->xVelocity; b->yT=it->yVelocity; b->zT=it->zVelocity;
    b->rA=it->radiusA; b->rB=it->radiusB; b->rC=it->radiusC; b->m_timeOfLife=it->lifetime;
    b->m_colorIndex=int(it->colorIndex);
    b->m_color=f->m_attr->m_color[it->colorIndex];
  }
  f->m_fountainPosition=CFVector3(state.position[0],state.position[1],state.position[2]);
  f->m_prevTimeStamp=state.lastMove; f->m_brightness=state.brightness; f->m_addSlipPeriod=state.slipPeriod;
  f->m_isVisible=state.visible; f->m_audibleThisFrame=state.audible;
  context.removeEvent(fou_EVC_MOVING,id);
  context.removeEvent(fou_EV_ADD_BRANCH,id);
  context.addEvent(KR_Event(fou_EVC_MOVING,state.nextMove,id,id));
  context.addEvent(KR_Event(fou_EV_ADD_BRANCH,state.nextBranch,id,id));
  return true;
}

bool FountainClassTable_EnsurePortalArabesk(SimulationContext *context,
                                            double timeStamp) {
  if (context == 0 || g_arena.getContext() != context)
    return false;
  if (context->isExist("Portal.Arabesk"))
    return true;
  const ct_ClassTableID table =
      g_arena.searchSeanceClassTable("Fountain");
  if (table == ct_NULLID || !context->isExist("Fount.Attr.Arab"))
    return false;

  const KR_ObjectID attribute = context->searchObject("Fount.Attr.Arab");
  KR_ObjectID object =
      g_arena.newObject(table, "Portal.Arabesk");
  if (object.isNUL())
    return false;
  if (!FountainSubjectState_PrepareNewObject(context, object)) {
    context->removeObject(object);
    return false;
  }

  KR_Event event;
  event.label = fou_EVCMD_START;
  event.source = g_arena.getObjectID();
  event.destination = object;
  event.timeStamp = timeStamp < 0.1 ? 0.1 : timeStamp;
  event.data.open(EDO_WRITE)
      .putObjectID(attribute)
      .putDouble(2514.84)
      .putDouble(63.1582)
      .putDouble(-2306.53)
      .close();
  context->sendEventNow(event);
  return context->isExist("Portal.Arabesk");
}
