#pragma once
#include "LegacyUnitProfiles.h"
#include <stdexcept>

class KR_Object;
class ct_Attribute;
class CViewObjectModel;

namespace rr2nw::physics::legacy_profiles {

// The requested occurrence may not yet exist at this simulation tick.
bool MatchesOwner(SimulationContext& context,const LegacyUnitKey& key,const KR_ObjectID& id);
ct_Attribute& Attribute(SimulationContext& context, const std::string& name);
void Add(LegacyUnitProfile& profile, const char* name, double value);
void ReadNumbers(LegacyUnitProfile& profile, ct_Attribute& attribute,
                 const std::vector<const char*>& integers,
                 const std::vector<const char*>& reals);
void Geometry(LegacyUnitProfile& profile, CViewObjectModel* model);
CViewObjectModel* SkinModel(SimulationContext& context, const std::string& name);
void Validate(const LegacyUnitProfile& profile);
LegacyUnitProfile People(SimulationContext&, KR_Object&, const LegacyUnitKey&);
LegacyUnitProfile PeopleArchetype(SimulationContext&,const std::string& name);
LegacyPeopleRoute PeopleRoute(SimulationContext&, KR_Object&);
LegacyUnitProfile Tank(SimulationContext&, KR_Object&, const LegacyUnitKey&);
LegacyUnitProfile TankArchetype(SimulationContext&,const std::string& name);
LegacyUnitProfile Vehicle(SimulationContext&, KR_Object&, const LegacyUnitKey&);
LegacyUnitProfile Taxi(SimulationContext&, KR_Object&, const LegacyUnitKey&);
LegacyUnitProfile TaxiArchetype(SimulationContext&,const std::string& name);
void VehicleAttribute(LegacyUnitProfile&, SimulationContext&, const std::string&);
void LinkedTaxiGeometry(LegacyUnitProfile&, SimulationContext&, const std::string&);

template<class Context, class Id> std::string Name(Context& context, const Id& id) {
  const char* name = context.searchObject(id);
  if (name == nullptr || *name == 0)
    throw std::runtime_error("legacy unit profile: unresolved symbolic reference");
  return name;
}

template<class Vector> Point3 Point(const Vector& point) {
  return {point.x, point.y, point.z};
}
template<class Matrix> void Orientation(LegacyUnitProfile& profile, const Matrix& matrix) {
  profile.modelRight = {matrix.m[0][0], matrix.m[1][0], matrix.m[2][0]};
  profile.modelUp = {matrix.m[0][1], matrix.m[1][1], matrix.m[2][1]};
  profile.modelBack = {matrix.m[0][2], matrix.m[1][2], matrix.m[2][2]};
  profile.forward = {-profile.modelBack.x, -profile.modelBack.y, -profile.modelBack.z};
}

}  // namespace rr2nw::physics::legacy_profiles
