#include "LegacyUnitProfilesInternal.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iomanip>
#include <limits>
#include <ostream>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"
#include "kernel/h/context.h"
#include "storage/h/attr.h"
#include "storage/h/subject.h"

namespace rr2nw::physics {
namespace {
void Require(bool condition, const std::string& message) {
  if (!condition) throw std::runtime_error("legacy unit profile: " + message);
}
bool Finite(Point3 p) {
  return std::isfinite(p.x) && std::isfinite(p.y) && std::isfinite(p.z);
}
double Dot(Point3 a, Point3 b) { return a.x*b.x + a.y*b.y + a.z*b.z; }
Point3 Cross(Point3 a, Point3 b) {
  return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
struct Owner { KR_ObjectID id; std::string name; };
struct Roster { SimulationContext* context; std::vector<Owner> owners; };
bool Collect(KR_ObjectID id, void* data) {
  auto& roster = *static_cast<Roster*>(data);
  const char* name = roster.context->searchObject(id);
  Require(name && *name, "unnamed owner in supported class table");
  roster.owners.push_back({id, name});
  return true;
}
std::vector<Owner> TableRoster(SimulationContext& context,const char* tableName) {
  const auto table = g_arena.searchSeanceClassTable(tableName);
  Roster roster{&context, {}};
  if (table != ct_NULLID) g_arena.userFind(table, Collect, &roster);
  // The allocator's current ID only breaks ties inside this observation. It is
  // never used as a persistent identity across world reconstruction.
  std::sort(roster.owners.begin(), roster.owners.end(), [](const Owner& a, const Owner& b) {
    return a.name != b.name ? a.name < b.name : a.id.id < b.id.id;
  });
  return roster.owners;
}
void PrintPoint(std::ostream& out, Point3 point) {
  out << point.x << ',' << point.y << ',' << point.z;
}
}  // namespace

double LegacySourceValue(const LegacyUnitProfile& source,const char* field) {
  const LegacySourceNumber* found=nullptr;
  for (const auto& number:source.numbers) if (number.name==field) {
    if (found) throw std::runtime_error("duplicate movement field "+source.attribute+"/"+field);
    found=&number;
  }
  if (!found) throw std::runtime_error("missing movement field "+source.attribute+"/"+field);
  return found->value;
}

const char* LegacyUnitFamilyName(LegacyUnitFamily family) {
  switch (family) {
    case LegacyUnitFamily::People: return "People";
    case LegacyUnitFamily::Tank: return "Tank";
    case LegacyUnitFamily::Vehicle: return "Vehicle";
    case LegacyUnitFamily::Taxi: return "Taxi";
  }
  throw std::invalid_argument("legacy unit profile: unknown physical family");
}

Point3 LegacyModelToPhysicsLocal(Point3 point) {
  Require(Finite(point), "nonfinite model-space point");
  return {-point.x, point.y, -point.z};
}

namespace legacy_profiles {
ct_Attribute& Attribute(SimulationContext& context, const std::string& name) {
  Require(!name.empty() && context.isExist(name.c_str()), "missing attribute " + name);
  auto* object = static_cast<KR_Object*>(
      context.queryInterface(context.searchObject(name.c_str()), IUnknownIID));
  auto* attribute = dynamic_cast<ct_Attribute*>(object);
  Require(attribute != nullptr, "object is not an attribute: " + name);
  return *attribute;
}
void Add(LegacyUnitProfile& profile, const char* name, double value) {
  Require(std::isfinite(value), profile.key.name + "/" + name + " is nonfinite");
  for (const auto& field : profile.numbers)
    Require(field.name != name, profile.key.name + "/" + name + " is duplicated");
  profile.numbers.push_back({name, value});
}
void ReadNumbers(LegacyUnitProfile& profile, ct_Attribute& attribute,
                 const std::vector<const char*>& integers,
                 const std::vector<const char*>& reals) {
  for (const auto* name : integers) {
    Require(attribute.searchItem(name) != nullptr, profile.attribute + "/" + name + " missing");
    Add(profile, name, attribute.get_int(name));
  }
  for (const auto* name : reals) {
    Require(attribute.searchItem(name) != nullptr, profile.attribute + "/" + name + " missing");
    Add(profile, name, attribute.get_double(name));
  }
}
void Geometry(LegacyUnitProfile& profile, CViewObjectModel* model) {
  Require(model != nullptr, profile.key.name + " has no resolved model");
  LegacyModelBounds result;
  result.minimum = {std::numeric_limits<double>::infinity(),
                    std::numeric_limits<double>::infinity(),
                    std::numeric_limits<double>::infinity()};
  result.maximum = {-result.minimum.x, -result.minimum.y, -result.minimum.z};
  result.vertexFingerprint = 14695981039346656037ull;
  for (int set = 0; set < model->NumBaseSets(); ++set) {
    auto& baseSet = model->BaseSet(set);
    Require(baseSet.NumBases() > 0, profile.key.name + " has an empty model reduction set");
    auto& base = baseSet.Base(0);
    if (set==0) result.firstBaseBodies=base.NumBodies();
    for (int vertex = 0; vertex < base.NumVertices(); ++vertex) {
      const auto point = Point(base.GetVertex(vertex));
      Require(Finite(point), profile.key.name + " has nonfinite model vertex");
      Require(result.vertices < 1000000u, profile.key.name + " exceeds model vertex bound");
      result.minimum = {(std::min)(result.minimum.x, point.x),
                        (std::min)(result.minimum.y, point.y),
                        (std::min)(result.minimum.z, point.z)};
      result.maximum = {(std::max)(result.maximum.x, point.x),
                        (std::max)(result.maximum.y, point.y),
                        (std::max)(result.maximum.z, point.z)};
      for (const double coordinate : {point.x, point.y, point.z}) {
        std::uint64_t bits = 0;
        static_assert(sizeof(bits) == sizeof(coordinate), "64-bit source scalar required");
        std::memcpy(&bits, &coordinate, sizeof(bits));
        for (unsigned byte = 0; byte < 8; ++byte) {
          result.vertexFingerprint ^= (bits >> (byte*8)) & 255u;
          result.vertexFingerprint *= 1099511628211ull;
        }
      }
      ++result.vertices;
    }
  }
  Require(result.vertices != 0, profile.key.name + " has an empty model");
  result.center = Point(model->Center());
  result.radius = model->Radius();
  result.radiusFromOrigin = model->Radius0();
  Require(Finite(result.center) && std::isfinite(result.radius) && result.radius >= 0 &&
      std::isfinite(result.radiusFromOrigin) && result.radiusFromOrigin >= 0,
      profile.key.name + " has invalid model bounds");
  result.available = true;
  profile.bounds = result;
}
void Validate(const LegacyUnitProfile& profile) {
  Require(!profile.key.name.empty() && !profile.attribute.empty() && !profile.motionSource.empty(),
      "incomplete source identity");
  Require(Finite(profile.subjectOrigin) && Finite(profile.legacyCollisionCenter) &&
      (!profile.modelOriginKnown || Finite(profile.modelOrigin)) &&
      (!profile.requestedParking || Finite(*profile.requestedParking)) &&
      (!profile.vesselOriginKnown || Finite(profile.vesselOrigin)), profile.key.name + " has invalid origin");
  if (profile.wheelSphere) Require(Finite(profile.wheelSphere->center) && std::isfinite(profile.wheelSphere->radius) &&
      profile.wheelSphere->radius>0,profile.key.name+" has an invalid active vessel sphere");
  const auto x = profile.modelRight, y = profile.modelUp, z = profile.modelBack;
  Require(Finite(x) && Finite(y) && Finite(z) &&
      std::abs(Dot(x,x)-1) < 1e-5 && std::abs(Dot(y,y)-1) < 1e-5 &&
      std::abs(Dot(z,z)-1) < 1e-5 && std::abs(Dot(x,y)) < 1e-5 &&
      std::abs(Dot(y,z)) < 1e-5 && std::abs(Dot(z,x)) < 1e-5 &&
      Dot(Cross(x,y),z) > 1-1e-5, profile.key.name + " has nonrigid source orientation");
  Require(std::isfinite(profile.legacyCollisionRadius) && profile.legacyCollisionRadius >= 0 &&
      std::isfinite(profile.legacyInterfaceMass) && profile.legacyInterfaceMass > 0,
      profile.key.name + " has invalid legacy collision parameters");
}
}  // namespace legacy_profiles

namespace {
LegacyUnitProfile ExtractOwner(SimulationContext& context, const Owner& owner, const LegacyUnitKey& key) {
  auto* object = static_cast<KR_Object*>(
      context.queryInterface(owner.id, IUnknownIID));
  Require(object != nullptr, key.name + " has no object interface");
  LegacyUnitProfile result;
  switch (key.family) {
    case LegacyUnitFamily::People: result = legacy_profiles::People(context, *object, key); break;
    case LegacyUnitFamily::Tank: result = legacy_profiles::Tank(context, *object, key); break;
    case LegacyUnitFamily::Vehicle: result = legacy_profiles::Vehicle(context, *object, key); break;
    case LegacyUnitFamily::Taxi: result = legacy_profiles::Taxi(context, *object, key); break;
  }
  result.liveOwner=owner.id.id;
  result.liveSlot=owner.id.getCachePos();
  legacy_profiles::Validate(result);
  return result;
}
std::optional<Owner> TryOwner(SimulationContext& context,const LegacyUnitKey& key) {
  (void)LegacyUnitFamilyName(key.family);
  Require(g_arena.getContext() == &context, "context does not own the open Arena");
  Require(!key.name.empty(), "empty owner name");
  std::uint32_t occurrence = 0;
  for (const auto& owner : TableRoster(context,LegacyUnitFamilyName(key.family))) {
    if (owner.name != key.name) continue;
    if (occurrence++ == key.occurrence) return owner;
  }
  return {};
}
Owner FindOwner(SimulationContext& context,const LegacyUnitKey& key) {
  if (auto owner=TryOwner(context,key)) return *owner;
  throw std::runtime_error("legacy unit profile: missing current roster occurrence " +
      std::string(LegacyUnitFamilyName(key.family)) + "/" + key.name + "/" +
      std::to_string(key.occurrence));
}
}  // namespace

bool legacy_profiles::MatchesOwner(SimulationContext& context,const LegacyUnitKey& key,const KR_ObjectID& id) {
  const auto found=TryOwner(context,key);
  return found && found->id.id==id.id && found->id.getCachePos()==id.getCachePos();
}
LegacyUnitProfile ExtractLegacyUnitProfile(SimulationContext& context, const LegacyUnitKey& key) {
  return ExtractOwner(context,FindOwner(context,key),key);
}
LegacyUnitProfile ReadLiveUnitProfile(SimulationContext& context,const KR_ObjectID& id,LegacyUnitFamily family) {
  Require(g_arena.getContext()==&context,"movement event outside its Arena");
  const char* name=context.searchObject(id);
  Require(name && *name,"missing movement event owner");
  return ExtractOwner(context,{id,name},{family,name,0});
}
LegacyPeopleRoute ReadLegacyPeopleRoute(SimulationContext& context,const LegacyUnitKey& key) {
  Require(key.family==LegacyUnitFamily::People,"route requires a People subject");
  auto* object=static_cast<KR_Object*>(context.queryInterface(FindOwner(context,key).id,IUnknownIID));
  Require(object!=nullptr,"route owner has no object interface");
  return legacy_profiles::PeopleRoute(context,*object);
}

std::vector<LegacyUnitProfile> BuildLegacyUnitProfiles(SimulationContext& context) {
  Require(g_arena.getContext() == &context, "context does not own the open Arena");
  std::vector<LegacyUnitProfile> result;
  for (const auto family : {LegacyUnitFamily::People, LegacyUnitFamily::Tank,
                           LegacyUnitFamily::Vehicle, LegacyUnitFamily::Taxi}) {
    std::string previousName;
    std::uint32_t occurrence = 0;
    for (const auto& owner : TableRoster(context,LegacyUnitFamilyName(family))) {
      occurrence = owner.name == previousName ? occurrence + 1 : 0;
      result.push_back(ExtractOwner(context, owner, {family, owner.name, occurrence}));
      previousName = owner.name;
    }
  }
  return result;
}

std::vector<LegacyUnitProfile> BuildLegacyPeopleArchetypes(SimulationContext& context) {
  Require(g_arena.getContext()==&context,"context does not own the open Arena");
  std::vector<LegacyUnitProfile> result;
  for (const auto& attribute:TableRoster(context,"PeopleAttr"))
    result.push_back(legacy_profiles::PeopleArchetype(context,attribute.name));
  return result;
}

std::vector<LegacyUnitProfile> BuildLegacyTankArchetypes(SimulationContext& context) {
  Require(g_arena.getContext()==&context,"context does not own the open Arena");
  std::vector<LegacyUnitProfile> result;
  for (const auto& attribute:TableRoster(context,"TankAttr"))
    result.push_back(legacy_profiles::TankArchetype(context,attribute.name));
  return result;
}

std::vector<LegacyUnitProfile> BuildLegacyTaxiArchetypes(SimulationContext& context) {
  Require(g_arena.getContext()==&context,"context does not own the open Arena");
  std::vector<LegacyUnitProfile> result;
  for (const auto& attribute:TableRoster(context,"TaxiAttr"))
    result.push_back(legacy_profiles::TaxiArchetype(context,attribute.name));
  return result;
}

void WriteLegacyUnitProfileCatalog(std::ostream& out, const std::vector<LegacyUnitProfile>& profiles) {
  const auto flags = out.flags();
  const auto precision = out.precision();
  out << std::defaultfloat << std::setprecision(std::numeric_limits<double>::max_digits10);
  for (const auto& profile : profiles) {
    out << "unit-source\tfamily=" << LegacyUnitFamilyName(profile.key.family)
        << "\tname=" << std::quoted(profile.key.name) << "\toccurrence=" << profile.key.occurrence
        << "\tattribute=" << std::quoted(profile.attribute)
        << "\tmodel=" << std::quoted(profile.model) << "\tmotion_source=" << profile.motionSource
        << "\tvessel=" << std::quoted(profile.vesselProfile)
        << "\tlinked_vehicle=" << std::quoted(profile.linkedVehicleAttribute)
        << "\tlinked_taxi=" << std::quoted(profile.linkedTaxiAttribute)
        << "\tdead=" << profile.dead << "\tnot_created=" << profile.notCreated << "\torigin=";
    PrintPoint(out, profile.subjectOrigin);
    out << "\tvessel_origin_known=" << profile.vesselOriginKnown << "\tvessel_origin=";
    PrintPoint(out, profile.vesselOrigin);
    if (profile.wheelSphere) {
      out << "\twheel_sphere_center="; PrintPoint(out,profile.wheelSphere->center);
      out << "\twheel_sphere_radius=" << profile.wheelSphere->radius;
    }
    out << "\tmodel_origin_known=" << profile.modelOriginKnown << "\tmodel_origin=";
    PrintPoint(out, profile.modelOrigin);
    out << "\tmodel_right="; PrintPoint(out, profile.modelRight);
    out << "\tmodel_up="; PrintPoint(out, profile.modelUp);
    out << "\tmodel_back="; PrintPoint(out, profile.modelBack);
    out << "\tforward="; PrintPoint(out, profile.forward);
    out << "\tlegacy_center="; PrintPoint(out, profile.legacyCollisionCenter);
    out << "\tlegacy_radius=" << profile.legacyCollisionRadius
        << "\tlegacy_interface_mass=" << profile.legacyInterfaceMass
        << "\tmodel_available=" << profile.bounds.available;
    if (profile.bounds.available) {
      out << "\tmodel_min="; PrintPoint(out, profile.bounds.minimum);
      out << "\tmodel_max="; PrintPoint(out, profile.bounds.maximum);
      out << "\tmodel_center="; PrintPoint(out, profile.bounds.center);
      out << "\tmodel_radius=" << profile.bounds.radius
          << "\tmodel_radius0=" << profile.bounds.radiusFromOrigin
          << "\tvertices=" << profile.bounds.vertices << "\tvertex_hash=" << profile.bounds.vertexFingerprint;
    }
    for (const auto& value : profile.numbers) out << '\t' << value.name << '=' << value.value;
    out << '\n';
  }
  out.flags(flags);
  out.precision(precision);
}
}  // namespace rr2nw::physics
