#include "TrainState.h"
#include "ActiveWorldWire.h"
#include "kernel/h/context.h"
#include <algorithm>
#include <cmath>
#include <set>
#include <climits>
#include <utility>

namespace {
constexpr std::uint32_t kMagic = 0x314e5254; // TRN1

bool ValidConsists(const std::vector<TrainSectionState>& records) {
  std::map<std::string,const TrainSectionState*> owners;
  std::set<std::string> followers;
  for (const auto& row : records) {
    if (!owners.emplace(row.name,&row).second ||
        (!row.child.empty() && !followers.insert(row.child).second)) return false;
  }
  std::size_t reached = 0;
  for (const auto& row : records) {
    if (followers.count(row.name)) continue;
    if (row.nextMove <= row.lastMove) return false;
    const TrainSectionState* link = &row;
    for (;;) {
      ++reached;
      if (link->child.empty()) break;
      const auto next = owners.find(link->child);
      if (next == owners.end() || next->second->route != row.route ||
          next->second->geometry != row.geometry || next->second->nextMove != 0) return false;
      link = next->second;
    }
  }
  return reached == records.size();
}
}

bool CaptureTrainState(SimulationContext* context, std::vector<std::uint8_t>& bytes) {
  std::vector<TrainSectionState> records;
  if (!ReadTrainSections(context, records) || !ValidConsists(records)) return false;
  std::vector<std::uint8_t> payload;
  active_world_wire::Writer w(&payload);
  w.PutU32(kMagic);
  w.PutU32(static_cast<std::uint32_t>(records.size()));
  for (const auto& r : records) {
    w.PutString(r.name); w.PutString(r.attribute); w.PutString(r.route);
    w.PutString(r.commander); w.PutString(r.child); w.PutU64(r.geometry);
    w.PutDouble(r.distance); w.PutDouble(r.wait); w.PutDouble(r.health);
    w.PutDouble(r.gap); w.PutDouble(r.lastMove); w.PutDouble(r.nextMove);
    w.PutU32(static_cast<std::uint32_t>(r.pauses.size()));
    for (const auto& pause : r.pauses) {
      w.PutU32(pause.first); w.PutDouble(pause.second);
    }
    w.PutU32(static_cast<std::uint32_t>(r.emitters.size()));
    for (const auto& e : r.emitters) {
      WriteSmokerCheckpoint(w,e);
    }
  }
  bytes.swap(payload);
  return true;
}

bool DecodeTrainState(const std::vector<std::uint8_t>& bytes, std::vector<TrainSectionState>& records) {
  active_world_wire::Reader in(bytes,bytes.size());
  std::uint32_t magic, count;
  if (!in.GetU32(&magic) || magic != kMagic || !in.GetU32(&count) || count > bytes.size()/84) return false;
  std::vector<TrainSectionState> decoded;
  auto name = [&](std::string& s, bool optional = false) {
    return in.GetString(&s, optional, MAX_SYMBOLIC_LENGHT-1);
  };
  auto number = [&](double& n) { return in.GetDouble(&n) && std::isfinite(n); };
  for (std::uint32_t i=0; i<count; ++i) {
    TrainSectionState r;
    if (!name(r.name) || !name(r.attribute) || !name(r.route) || !name(r.commander,true) || !name(r.child,true) ||
        !in.GetU64(&r.geometry) || !r.geometry || !number(r.distance) || r.distance<0 ||
        !number(r.wait) || r.wait<0 || !number(r.health) || r.health<=0 || !number(r.gap) || r.gap<0 ||
        !number(r.lastMove) || r.lastMove<0 || !number(r.nextMove) || r.nextMove<0 ||
        (!decoded.empty() && decoded.back().name >= r.name)) return false;
    std::uint32_t pauses;
    if (!in.GetU32(&pauses) || pauses > bytes.size()/12) return false;
    for (std::uint32_t j=0; j<pauses; ++j) {
      std::uint32_t node;
      double seconds;
      if (!in.GetU32(&node) || node > INT_MAX || !number(seconds) || seconds<=0 ||
          (!r.pauses.empty() && node <= static_cast<unsigned>(r.pauses.rbegin()->first))) return false;
      r.pauses.emplace(static_cast<int>(node),seconds);
    }
    std::uint32_t emitters;
    if (!in.GetU32(&emitters) || emitters > 4) return false;
    for (std::uint32_t j=0; j<emitters; ++j) {
      SmokerCheckpoint e;
      if (!DecodeSmokerCheckpoint(in,e)) return false;
      r.emitters.push_back(std::move(e));
    }
    decoded.push_back(std::move(r));
  }
  if (!in.AtEnd() || !ValidConsists(decoded)) return false;
  records.swap(decoded);
  return true;
}
