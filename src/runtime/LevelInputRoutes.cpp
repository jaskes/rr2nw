#include "LevelEventOrder.h"
#include "hardware.h"
#include "kernel/h/context.h"
#include "message/hardmsg.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
static_assert(MAX_RECIVERS==SLevelInputRoutes::maximumListeners);
constexpr unsigned kLabels[]={CTRL_SUBSCRIBE,CTRL_UNSUBSCRIBE,CTRL_DEL_SUBSCRIBE,
                              CTRL_SET_EXCLUSIVE,CTRL_SET_NORMAL};

bool IsRouteEvent(unsigned label) {
  return std::find(std::begin(kLabels),std::end(kLabels),label)!=std::end(kLabels);
}
bool IsMode(unsigned mode) {
  return mode==NORMAL || mode==EXCLUSIVE;
}
bool IsName(const std::string& name) {
  return !name.empty() && name.size()<MAX_SYMBOLIC_LENGHT && name.find('\0')==std::string::npos;
}
std::string OwnerName(SimulationContext& context, KR_ObjectID id) {
  const char* name=context.searchObject(id);
  if (!name || context.searchObject(name)!=id)
    throw std::runtime_error("input listener has no unique Arena owner");
  return name;
}
}

bool LevelInputRoutes_Valid(const SLevelInputRoutes& routes) {
  if (routes.listeners.size()>MAX_RECIVERS || routes.pending.size()>SLevelInputRoutes::maximumEvents ||
      (!routes.exclusiveOwner.empty() && !IsName(routes.exclusiveOwner))) return false;
  int previousSlot=-1;
  for (const auto& listener:routes.listeners) {
    if (listener.slot>=MAX_RECIVERS || int(listener.slot)<=previousSlot ||
        !IsMode(listener.mode) || !IsName(listener.owner)) return false;
    previousSlot=int(listener.slot);
  }
  for (const auto& event:routes.pending) {
    if (!IsRouteEvent(event.label) || !IsName(event.sender) || !std::isfinite(event.time) || event.time<.1)
      return false;
    if (event.label==CTRL_SUBSCRIBE || event.label==CTRL_UNSUBSCRIBE) {
      if (!IsName(event.listener)) return false;
    } else if (!event.listener.empty()) return false;
    if (event.label==CTRL_SUBSCRIBE ? !IsMode(event.mode) : event.mode!=0) return false;
  }
  return true;
}

SLevelInputRoutes LevelInputRoutes_Capture(SimulationContext& context) {
  SLevelInputRoutes routes;
  auto hardware=context.searchObject("Hardware");
  if (hardware.isNUL()) return routes;
  if (context.queryInterface(hardware,IUnknownIID)!=static_cast<KR_Object*>(&g_hardware))
    throw std::runtime_error("unexpected Arena input owner");
  routes.present=true;
  for (unsigned i=0;i<MAX_RECIVERS;++i) {
    const auto& slot=g_hardware.m_reciver[i];
    if (slot.type!=NOT_USED)
      routes.listeners.push_back({i,unsigned(slot.type),OwnerName(context,slot.id)});
  }
  if (g_hardware.m_exclusiveMode)
    routes.exclusiveOwner=OwnerName(context,g_hardware.m_exclusiveReciver);
  std::vector<KR_Event> events(context.eventCount());
  context.copyAllEvents(events.data(),int(events.size()));
  for (auto& event:events) {
    if (event.destination!=hardware || !IsRouteEvent(event.label)) continue;
    auto& saved=routes.pending.emplace_back();
    saved.time=event.timeStamp;
    saved.label=event.label;
    saved.sender=OwnerName(context,event.source);
    if (event.label==CTRL_SUBSCRIBE || event.label==CTRL_UNSUBSCRIBE) {
      const bool subscribe=event.label==CTRL_SUBSCRIBE;
      if (event.data.size()!=int(sizeof(KR_ObjectID)+(subscribe ? sizeof(int) : 0)))
        throw std::runtime_error("invalid input subscription payload");
      KR_ObjectID receiver;
      int mode=0;
      event.data.open(EDO_READ).getObjectID(receiver);
      if (subscribe) event.data.getInt(mode);
      event.data.close();
      saved.listener=OwnerName(context,receiver);
      saved.mode=mode;
    }
  }
  if (!LevelInputRoutes_Valid(routes)) throw std::runtime_error("invalid Arena input routes");
  return routes;
}

bool LevelInputRoutes_Restore(SimulationContext& context,const SLevelInputRoutes& routes) {
  if (!routes.present) return true;
  auto hardware=context.searchObject("Hardware");
  if (hardware.isNUL() || context.queryInterface(hardware,IUnknownIID)!=static_cast<KR_Object*>(&g_hardware) ||
      !LevelInputRoutes_Valid(routes)) return false;
  auto exclusive=routes.exclusiveOwner.empty() ? KR_ObjectID::NUL() : context.searchObject(routes.exclusiveOwner.c_str());
  if (!routes.exclusiveOwner.empty() && exclusive.isNUL()) return false;
  HardwareData::ReciverTag listeners[MAX_RECIVERS]{};
  for (auto& slot:listeners) slot.id=KR_ObjectID::NUL();
  for (const auto& saved:routes.listeners) {
    auto& slot=listeners[saved.slot];
    slot.type=saved.mode;
    slot.id=context.searchObject(saved.owner.c_str());
    if (slot.id.isNUL()) return false;
  }
  int capacity=context.eventFreeCount();
  for (auto label:kLabels) capacity+=context.copyEventsTo(label,hardware,nullptr,0);
  if (int(routes.pending.size())>capacity) return false;
  std::vector<KR_Event> events(routes.pending.size());
  for (std::size_t i=0;i<events.size();++i) {
    const auto& saved=routes.pending[i];
    auto& event=events[i];
    auto sender=context.searchObject(saved.sender.c_str());
    if (sender.isNUL()) return false;
    event.init(saved.label,saved.time,sender,hardware);
    if (!saved.listener.empty()) {
      auto receiver=context.searchObject(saved.listener.c_str());
      if (receiver.isNUL()) return false;
      event.data.open(EDO_WRITE).putObjectID(receiver);
      if (saved.label==CTRL_SUBSCRIBE) event.data.putInt(saved.mode);
      event.data.close();
    }
  }
  std::copy(std::begin(listeners),std::end(listeners),g_hardware.m_reciver);
  g_hardware.m_reciversNum=int(routes.listeners.size());
  g_hardware.m_exclusiveMode=!exclusive.isNUL();
  g_hardware.m_exclusiveReciver=exclusive;
  for (auto label:kLabels) context.removeEventsTo(label,hardware);
  for (auto it=events.rbegin();it!=events.rend();++it) context.addEvent(*it);
  return true;
}
