#include "LevelSmokerState.h"
#include "ActiveWorldWire.h"
#define LAST_H__VIEW
#include "game.h"
#include "SMOKER.H"
#include "SmokerAttributeState.h"
#include "kernel/h/context.h"
#include "message/smokermsg.h"
#include "message/fountmsg.h"
#include <algorithm>
#include <climits>
#include <cmath>

bool ReadSelfEvent(SimulationContext* context, KR_ObjectID owner, int label, double& when) {
  KR_Event event[2];
  const int count = context->copyEvents(label,owner,event,2);
  when = 0;
  if (!count) return true;
  if (count != 1 || event[0].source != owner || event[0].destination != owner ||
      !std::isfinite(event[0].timeStamp) || event[0].timeStamp <= 0) return false;
  when = event[0].timeStamp;
  return true;
}

bool ReadSmokerCheckpoint(SimulationContext* context, Smoker& smoker, SmokerCheckpoint& e) {
  if (!smoker.m_attr || smoker.m_dynamicPublished) return false;
  const auto id = smoker.getObjectID();
  e.name = context->searchObject(id);
  e.attribute = context->searchObject(smoker.m_attr->getObjectID());
  e.x = smoker.m_position.x; e.y = smoker.m_position.y; e.z = smoker.m_position.z;
  e.start = smoker.m_startTime;
  e.brightness = smoker.m_brightness;
  e.visible = smoker.m_isVisible != 0;
  e.count = smoker.m_cnt;
  return ReadSelfEvent(context,id,sm_EV_MOVE,e.nextMove) &&
         ReadSelfEvent(context,id,sm_EV_REMOVE,e.removeTime) &&
         smoker.m_sendedMove == (e.nextMove > 0);
}

bool ApplySmokerCheckpoint(SimulationContext* context, Smoker& smoker, const SmokerCheckpoint& e) {
  const auto id = smoker.getObjectID();
  double removal = 0;
  if (!ReadSelfEvent(context,id,sm_EV_REMOVE,removal) || removal != e.removeTime) return false;
  smoker.m_isVisible = e.visible;
  smoker.m_cnt = e.count;
  smoker.m_brightness = e.brightness;
  smoker.m_sendedMove = e.nextMove > 0;
  if (smoker.m_sendedMove) {
    KR_Event next;
    next.init(sm_EV_MOVE,e.nextMove,id,id);
    smoker.issueEvent(next);
  }
  return true;
}

void WriteSmokerCheckpoint(active_world_wire::Writer& out, const SmokerCheckpoint& e) {
  out.PutString(e.name); out.PutString(e.attribute);
  out.PutDouble(e.x); out.PutDouble(e.y); out.PutDouble(e.z);
  out.PutDouble(e.start); out.PutDouble(e.brightness);
  out.PutDouble(e.nextMove); out.PutDouble(e.removeTime);
  out.PutU32(e.count); out.PutU32(e.visible ? 1 : 0);
}

bool DecodeSmokerCheckpoint(active_world_wire::Reader& in, SmokerCheckpoint& e) {
  const auto number = [&](double& value){ return in.GetDouble(&value) && std::isfinite(value); };
  std::uint32_t count,visible;
  if (!in.GetString(&e.name,false,MAX_SYMBOLIC_LENGHT-1) ||
      !in.GetString(&e.attribute,false,MAX_SYMBOLIC_LENGHT-1) ||
      !number(e.x) || !number(e.y) || !number(e.z) ||
      !number(e.start) || e.start < 0 || !number(e.brightness) ||
      !number(e.nextMove) || e.nextMove < 0 || !number(e.removeTime) || e.removeTime < 0 ||
      !in.GetU32(&count) || count > INT_MAX || !in.GetU32(&visible) || visible > 1) return false;
  e.count = static_cast<int>(count);
  e.visible = visible != 0;
  return true;
}

namespace {
std::vector<Smoker*> LevelSmokers(SimulationContext* context) {
  std::vector<KR_ObjectID> ids;
  g_arena.userFind("Smoker",[](KR_ObjectID id,void* arg) {
    static_cast<std::vector<KR_ObjectID>*>(arg)->push_back(id);
    return true;
  },&ids);
  std::sort(ids.begin(),ids.end(),[](auto a, auto b){ return a.id < b.id; });
  std::vector<Smoker*> result;
  for (const auto id : ids) {
    auto* object = dynamic_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(id,IUnknownIID)));
    if (object && !object->m_trainOwned) result.push_back(object);
  }
  return result;
}
constexpr std::uint32_t kMagic = 0x31454d53; // SME1
}

bool CaptureLevelSmokers(SimulationContext* context, std::vector<std::uint8_t>& payload) {
  std::vector<std::uint8_t> bytes;
  active_world_wire::Writer out(&bytes);
  const auto objects = LevelSmokers(context);
  out.PutU32(kMagic);
  out.PutU32(static_cast<std::uint32_t>(objects.size()));
  for (auto* object : objects) {
    SmokerCheckpoint e;
    if (!ReadSmokerCheckpoint(context,*object,e)) return false;
    WriteSmokerCheckpoint(out,e);
  }
  payload.swap(bytes);
  return true;
}

bool DecodeLevelSmokers(const std::vector<std::uint8_t>& payload, std::vector<SmokerCheckpoint>& rows) {
  active_world_wire::Reader in(payload,payload.size());
  std::uint32_t magic,count;
  if (!in.GetU32(&magic) || magic != kMagic || !in.GetU32(&count) || count > payload.size()/72) return false;
  std::vector<SmokerCheckpoint> decoded(count);
  for (auto& row : decoded)
    if (!DecodeSmokerCheckpoint(in,row)) return false;
  if (!in.AtEnd()) return false;
  rows.swap(decoded);
  return true;
}

void ClearLevelSmokers(SimulationContext* context) {
  for (auto* object : LevelSmokers(context)) context->removeObject(object->getObjectID());
}

bool RestoreLevelSmokers(SimulationContext* context, const std::vector<SmokerCheckpoint>& rows) {
  const auto table = g_arena.searchSeanceClassTable("Smoker");
  for (const auto& row : rows) {
    if (table == ct_NULLID || !context->isExist(row.attribute.c_str())) return false;
    KR_Event start;
    start.init(fou_EVCMD_START,row.start,g_arena.getObjectID(),KR_ObjectID::NUL());
    start.data.open(EDO_WRITE).putObjectID(context->searchObject(row.attribute.c_str()))
        .putDouble(row.x).putDouble(row.y).putDouble(row.z).close();
    const auto id = g_arena.newObject(table,row.name.c_str(),start);
    auto* object = dynamic_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(id,IUnknownIID)));
    if (!object || !object->m_attr || !ApplySmokerCheckpoint(context,*object,row)) return false;
  }
  return true;
}
