#include "LegacyMovementProfiles.h"
#include "LegacyUnitProfilesInternal.h"
#include <algorithm>
#include <cmath>
#include <set>

#define LAST_H__SCENE
#include "game.h"

namespace rr2nw::physics {
namespace {
struct ModelParts {
  CViewObjectBase& base;
  Point3 com;
  std::vector<Point3> operator()(std::initializer_list<int> bodies) const {
    std::vector<Point3> result;
    std::set<const CFVector3*> seen;
    for (int index:bodies) {
      const auto& body=base.GetBody(index);
      for (int f=0;f<body.ViewFigureCount();++f) {
        const auto& face=body.Figure(f);
        for (int v=0;v<face.VertexCount();++v) {
          const auto& p=face.Vertex(v);
          if (seen.insert(&p).second)
            result.push_back(LegacyModelToPhysicsLocal({p.x-com.x,p.y-com.y,p.z-com.z}));
        }
      }
    }
    return result;
  }
};
CViewObjectBase& Baseline(SimulationContext& context,const LegacyUnitProfile& source,
    std::uint64_t fingerprint,int expectedBodies) {
  auto* model=legacy_profiles::SkinModel(context,source.model);
  LegacyUnitProfile decoded;
  legacy_profiles::Geometry(decoded,model);
  if (decoded.bounds.vertexFingerprint!=fingerprint || source.bounds.vertexFingerprint!=fingerprint)
    throw std::runtime_error("vehicle collision requires the decoded rest pose: "+source.model);
  auto& base=model->BaseSet(0).Base(0);
  if (base.NumBodies()!=expectedBodies) throw std::runtime_error("unexpected model topology: "+source.model);
  return base;
}
}
LegacyMovementProfile PrepareLegacyRollerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool npc=source.key.family==LegacyUnitFamily::People &&
      source.attribute=="peop.attr.vhl_roll" && source.model=="sk.peop.vhl_roll" &&
      source.motionSource=="People.ON_OBJ";
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi &&
      source.attribute=="taxi.attr.vhl_roll" && source.model=="sk.taxi.vhl_roll" &&
      source.motionSource=="Taxi.parked/Vehicle.CVesselWheels";
  constexpr std::uint64_t baseline=1302390176287153327ULL;
  if ((!npc && !taxi) || !unit)
    throw std::runtime_error("unsupported Roller placement source");
  auto& base=Baseline(context,source,baseline,13);
  const Point3 com{0,1.55,-.55};
  const ModelParts points{base,com};
  const std::array<SupportDrum,2> drums={{{-.05,-3.35,1.5,2},{-.65,3.7,.9,1}}};
  for (unsigned i=0;i<drums.size();++i) {
    const auto vertices=points({i==0 ? 7 : 6});
    const auto& d=drums[i];
    if (vertices.size()!=20) throw std::runtime_error("unexpected Roller drum topology");
    for (const auto& p:vertices)
      if (std::abs(std::abs(p.x)-d.halfWidth)>1e-6 ||
          std::abs(std::hypot(p.y-d.y,p.z-d.z)-d.radius)>1e-6)
        throw std::runtime_error("Roller cylinder does not match decoded drum");
  }
  LegacyMovementProfile result{"roller_vhl_roll",{},com};
  result.body.unit=unit;
  result.body.profile=2001;
  result.body.shape=ShapeKind::VehicleHull;
  result.body.mass=4000; // Same physical machine for mission and parked versions.
  auto& profile=result.body.drum;
  profile.speed=LegacySourceValue(source,npc ? "m_speed" : "vessel.fMaxSpeed");
  profile.turnRate= npc ? LegacySourceValue(source,"m_rollSpeed") :
      LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  if (taxi) profile.reverseSpeed=LegacySourceValue(source,"vessel.fMaxBackSpeed");
  result.body.motion=MotionKind::Drum;
  result.body.vehicleHull=PrepareVehicleHull({points({3}),points({4}),points({5}),
      points({0,1,2,8}),points({9})},drums);
  return result;
}
LegacyMovementProfile PrepareLegacyJeepPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool npc=source.key.family==LegacyUnitFamily::People && source.model=="sk.peop.war_t07" &&
      ((source.attribute=="peop.attr.war_t07" && source.motionSource=="People.ON_OBJ") ||
       (source.attribute=="peop.attr.Jeep.P1" && source.motionSource=="People.ON_LAND"));
  const bool towerJeep=source.attribute=="Taxi.Attr.Jeep" && source.model=="sk.Taxi.Jeep" &&
      source.vesselProfile=="TankGenn1" && source.linkedVehicleAttribute=="Vehicle.Attr.Jeep";
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi && source.motionSource=="Taxi.parked/Vehicle.CVesselWheels" &&
      ((source.attribute=="taxi.attr.war_t07" && source.model=="sk.taxi.war_t07") || towerJeep);
  if ((!npc && !taxi) || !unit) throw std::runtime_error("unsupported Jeep placement source");
  const Point3 com{0,1.6,.2996052991337898};
  // 07N stores the same twenty body point sets with different vertex indices.
  const ModelParts points{Baseline(context,source,towerJeep ? 15786434894292327091ULL : 14329754444642352471ULL,20),com};
  LegacyMovementProfile result{"jeep_war_t07",{},com};
  result.body.unit=unit;
  result.body.profile=towerJeep ? 2007 : 2002;
  result.body.shape=ShapeKind::VehicleHull;
  result.body.motion=MotionKind::Wheeled;
  result.body.mass=2000;
  result.body.vehicleHull=PrepareVehicleHull({points({0,1}),points({16}),points({14,15})});
  auto& c=result.body.chassis;
  c.suspensionMinimum=.1; c.suspensionMaximum=.5; c.restCompression=.2;
  c.speed=npc ? LegacySourceValue(source,"m_speed") : 18;
  c.reverseSpeed=12; c.acceleration=12; c.brakeAcceleration=18;
  c.steeringRadians=28*3.14159265358979323846/180;
  if (towerJeep) {
    result.body.mass=LegacySourceValue(source,"vessel.fMass");
    c.speed=LegacySourceValue(source,"vessel.fMaxSpeed");
    c.reverseSpeed=LegacySourceValue(source,"vessel.fMaxBackSpeed");
    c.acceleration=c.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
    c.brakeAcceleration=c.speed/LegacySourceValue(source,"vessel.fStopTime");
    c.slopeRadians=LegacySourceValue(source,"vessel.fMaxClimbAngle")*3.14159265358979323846/180;
  }
  const double neutral=c.suspensionMaximum-c.restCompression;
  for (int index:{5,2}) { // Rear, then front; the opposite-side tyre is index+6.
    const double axleZ=index==5 ? -1.32 : 1.32;
    constexpr double radius=.83, halfTrack=1.3140391903354272, width=.6280783806708543;
    for (int side:{0,1}) {
      const auto tyre=points({index+6*side});
      if (tyre.size()!=16) throw std::runtime_error("unexpected Jeep tyre topology");
      for (const auto& p:tyre) {
        const double x=p.x-(side ? halfTrack : -halfTrack);
        if (std::abs(std::abs(x)-width/2)>1e-6 ||
            std::abs(std::hypot(p.y-(radius-com.y),p.z-axleZ)-radius)>1e-6)
          throw std::runtime_error("Jeep suspension does not match the decoded tyre");
      }
    }
    c.axles.push_back({{halfTrack,radius-com.y+neutral,axleZ},radius,width});
  }
  return result;
}

