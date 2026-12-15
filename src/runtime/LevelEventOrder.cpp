#include "LevelEventOrder.h"
#include "kernel/h/context.h"
#include "message/strgmsg.h"
#include "message/unitmsg.h"
#include "message/vehicleMsg.h"
#include "storage/h/subject.h"
#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <numeric>
#include <stdexcept>
#include <string>
#include <tuple>

bool PlayerButtonRepeats_Valid(const std::vector<SPlayerButtonRepeat>& repeats) {
  if (repeats.size()>2) return false;
  for (const auto& e:repeats) if (!std::isfinite(e.time) || e.time<.1) return false;
  return repeats.size()<2 || (repeats[0].primary!=repeats[1].primary && repeats[0].time<=repeats[1].time);
}

namespace {
using Owner = std::pair<std::string,long>;
using EventKey = std::tuple<int,Owner,Owner>;

KR_ObjectID RemovalTarget(KR_Event& event) {
  if (event.data.size()!=sizeof(KR_ObjectID))
    throw std::runtime_error("invalid Storage deletion payload");
  KR_ObjectID target;
  event.data.open(EDO_READ).getObjectID(target).close();
  return target;
}

struct NamedInstances {
  SimulationContext& context;
  const std::string& name;
  std::vector<KR_ObjectID> ids;
  static bool Collect(KR_ObjectID id,void* user) {
    auto& roster=*static_cast<NamedInstances*>(user);
    const char* name=roster.context.searchObject(id);
    if (name && name==roster.name) roster.ids.push_back(id);
    return true;
  }
  NamedInstances(SimulationContext& context,const std::string& table,const std::string& name)
      :context(context),name(name) {
    g_arena.userFind(table.c_str(),Collect,this);
    std::sort(ids.begin(),ids.end(),[](auto a,auto b){return a.id<b.id;});
  }
};

SLevelEventRecipient DescribeRecipient(SimulationContext& context,KR_ObjectID target,double time) {
  const auto* obj=static_cast<KR_Object*>(context.queryInterface(target,IUnknownIID));
  const char* name=context.searchObject(target);
  if (!obj || !obj->m_tableName || !name) throw std::runtime_error("scheduled action has no named recipient");
  SLevelEventRecipient timer{time,obj->m_tableName,name,0};
  NamedInstances roster(context,timer.table,timer.name);
  const auto found=std::find(roster.ids.begin(),roster.ids.end(),target);
  if (found==roster.ids.end()) throw std::runtime_error("scheduled recipient is outside its Arena roster");
  timer.ordinal=static_cast<unsigned>(found-roster.ids.begin());
  return timer;
}

bool RestoreRemovals(SimulationContext& context,const std::vector<SLevelEventRecipient>& saved) {
  const auto storage=g_arena.getObjectID();
  if (!context.isExist(storage)) return false;
  std::vector<KR_ObjectID> targets;
  for (const auto& timer:saved) {
    NamedInstances roster(context,timer.table,timer.name);
    if (timer.ordinal>=roster.ids.size()) return false;
    targets.push_back(roster.ids[timer.ordinal]);
  }
  if (int(saved.size())>context.eventFreeCount()+context.copyEventsTo(STORAGE_DEL_OBJECT_AFTER_TIME,storage,nullptr,0))
    return false;
  context.removeEventsTo(STORAGE_DEL_OBJECT_AFTER_TIME,storage);
  // addEvent puts a new equal-time entry at the front.
  for (auto i=targets.size();i>0;--i) g_arena.delObject(targets[i-1],saved[i-1].time);
  return true;
}

bool RestoreRoutines(SimulationContext& context,const std::vector<SLevelRoutineEvent>& saved) {
  std::vector<KR_Event> pending(context.eventCount());
  context.copyAllEvents(pending.data(),int(pending.size()));
  pending.erase(std::remove_if(pending.begin(),pending.end(),[](const auto& e){return !IsUnitRoutineEvent(e.label);}),pending.end());
  if (saved.size()>pending.size()+context.eventFreeCount()) return false;
  std::vector<KR_Event> commands;
  for (const auto& item:saved) {
    const auto& target=item.recipient;
    NamedInstances roster(context,target.table,target.name);
    if (target.ordinal>=roster.ids.size() || !IsUnitRoutineEvent(item.label) || item.data.empty() ||
        item.data.size()>s_EventData::BUFF_SIZE) return false;
    auto& e=commands.emplace_back(item.label,target.time,g_arena.getObjectID(),roster.ids[target.ordinal]);
    e.data.open(EDO_WRITE).put(item.data.data(),int(item.data.size())).close();
  }
  for (const auto& e:pending) context.removeEventsTo(e.label,e.destination);
  for (auto it=commands.rbegin();it!=commands.rend();++it) context.addEvent(*it);
  return true;
}

std::vector<KR_Event> PlayerContacts(SimulationContext& context,KR_ObjectID player) {
  std::vector<KR_Event> pending(context.copyEvents(t_EV_ONCOLLISION,player,nullptr,0));
  context.copyEvents(t_EV_ONCOLLISION,player,pending.data(),int(pending.size()));
  return pending;
}

bool ReplacePlayerContacts(SimulationContext& context,KR_ObjectID player,const std::vector<KR_Event>& contacts) {
  const auto available=context.eventFreeCount()+context.copyEvents(t_EV_ONCOLLISION,player,nullptr,0);
  if (contacts.size()>static_cast<std::size_t>(available)) return false;
  context.removeEvent(t_EV_ONCOLLISION,player);
  for (auto it=contacts.rbegin();it!=contacts.rend();++it) context.addEvent(*it);
  return true;
}

std::vector<SPlayerButtonRepeat> PlayerRepeats(SimulationContext& context,KR_ObjectID player) {
  KR_Event events[2];
  const int count=context.copyEventsTo(EV_VEHICLE_FIRE,player,events,2);
  if (count<0 || count>2) throw std::runtime_error("invalid number of player button repeats");
  std::vector<SPlayerButtonRepeat> repeats;
  for (int i=0;i<count;++i) {
    auto& event=events[i];
    if (event.data.size()!=sizeof(int) || (event.source!=player && event.source!=context.searchObject("Hardware")))
      throw std::runtime_error("invalid player button repeat");
    int primary;
    event.data.open(EDO_READ).getInt(primary).close();
    if (primary!=0 && primary!=1) throw std::runtime_error("invalid player button");
    repeats.push_back({event.timeStamp,primary!=0,bool(event.source==player)});
  }
  return repeats;
}

bool ReplacePlayerRepeats(SimulationContext& context,KR_ObjectID player,const std::vector<SPlayerButtonRepeat>& repeats) {
  auto hardware=context.searchObject("Hardware");
  const int available=context.eventFreeCount()+context.copyEventsTo(EV_VEHICLE_FIRE,player,nullptr,0);
  if (hardware.isNUL() || !PlayerButtonRepeats_Valid(repeats) || int(repeats.size())>available) return false;
  context.removeEventsTo(EV_VEHICLE_FIRE,player);
  // Insertion precedes other events with the same timestamp. Preserve the
  // original order even when both repeats have identical scheduler keys.
  for (auto it=repeats.rbegin();it!=repeats.rend();++it) {
    KR_Event e(EV_VEHICLE_FIRE,it->time,it->fromPlayer ? player : hardware,player);
    e.data.open(EDO_WRITE).putInt(it->primary ? 1 : 0).close();
    context.addEvent(e);
  }
  return true;
}

struct QueueOrder {
  SLevelEventOrder saved;
  std::vector<int> slots;
  std::vector<int> canonical;
  std::vector<int> groupEnds;
  int queueSize = 0;
};

void HashNumber(std::uint64_t& hash, std::uint64_t value) {
  for (unsigned i=0; i<8; ++i, value>>=8)
    hash = (hash ^ (value & 255)) * 1099511628211ull;
}
void HashOwner(std::uint64_t& hash, const Owner& owner) {
  HashNumber(hash,owner.first.size());
  for (unsigned char c : owner.first) hash = (hash ^ c) * 1099511628211ull;
  HashNumber(hash,owner.second);
}

QueueOrder Inspect(SimulationContext& context) {
  QueueOrder order;
  order.queueSize = context.eventCount();
  std::vector<KR_Event> events(order.queueSize);
  context.copyAllEvents(events.data(),order.queueSize);
  std::vector<bool> relevant(order.queueSize);
  const auto storage=g_arena.getObjectID();
  for (int i=0;i<order.queueSize;++i) {
    auto& event=events[i];
    relevant[i]=context.isExist(event.destination)!=0;
    if (relevant[i] && IsUnitRoutineEvent(event.label)) {
      // Routine commands have an explicit recipient and companion. Their
      // issuer does not participate in dispatch; canonicalize it for tie order.
      event.source=storage;
      auto& saved=order.saved.routines.emplace_back();
      saved.recipient=DescribeRecipient(context,event.destination,event.timeStamp);
      saved.label=event.label;
      saved.data.resize(event.data.size());
      event.data.open(EDO_READ).get(saved.data.data(),int(saved.data.size())).close();
    }
    if (event.label!=STORAGE_DEL_OBJECT_AFTER_TIME || event.destination!=storage) continue;
    const auto target=RemovalTarget(event);
    relevant[i]=context.isExist(target)!=0;
    if (relevant[i]) order.saved.removals.push_back(DescribeRecipient(context,target,event.timeStamp));
  }
  for (int first=0, end; first<order.queueSize; first=end) {
    end=first+1;
    while (end<order.queueSize && events[end].timeStamp==events[first].timeStamp) ++end;
    if (end-first<2) continue;
    std::vector<int> live;
    for (int i=first; i<end; ++i)
      if (relevant[i]) live.push_back(i);
    if (live.size()<2) continue;

    // Saved Arena families restore duplicate symbolic names in instance
    // order. Only the ordinal leaves the process, never an Arena object ID.
    std::map<std::string,std::vector<long>> ids;
    const auto owner=[&](KR_ObjectID id) -> Owner {
      const char* name=context.searchObject(id);
      return {name ? name : "",name ? id.id : 0};
    };
    std::vector<EventKey> keys;
    for (int i : live) {
      auto source=owner(events[i].source), destination=owner(events[i].destination);
      ids[source.first].push_back(source.second);
      ids[destination.first].push_back(destination.second);
      keys.emplace_back(events[i].label,source,destination);
    }
    for (auto& [name,values] : ids) {
      std::sort(values.begin(),values.end());
      values.erase(std::unique(values.begin(),values.end()),values.end());
    }
    const auto ordinal=[&](Owner& o) {
      const auto& values=ids.at(o.first);
      o.second=static_cast<long>(std::lower_bound(values.begin(),values.end(),o.second)-values.begin());
    };
    for (auto& [label,src,dest] : keys) { ordinal(src); ordinal(dest); }
    std::vector<int> sorted(live.size());
    std::iota(sorted.begin(),sorted.end(),0);
    std::stable_sort(sorted.begin(),sorted.end(),[&](int a,int b){return keys[a]<keys[b];});
    std::uint64_t timeBits;
    std::memcpy(&timeBits,&events[first].timeStamp,sizeof(timeBits));
    auto& hash=order.saved.identity;
    HashNumber(hash,timeBits); HashNumber(hash,live.size());
    const auto start=order.slots.size();
    order.saved.ranks.resize(start+live.size());
    for (unsigned rank=0; rank<sorted.size(); ++rank) {
      const auto offset=sorted[rank];
      const auto& [label,src,dest]=keys[offset];
      HashNumber(hash,label); HashOwner(hash,src); HashOwner(hash,dest);
      order.canonical.push_back(live[offset]);
      order.saved.ranks[start+offset]=rank;
    }
    order.slots.insert(order.slots.end(),live.begin(),live.end());
    order.groupEnds.push_back(static_cast<int>(order.slots.size()));
  }
  return order;
}
}

