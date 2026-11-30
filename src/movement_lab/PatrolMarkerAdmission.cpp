#include "LegacyMovementProfiles.h"
#include <cmath>
#include <iostream>
#include <stdexcept>

namespace {
using namespace rr2nw::physics;

void CheckMarker(double grade,bool roof,bool split) {
  auto scene=std::make_shared<WorldDefinition>();
  scene->identity="two-level-patrol";
  scene->bounds={{-20,-10,-20},{20,20,20}};
  scene->boxSurfaces.push_back({{{0,-4,0},{}},{10,.5,10}});
  const auto deck=[&](double left,double right) {
    StaticPlacement placed{};
    placed.model=static_cast<unsigned>(scene->scene.models.size());
    for (unsigned i=0;i<3;++i) placed.transform[i][i]=1;
    StaticModel model;
    model.mesh.vertices={{left,left*grade,-8},{left,left*grade,8},{right,right*grade,8},{right,right*grade,-8}};
    model.mesh.triangles={{0,1,2},{0,2,3}};
    if (roof && !split) {
      const double y=1.5*grade+.61;
      model.mesh.vertices.insert(model.mesh.vertices.end(),{{1.2,y,-2},{1.2,y,2},{1.8,y,2},{1.8,y,-2}});
      model.mesh.triangles.insert(model.mesh.triangles.end(),{{4,5,6},{4,6,7}});
    }
    scene->scene.models.push_back(model);
    scene->scene.placements.push_back(placed);
  };
  if (split) { deck(-8,.75); deck(.75,8); }
  else deck(-8,8);
  // This ledge is above the mass centre but does not cover the marker.
  if (roof && split) scene->boxSurfaces.push_back({{{1.5,1.5*grade+.61,0},{}},{.3,.05,2}});
  PhysicsWorld world(scene);
  LegacyUnitProfile source{};
  source.key.family=LegacyUnitFamily::People;
  source.motionSource="People.NO_LAND";
  source.subjectOrigin={0,0,0};
  source.modelOrigin={0,-2.5,0};
  source.modelOriginKnown=true;
  source.forward={0,0,1};
  LegacyMovementProfile profile{};
  profile.modelCOM={-1.5,2,0};
  auto& body=profile.body;
  body.unit=1; body.mass=1500; body.dimensions={1,.4,2};
  body.chassis.axles={{{.85,-.3,-1.5},.3,.2},{{.85,-.3,1.5},.3,.2}};
  for (const auto kind:{MotionKind::Wheeled,MotionKind::Tracked}) {
    body.motion=kind;
    const auto request=GroundSpawnAtLegacyMarker(world,source,profile);
    if (!request || !request->centerSupportY || std::abs(*request->centerSupportY-1.5*grade)>.001)
      throw std::runtime_error("skin offset selected the wrong deck at the mass centre");
    const auto status=world.CheckPlacement(*request).status;
    if ((status==SpawnStatus::Created)==roof) {
      std::cerr<<"grade="<<grade<<" roof="<<roof<<" motion="<<int(kind)<<" placement="<<int(status)<<'\n';
      throw std::runtime_error("patrol footing or overhead clearance disagrees with the scene");
    }
  }
}
}

int main() {
  try {
    for (double grade:{-.25,0.,.25}) for (bool roof:{false,true})
      for (bool split:{false,true}) CheckMarker(grade,roof,split);
    std::cout<<"PASS patrol marker on graded deck, lower floor and overhead ledge\n";
    return 0;
  } catch (const std::exception& error) {
    std::cerr<<"patrol marker FAIL "<<error.what()<<'\n';
    return 1;
  }
}
