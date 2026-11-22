#pragma once
#include "LegacyMovementProfiles.h"

void CheckRetailJeepRoute(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    SimulationContext& context,const rr2nw::physics::LegacyUnitProfile& guide,
    const rr2nw::physics::LegacyPeopleRoute& route,std::optional<unsigned> waitTicks);