SLevelEventOrder LevelEventOrder_Capture(SimulationContext& context) {
  auto order=Inspect(context).saved;
  order.input=LevelInputRoutes_Capture(context);
  if (order.input.present && context.isExist("Vehicle.Default")) {
    order.hasPlayerContacts=true;
    const auto player=context.searchObject("Vehicle.Default");
    order.playerRepeats=PlayerRepeats(context,player);
    for (auto& event:PlayerContacts(context,player)) {
      if (!context.isExist(event.destination)) continue;
      KR_ObjectID collider;
      if (event.data.size()!=sizeof(collider)) throw std::runtime_error("invalid player collision payload");
      event.data.open(EDO_READ).getObjectID(collider).close();
      if (collider!=player) throw std::runtime_error("unexpected player collision source");
      order.playerContacts.push_back(DescribeRecipient(context,event.destination,event.timeStamp));
    }
  }
  return order;
}

bool LevelEventOrder_Restore(SimulationContext& context,const SLevelEventOrder& saved) {
  if (!LevelInputRoutes_Restore(context,saved.input)) return false;
  if (!RestoreRemovals(context,saved.removals)) return false;
  if (!RestoreRoutines(context,saved.routines)) return false;
  if (saved.hasPlayerContacts) {
    if (!context.isExist("Vehicle.Default")) return false;
    const auto player=context.searchObject("Vehicle.Default");
    std::vector<KR_Event> contacts;
    for (const auto& target:saved.playerContacts) {
      NamedInstances roster(context,target.table,target.name);
      if (target.ordinal>=roster.ids.size()) return false;
      auto& event=contacts.emplace_back(t_EV_ONCOLLISION,target.time,player,roster.ids[target.ordinal]);
      event.data.open(EDO_WRITE).putObjectID(player).close();
    }
    if (!ReplacePlayerContacts(context,player,contacts) ||
        !ReplacePlayerRepeats(context,player,saved.playerRepeats)) return false;
  }
  const auto order=Inspect(context);
  if (saved.identity!=order.saved.identity || saved.ranks.size()!=order.slots.size()) return false;
  if (saved.ranks==order.saved.ranks) return true;
  std::vector<int> sequence(order.queueSize);
  std::iota(sequence.begin(),sequence.end(),0);
  int first=0;
  for (int end : order.groupEnds) {
    for (int i=first; i<end; ++i) {
      if (saved.ranks[i]>=static_cast<unsigned>(end-first)) return false;
      sequence[order.slots[i]]=order.canonical[first+saved.ranks[i]];
    }
    first=end;
  }
  return context.reorderSimultaneousEvents(sequence.data(),order.queueSize);
}