LegacyMovementProfile PrepareLegacyTrackedPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool first=source.attribute=="taxi.attr.war_t00";
  const std::string variant=first ? "war_t00" : "war_t01";
  if (source.key.family!=LegacyUnitFamily::Taxi || source.attribute!="taxi.attr."+variant ||
      source.model!="sk.taxi."+variant || source.linkedVehicleAttribute!="vehicle.attr."+variant ||
      source.linkedTaxiAttribute!=source.attribute || source.vesselProfile!="TankGenn2" ||
      source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" || !source.modelOriginKnown || !unit ||
      LegacySourceValue(source,"vessel.bSwimming")!=0)
    throw std::runtime_error("unsupported tracked placement source: "+source.attribute);
  const Point3 com{0,1,0};
  const ModelParts points{Baseline(context,source,first ? 421048977137582266ULL : 14254274649264345788ULL,10),com};
  LegacyMovementProfile result{first ? "tracked_war_t00" : "tracked_war_t01",{},com};
  auto& body=result.body;
  body.unit=unit;
  body.profile=first ? 2003 : 2004;
  body.shape=ShapeKind::VehicleHull;
  body.motion=MotionKind::Tracked;
  body.mass=LegacySourceValue(source,"vessel.fMass");
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,"vessel.fMaxSpeed");
  c.reverseSpeed=LegacySourceValue(source,"vessel.fMaxBackSpeed");
  c.acceleration=c.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
  c.brakeAcceleration=c.speed/LegacySourceValue(source,"vessel.fStopTime");
  c.pivotTurnRate=LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  c.suspensionMinimum=.1; c.suspensionMaximum=.5; c.restCompression=.2;
  constexpr double radius=.45;
  for (double z:{-2.,-1.,0.,1.,2.})
    c.axles.push_back({{1.25,radius-com.y+c.suspensionMaximum-c.restCompression,z},radius,.5});
  // The model has solid belt sides and no separate road wheels. The five
  // support stations per side carry the flat lower run on the suspension.
  // Inset only the bottom vertices of the fixed belt by the bump travel.
  std::vector<std::vector<Point3>> hulls;
  for (int index=0;index<10;++index) {
    auto part=points({index});
    if (index<2) for (auto& p:part)
      p.y=(std::max)(p.y,c.suspensionMaximum-c.restCompression-c.suspensionMinimum-com.y);
    hulls.push_back(std::move(part));
  }
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyHeavyWalker(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::People || source.model!="sk.peop.war_t04" ||
      !((source.attribute=="peop.attr.war_t04" && source.motionSource=="People.ON_OBJ") ||
        (source.attribute=="peop.attr.Robot.P2" && source.motionSource=="People.ON_LAND")) ||
      !unit) throw std::runtime_error("unsupported heavy walker: "+source.attribute);
  const Point3 com{0,3.25,0};
  const ModelParts points{Baseline(context,source,8649353052399102434ULL,32),com};
  LegacyMovementProfile result{"walker_war_t04",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=2006;
  body.shape=ShapeKind::VehicleHull;
  // The four feet generate differential traction. The visual gait stays in
  // the skin. The gaps between separate legs and between toes remain hollow.
  body.motion=MotionKind::Tracked;
  body.mass=7500;
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,"m_speed");
  c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  c.reverseSpeed=4; c.acceleration=12; c.brakeAcceleration=16;
  // Each one-metre-tall toe has 0.3 m of travel either side of its rest pose.
  c.suspensionMinimum=.1; c.suspensionMaximum=.7; c.restCompression=.3;
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int part=0;part<32;++part) {
    auto vertices=points({part});
    if (part==3 || part==4 || part==9 || part==10) {
      // Each of these four toe soles has an identical partner on the opposite
      // side. Read the support centers and widths directly from the sole.
      Point3 lo{100,0,100},hi{-100,0,-100};
      unsigned sole=0;
      for (const auto& p:vertices) if (std::abs(p.y+com.y)<1e-6) {
        ++sole;
        lo.x=(std::min)(lo.x,p.x); hi.x=(std::max)(hi.x,p.x);
        lo.z=(std::min)(lo.z,p.z); hi.z=(std::max)(hi.z,p.z);
      }
      if (sole!=4 || hi.x>=0 || hi.z-lo.z<=.1) throw std::runtime_error("missing heavy walker sole");
      const double radius=.5*(hi.z-lo.z);
      c.axles.push_back({{-.5*(lo.x+hi.x),radius-com.y+neutral,.5*(lo.z+hi.z)},radius,hi.x-lo.x});
    }
    for (auto& p:vertices) p.y=(std::max)(p.y,neutral-c.suspensionMinimum-com.y);
    hulls.push_back(std::move(vertices));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b) {
    return a.attachment.z<b.attachment.z;
  });
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyParkedProfile(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::Taxi || !source.modelOriginKnown || !unit)
    throw std::runtime_error("parked vehicle requires a Taxi source and model origin");
  if (source.attribute=="taxi.attr.vhl_roll") return PrepareLegacyRollerPlacement(context,source,unit);
  if (source.attribute=="taxi.attr.war_t07" || source.attribute=="Taxi.Attr.Jeep") return PrepareLegacyJeepPlacement(context,source,unit);
  if (source.attribute=="taxi.attr.war_t00" || source.attribute=="taxi.attr.war_t01")
    return PrepareLegacyTrackedPlacement(context,source,unit);
  if (source.attribute!="taxi.attr.war_t06" || source.model!="sk.taxi.war_t06" ||
      source.vesselProfile!="Emveshka" || source.linkedVehicleAttribute!="vehicle.attr.war_t06" ||
      source.linkedTaxiAttribute!=source.attribute || source.motionSource!="Taxi.parked/Vehicle.CVesselEmv.Emv")
    throw std::runtime_error("unsupported parked vehicle: "+source.attribute);
  const Point3 com{0,1.6,-5.5}; // Inside the rectangle between the two physical skids.
  const ModelParts points{Baseline(context,source,17783703978041520336ULL,21),com};
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<21;++i) hulls.push_back(points({i}));
  LegacyMovementProfile result{"hover_war_t06",{},com};
  auto& body=result.body;
  body.unit=unit;
  body.profile=2005;
  body.shape=ShapeKind::VehicleHull;
  body.motion=MotionKind::Hover;
  body.vehicleHull=PrepareSkidHull(hulls);
  body.mass=LegacySourceValue(source,"vessel.fMass");
  auto& f=body.flight;
  f.speed=LegacySourceValue(source,"vessel.fMaxSpeed");
  f.reverseSpeed=LegacySourceValue(source,"vessel.fMaxBackSpeed");
  f.strafeSpeed=LegacySourceValue(source,"vessel.fHorzStrafeSpeed");
  f.climbSpeed=LegacySourceValue(source,"vessel.fVertStrafeSpeed");
  f.acceleration=f.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
  f.turnRate=LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  f.angularAcceleration=f.turnRate/LegacySourceValue(source,"vessel.fMaxTurnSpeedTime");
  return result;
}

}
