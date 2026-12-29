#pragma once
#include "GroundNavigation.h"

namespace rr2nw::navigation {
// Outdoor search hint only. Collision geometry, layers and clearance must
// still be checked by a ground navmesh before giving the caller any corners.
std::vector<physics::Point3> FindTerrainRoute(const physics::LegacyTerrain& terrain,
    physics::Point3 from,physics::Point3 to,double slopeRadians,double maximumAxisGrade,
    std::optional<double> swimmingHeight);
std::optional<GroundTileRect> SelectTerrainCorridor(const physics::WorldDefinition& level,
    const physics::BodyDefinition& walker,physics::Point3 start,physics::Point3 goal,GroundBakeSettings& grid,
    bool trySmallerTiles=false,const physics::PhysicsWorld* offlineCrossings=nullptr);
}
