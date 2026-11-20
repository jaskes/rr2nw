#include "LegacyUnitProfilesInternal.h"
#include "obase/skin/SkinResourceState.h"

namespace rr2nw::physics::legacy_profiles {
CViewObjectModel* SkinModel(SimulationContext& context, const std::string& name) {
  // Skin exposes ISkinIID, not IUnknownIID. Its existing resource table
  // resolver reads the loaded model without an event, load, or animation step.
  KR_ObjectID id;
  CViewObjectModel* model = nullptr;
  if (!SkinResourceState_ResolveLoadedModel(&context, name.c_str(), &id, &model))
    throw std::runtime_error("legacy unit profile: unresolved Skin " + name);
  return model;
}
}  // namespace rr2nw::physics::legacy_profiles
