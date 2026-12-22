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
  if ((expectedBodies>=0 && base.NumBodies()!=expectedBodies) || base.NumBodies()<=0 || base.NumBodies()>64)
    throw std::runtime_error("unexpected model topology: "+source.model);
  return base;
}
struct FlightModel {
  const char* name;
  std::uint64_t fingerprint;
  int parts;
  Point3 com;
  const char* parkedAlias=nullptr;
  bool liftingRotor=false;
};
bool IsBipedMount(const LegacyUnitProfile& source) {
  return source.attribute=="Taxi.Attr.anl_00" || source.attribute=="Taxi.Attr.anl_01";
}
void SetChassisDriveOptions(ChassisProfile& chassis,const LegacyUnitProfile& source) {
  chassis.boostFactor=LegacySourceValue(source,"vessel.fForceageFactor");
  if (LegacySourceValue(source,"vessel.bJump")!=0) chassis.gravity=LegacySourceValue(source,"vessel.g");
}
void SetParkedChassis(ChassisProfile& c,const LegacyUnitProfile& source,bool sprungLegs=false) {
  const auto value=[&](const char* key){return LegacySourceValue(source,key);};
  c.speed=value("vessel.fMaxSpeed"); c.reverseSpeed=value("vessel.fMaxBackSpeed");
  c.acceleration=c.speed/value("vessel.fMaxSpeedTime"); c.brakeAcceleration=c.speed/value("vessel.fStopTime");
  c.slopeRadians=value("vessel.fMaxClimbAngle")*3.14159265358979323846/180;
  c.pivotTurnRate=value("vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  c.suspensionMaximum=c.suspensionMinimum+value("vessel.fMaxRessoreWay");
  c.restCompression=value("vessel.fNormalRessoreWay");
  if (sprungLegs) {
    const double step=value("vessel.fStepUp");
    if (step>c.suspensionMaximum-c.suspensionMinimum) {
      // Opposite feet can rise and fall. Their combined travel spans the
      // authored step, with the level stance midway between the limits.
      c.suspensionMaximum=c.suspensionMinimum+step;
      c.restCompression=.5*step;
    }
  }
}
void AddModelWheel(ChassisProfile& chassis,const std::vector<Point3>& vertices,bool single=false) {
  if (vertices.empty()) throw std::runtime_error("missing wheel geometry");
  const auto bounds=[&](double Point3::*axis) {
    const auto ends=std::minmax_element(vertices.begin(),vertices.end(),[&](Point3 a,Point3 b){return a.*axis<b.*axis;});
    return std::pair<double,double>{(*ends.first).*axis,(*ends.second).*axis};
  };
  const auto x=bounds(&Point3::x),y=bounds(&Point3::y),z=bounds(&Point3::z);
  if (!single && x.second<0) return;
  if ((!single && x.first<=0) || y.second<=y.first) throw std::runtime_error("invalid wheel geometry");
  const auto radius=.5*(y.second-y.first);
  const double neutral=chassis.suspensionMaximum-chassis.restCompression;
  chassis.axles.push_back({{.5*(x.first+x.second),y.first+radius+neutral,.5*(z.first+z.second)},radius,x.second-x.first,single});
}
void AddSoleEnds(ChassisProfile& chassis,const std::vector<Point3>& vertices,double bottom,
    double rear,double front,double radius) {
  const auto neutral=chassis.suspensionMaximum-chassis.restCompression;
  for (const auto end:{rear,front}) {
    double left=100,right=-100;
    for (const auto p:vertices) if (std::abs(p.y-bottom)<1e-6 && std::abs(p.z-end)<1e-6) {
      left=(std::min)(left,p.x); right=(std::max)(right,p.x);
    }
    if (right<=left || right>=0 || front-rear<=2*radius) throw std::runtime_error("invalid bearing sole");
    chassis.axles.push_back({{-.5*(left+right),radius+bottom+neutral,end==rear ? rear+radius : front-radius},radius,right-left});
  }
}
constexpr FlightModel cityFly{"sk.htk.flyer.ship_01",259074824912758373ULL,12,{0,.75,0}};
constexpr FlightModel cityFalcon{"sk.htk.flyer.ship_02",14199592876009844354ULL,13,{0,-.25,1}};
constexpr FlightModel cityShip{"sk.car.starcraft",1216349715573155214ULL,22,{0,12,0}};
constexpr FlightModel cityWagon{"sk.train.wagon",11812352698315587114ULL,22,{0,1.7,0}};
constexpr FlightModel parkedDragon{"sk.taxi.anl_02",7078435726232477017ULL,34,{0,1.85,4.45}};
constexpr FlightModel flyingDragon{"sk.peop.anl_02",4250441273521116796ULL,27,{0,1.85,4.45}};
constexpr FlightModel helix{"sk.peop.vhl_hel",16363328861748316942ULL,30,{0,3,0},nullptr,true};
constexpr FlightModel autogyro{"sk.Peop.cln_f00",5167991021584270703ULL,39,{0,1.4,1.2},"sk.Taxi.cln_f00"};
constexpr FlightModel biplane{"sk.Peop.cln_f01",1239124450967352722ULL,26,{0,1.3,-1},"sk.Taxi.cln_f01"};
constexpr FlightModel rotorcraft{"sk.Peop.cln_f04",7175435645327029345ULL,28,{0,2,0},nullptr,true};
constexpr FlightModel balloon{"sk.Peop.shiz_f0a",4093581688486022703ULL,29,{0,7,-1}};
constexpr FlightModel dragonfly{"sk.peop.srg_dfly",8090440729987087515ULL,34,{0,1,3},"sk.taxi.srg_dfly"};
constexpr FlightModel duck{"sk.peop.srg_duck",8213214807416798530ULL,15,{0,.35,0},"sk.taxi.srg_duck"};
constexpr FlightModel patrolFly{"sk.People.vhl_fly",6355770935035998496ULL,14,{0,1.8,1},"sk.Taxi.vhl_fly"};
constexpr FlightModel warship{"sk.peop.war_t06",17783703978041520336ULL,21,{0,1.6,-5.5},"sk.taxi.war_t06"};
constexpr FlightModel guideCrystal{"sk.peop.crystal",1088557434465152701ULL,13,{0,1,0}};
constexpr FlightModel bee{"sk.People.vhl_bee",7165175530371841389ULL,11,{0,1.594,-.270}};
constexpr FlightModel bat{"sk.rat",8600958390599167392ULL,12,{0,.67,.55}};

std::vector<std::vector<Point3>> FlightHull(SimulationContext& context,const LegacyUnitProfile& source,const FlightModel& model) {
  if (source.model!=model.name && (!model.parkedAlias || source.model!=model.parkedAlias))
    throw std::runtime_error("unexpected flight model: "+source.model);
  const ModelParts points{Baseline(context,source,model.fingerprint,model.parts),model.com};
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<model.parts;++i) hulls.push_back(points({i}));
  return hulls;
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
  constexpr double rearRadius=1.5,frontRadius=.9;
  // Use the lower axle height for the arcade chassis mass centre. Both drum
  // soles stay on model Y=0 when changing the inertial frame.
  const Point3 com{0,frontRadius,-.55};
  const ModelParts points{base,com};
  const std::array<SupportDrum,2> drums={{{rearRadius-com.y,com.z-2.8,rearRadius,2},
      {frontRadius-com.y,com.z+4.25,frontRadius,1}}};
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
  const bool compact=source.key.family==LegacyUnitFamily::People && source.model=="sk.People.vhl_jeep" &&
      source.attribute=="Peop.Attr.vhl_jeep" && source.motionSource=="People.ON_OBJ";
  if ((!npc && !taxi && !compact) || !unit) throw std::runtime_error("unsupported Jeep placement source");
  const Point3 com=compact ? Point3{0,1.2,0} : Point3{0,1.6,.2996052991337898};
  // 07N stores the same twenty body point sets with different vertex indices.
  const auto fingerprint=compact ? 14635036891385510335ULL : towerJeep ? 15786434894292327091ULL : 14329754444642352471ULL;
  const ModelParts points{Baseline(context,source,fingerprint,compact ? 6 : 20),com};
  LegacyMovementProfile result{compact ? "jeep_vhl_jeep" : "jeep_war_t07",{},com};
  result.body.unit=unit;
  result.body.profile=compact ? 2009 : towerJeep ? 2007 : 2002;
  result.body.shape=ShapeKind::VehicleHull;
  result.body.motion=MotionKind::Wheeled;
  result.body.mass=2000;
  result.body.vehicleHull=compact ? PrepareVehicleHull({points({0}),points({1})}) :
      PrepareVehicleHull({points({0,1}),points({16}),points({14,15})});
  auto& c=result.body.chassis;
  c.suspensionMinimum=.1; c.suspensionMaximum=.5; c.restCompression=.2;
  c.speed=taxi ? 18 : LegacySourceValue(source,"m_speed");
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
  struct Tyres {
    int rear,opposite;
    std::size_t vertices;
    double firstX,halfBase,width,loadedRadius,meshRadius;
  };
  // The seven-sided 06N tyre rests on a flat edge. Match its loaded radius
  // to the distance from the hub to that edge at the initial model pose.
  const Tyres wheels=compact ? Tyres{3,2,14,2,2,1,.9009688679024191,1} :
      Tyres{5,6,16,-1.3140391903354272,1.32,.6280783806708543,.83,.83};
  for (int index:{wheels.rear,2}) {
    const double axleZ=index==wheels.rear ? -wheels.halfBase : wheels.halfBase;
    for (int side:{0,1}) {
      const auto tyre=points({index+wheels.opposite*side});
      if (tyre.size()!=wheels.vertices) throw std::runtime_error("unexpected Jeep tyre topology");
      for (const auto& p:tyre) {
        const double x=p.x-(side ? -wheels.firstX : wheels.firstX);
        if (std::abs(std::abs(x)-wheels.width/2)>1e-6 ||
            std::abs(std::hypot(p.y-(wheels.loadedRadius-com.y),p.z-axleZ)-wheels.meshRadius)>1e-6)
          throw std::runtime_error("Jeep suspension does not match the decoded tyre");
      }
    }
    c.axles.push_back({{std::abs(wheels.firstX),wheels.loadedRadius-com.y+neutral,axleZ},wheels.loadedRadius,wheels.width});
  }
  return result;
}

LegacyMovementProfile PrepareLegacyTrackedPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool first=source.attribute=="taxi.attr.war_t00";
  const bool traffic=source.key.family==LegacyUnitFamily::People && source.motionSource=="People.NO_LAND" &&
      ((source.attribute=="Peop.Attr.Car.Small" && source.model=="sk.car.car_smal") ||
       (source.attribute=="Peop.Attr.Car.SmallSpeed" && source.model=="sk.car.car_sml2"));
  const bool car=source.attribute=="Taxi.Attr.CarSmall" || traffic;
  const std::string variant=first ? "war_t00" : "war_t01";
  const bool matches=car ? source.model=="sk.car.car_smal" && source.linkedVehicleAttribute=="Vehicle.Attr.CarSmall" :
      source.attribute=="taxi.attr."+variant && source.model=="sk.taxi."+variant && source.linkedVehicleAttribute=="vehicle.attr."+variant;
  if (!unit || (!traffic && (source.key.family!=LegacyUnitFamily::Taxi || !matches ||
      source.linkedTaxiAttribute!=source.attribute || source.vesselProfile!="TankGenn2" ||
      source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" ||
      LegacySourceValue(source,"vessel.bSwimming")!=0)))
    throw std::runtime_error("unsupported tracked placement source: "+source.attribute);
  const Point3 com{0,1,car ? source.bounds.center.z : 0};
  const int parts=car ? 6 : 10;
  const auto fingerprint=car ? 17230340565891729227ULL : first ? 421048977137582266ULL : 14254274649264345788ULL;
  const ModelParts points{Baseline(context,source,fingerprint,parts),com};
  LegacyMovementProfile result{car ? "car_small" : first ? "tracked_war_t00" : "tracked_war_t01",{},com};
  auto& body=result.body;
  body.unit=unit;
  body.profile=car ? 2013 : first ? 2003 : 2004;
  body.shape=ShapeKind::VehicleHull;
  body.motion=MotionKind::Tracked;
  body.mass=traffic ? 2000 : LegacySourceValue(source,"vessel.fMass");
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,traffic ? "m_speed" : "vessel.fMaxSpeed");
  c.reverseSpeed=traffic ? 10 : LegacySourceValue(source,"vessel.fMaxBackSpeed");
  c.acceleration=c.speed/(traffic ? 3. : LegacySourceValue(source,"vessel.fMaxSpeedTime"));
  c.brakeAcceleration=c.speed/(traffic ? .5 : LegacySourceValue(source,"vessel.fStopTime"));
  c.pivotTurnRate=traffic ? LegacySourceValue(source,"m_rollSpeed") :
      LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  c.suspensionMinimum=.1; c.suspensionMaximum=.5; c.restCompression=.2;
  if (car) {
    // The road car has a continuous flat sole. Its six lowest hull vertices
    // locate three pairs of spring pads across the underside.
    constexpr double radius=.25,width=.3;
    for (const auto p:points({0})) if (p.x>0 && std::abs(p.y+com.y)<1e-6)
      c.axles.push_back({{p.x-width*.5,p.y+radius+c.suspensionMaximum-c.restCompression,p.z},radius,width});
    if (c.axles.size()!=3) throw std::runtime_error("unexpected road car sole");
    std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b) {
      return a.attachment.z<b.attachment.z;
    });
    c.axles.front().attachment.z+=radius;
    c.axles.back().attachment.z-=radius;
    c.slopeRadians=(traffic ? 60 : LegacySourceValue(source,"vessel.fMaxClimbAngle"))*3.14159265358979323846/180;
  } else {
    constexpr double radius=.45;
    for (double z:{-2.,-1.,0.,1.,2.})
      c.axles.push_back({{1.25,radius-com.y+c.suspensionMaximum-c.restCompression,z},radius,.5});
  }
  // The model has solid belt sides and no separate road wheels. The five
  // support stations per side carry the flat lower run on the suspension.
  // Inset only the bottom vertices of the fixed belt by the bump travel.
  std::vector<std::vector<Point3>> hulls;
  for (int index=0;index<parts;++index) {
    auto part=points({index});
    if (car || index<2) for (auto& p:part)
      p.y=(std::max)(p.y,c.suspensionMaximum-c.restCompression-c.suspensionMinimum-com.y);
    hulls.push_back(std::move(part));
  }
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyWalkerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool biped=source.attribute=="Peop.Attr.vhl_robt" && source.model=="sk.People.vhl_robt" &&
      source.motionSource=="People.ON_OBJ";
  const bool fourFeet=source.model=="sk.peop.war_t04" &&
      ((source.attribute=="peop.attr.war_t04" && source.motionSource=="People.ON_OBJ") ||
       (source.attribute=="peop.attr.Robot.P2" && source.motionSource=="People.ON_LAND"));
  const bool huge=source.attribute=="Peop.Attr.Robot.Huge.Land" && source.model=="sk.htk.robot.huge" &&
      source.motionSource=="People.ON_OBJ";
  const bool scout=source.model=="sk.htk.robot.small" &&
      (source.motionSource=="People.ON_OBJ" || source.motionSource=="People.ON_LAND");
  const bool sentry=source.model=="sk.peop.war_t02" && source.motionSource=="People.ON_OBJ";
  const bool warT05=source.model=="sk.peop.war_t05" &&
      (source.motionSource=="People.ON_OBJ" || source.motionSource=="People.ON_LAND");
  if (source.key.family!=LegacyUnitFamily::People || !unit || !(biped || fourFeet || huge || scout || sentry || warT05))
    throw std::runtime_error("unsupported walker: "+source.attribute);
  // Put the projected mass centre between the bearing ends of the feet.
  struct Walker { const char* name; unsigned id; int parts; std::uint64_t fingerprint; Point3 com; double mass; };
  constexpr Walker cityWalker{"walker_huge",2021,52,17940014604112940582ULL,{0,5,0},10000};
  constexpr Walker smallWalker{"walker_vhl_robt",2008,22,3265156191479005454ULL,{0,2,-.876},5000};
  constexpr Walker patrolWalker{"walker_war_t04",2006,32,8649353052399102434ULL,{0,3.25,0},7500};
  constexpr Walker scoutWalker{"walker_scout",2081,14,9671757623791844555ULL,{0,1,-.10},150};
  constexpr Walker sentryWalker{"walker_war_t02",2082,19,14740870828463970711ULL,{0,3,0},5000};
  constexpr Walker combatWalker{"walker_war_t05",2087,22,12505544085284951636ULL,{0,3,-.722222},2500};
  const auto& model=warT05 ? combatWalker : scout ? scoutWalker : sentry ? sentryWalker : huge ? cityWalker : biped ? smallWalker : patrolWalker;
  const auto com=model.com;
  const ModelParts points{Baseline(context,source,model.fingerprint,model.parts),com};
  LegacyMovementProfile result{model.name,{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=model.id;
  body.shape=ShapeKind::VehicleHull;
  // The feet generate differential traction. The skin owns the visual gait.
  body.motion=MotionKind::Tracked;
  body.mass=model.mass;
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,"m_speed");
  c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  c.reverseSpeed=4; c.acceleration=12; c.brakeAcceleration=16;
  c.suspensionMinimum=biped ? .06 : .1; c.restCompression=biped ? .10 : .3;
  c.suspensionMaximum=biped ? .46 : .7;
  c.articulatedPads=biped || fourFeet || scout || sentry || warT05;
  c.holdStraightHeading=biped || scout;
  if (scout) {
    const auto shin=points({4});
    if (shin.empty()) throw std::runtime_error("missing scout shin");
    const auto ankle=std::min_element(shin.begin(),shin.end(),[](Point3 a,Point3 b){return a.y<b.y;});
    // Let each foot rise or drop by the neutral ankle height. The torso
    // balances upright only while the supporting feet surround its mass.
    c.suspensionMinimum=.02;
    c.restCompression=ankle->y+com.y;
    c.suspensionMaximum=c.suspensionMinimum+2*c.restCompression;
    c.uprightOnFeet=true;
  }
  if (warT05) {
    c.suspensionMinimum=.06; c.suspensionMaximum=1.16; c.restCompression=.55;
  }
  if (huge) {
    // Tank4 in the city data specifies 2 m step-up and 4 m walk height.
    // Each articulated foot carries its share through sprung contacts.
    c.slopeRadians=1.0471975511965977;
    c.suspensionMaximum=4.1; c.restCompression=2;
  }
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  if (warT05) {
    // Three plates form one continuous sole. Use the complete width at
    // heel and toe. The mirrored foot supplies the other end of each axle.
    const auto sole=points({15,16,17});
    double rear=100,front=-100;
    for (const auto& p:sole) if (std::abs(p.y+com.y)<1.e-6) {
      rear=(std::min)(rear,p.z); front=(std::max)(front,p.z);
    }
    AddSoleEnds(c,sole,-com.y,rear,front,.15);
    c.uprightOnFeet=true;
  }
  for (int part=0;part<model.parts;++part) {
    if (warT05 && (part==9 || part==10 || part==16 || part==17)) continue;
    auto vertices=points({part});
    if (warT05 && part==8) vertices=points({8,9,10});
    if (warT05 && part==15) vertices=points({15,16,17});
    const bool rearSole=biped && (part==14 || part==15 || part==17);
    if (vertices.empty()) throw std::runtime_error("missing walker hull");
    const auto lowest=rearSole ? std::min_element(vertices.begin(),vertices.end(),[](Point3 a,Point3 b){return a.y<b.y;})->y : -com.y;
    const bool bearingSole=scout ? part==5 : sentry ? (part==13 || part==14 || part==17 || part==18) :
        huge ? (part==21 || part==44) : biped ? (part==2 || part==15) :
        fourFeet && (part==3 || part==4 || part==9 || part==10);
    if (bearingSole) {
      // Each sole has a mirrored partner. On the biped a single long sole
      // bears weight at both ends. Use its actual width at each station.
      Point3 lo{100,0,100},hi{-100,0,-100};
      unsigned sole=0;
      for (const auto& p:vertices) if (std::abs(p.y-lowest)<1e-6) {
        ++sole;
        lo.x=(std::min)(lo.x,p.x); hi.x=(std::max)(hi.x,p.x);
        lo.z=(std::min)(lo.z,p.z); hi.z=(std::max)(hi.z,p.z);
      }
      if (sole!=(scout ? 3u : rearSole ? 5u : 4u) || hi.x>=0 || hi.z-lo.z<=.1) throw std::runtime_error("missing walker sole");
      if (scout) {
        // Two 22 mm strips lie inside the triangular toe, including the 5 cm rolling radius.
        for (const double z:{-.18,.01})
          c.axles.push_back({{.272,.05-com.y+neutral,com.z-z},.05,.022});
      } else if (biped || huge) {
        // The city walker's broad plates are 0.8 m thick. Contact the
        // ground at both ends without filling the space above the ankles.
        const double radius=huge ? .4 : .22;
        AddSoleEnds(c,vertices,lowest,lo.z,hi.z,radius);
      } else {
        const double radius=.5*(hi.z-lo.z);
        c.axles.push_back({{-.5*(lo.x+hi.x),radius-com.y+neutral,.5*(lo.z+hi.z)},radius,hi.x-lo.x});
      }
    }
    if (huge && (part==6 || part==21 || part==29 || part==44)) continue;
    for (auto& p:vertices) p.y=(std::max)(p.y,lowest+neutral-c.suspensionMinimum);
    hulls.push_back(std::move(vertices));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b) {
    return a.attachment.z<b.attachment.z;
  });
  if (biped) {
    // Keep the mass projection inside the short bearing soles during a
    // change of speed. The raised rear pads can engage independently.
    const double footSpan=c.axles.back().attachment.z-c.axles[c.axles.size()-2].attachment.z;
    c.stanceLeanRadians=std::atan2(.5*footSpan,com.y);
  }
  // On the two-foot model, 2 and 7 are the soles. The raised rear skid
  // consists of the two runners (14, 15) and their middle plate (17).
  if (biped) body.vehicleHull=PrepareFootedHull(hulls,{2,7,14,15,17});
  else if (scout) body.vehicleHull=PrepareFootedHull(hulls,{1,5});
  else body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

// The two medieval mounts share the same foot length and stance. Their
// toes have distinct widths and their bodies and tails have distinct hulls.
static LegacyMovementProfile BipedMount(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  const bool dinosaur=source.attribute=="Taxi.Attr.anl_00";
  const std::string name=dinosaur ? "anl_00" : "anl_01";
  if (source.model!="sk.taxi."+name || source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" ||
      source.linkedVehicleAttribute!="Vehicle.Attr."+name || source.linkedTaxiAttribute!=source.attribute ||
      source.vesselProfile!=(dinosaur ? "TankGenn2" : "TankGenn1"))
    throw std::runtime_error("unsupported biped mount: "+source.attribute);
  const Point3 com{0,2,.35};
  const auto parts=dinosaur ? 25 : 22;
  const ModelParts points{Baseline(context,source,dinosaur ? 10289159385741350429ULL : 6861117359811191554ULL,parts),com};
  LegacyMovementProfile result{dinosaur ? "dinosaur" : "chicken",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=dinosaur ? 2025 : 2026; body.mass=LegacySourceValue(source,"vessel.fMass");
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Tracked;
  auto& c=body.chassis;
  c.suspensionMinimum=.03;
  SetParkedChassis(c,source,true);
  c.holdStraightHeading=true;
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<parts;++i) {
    auto vertices=points({i});
    if (i==(dinosaur ? 15 : 2)) AddSoleEnds(c,vertices,-com.y,-.35,.35,.09);
    // Preserve the forefoot, ankle, tail and rider. Only the available bump
    // travel belongs to the sprung sole instead of the fixed shell.
    for (auto& p:vertices) p.y=(std::max)(p.y,neutral-c.suspensionMinimum-com.y);
    hulls.push_back(std::move(vertices));
  }
  c.stanceLeanRadians=std::atan2(.5*(c.axles.back().attachment.z-c.axles.front().attachment.z),com.y);
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyShipPlacement(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  struct Boat { const char* skin; const char* name; unsigned id; int count; std::uint64_t fingerprint; };
  static constexpr Boat boats[]={
      {"sk.ship.vhl_shp","sailing_ship",2033,21,605551445762566923ULL},
      {"sk.ship.stay","moored_ship",2065,21,605551445762566923ULL},
      {"sk.ship.gal","galley",2066,-1,6047603213660935643ULL},
      {"sk.ship.gal.king","royal_galley",2067,-1,7851803532571445467ULL},
      {"sk.Peop.cln_S00","sloop",2057,10,1101000613993485107ULL},
      {"sk.Peop.cln_smn2","submarine",2058,13,3614809445115751617ULL},
      {"sk.Peop.cln_smn1","submarine",2062,-1,17883947893315213376ULL},
      {"sk.peop.wtr_stem","steamer",2063,-1,10420850546145384048ULL},
      {"sk.peop.wtr_t06","swimming_turtle",2064,-1,17018068936141242371ULL},
      {"sk.taxi.wtr_boat","motorboat",2059,5,6895054922201366066ULL},
      {"sk.peop.wtr_boat","motorboat",2059,5,6895054922201366066ULL}};
  const auto* boat=std::find_if(std::begin(boats),std::end(boats),[&](const Boat& b){return source.model==b.skin;});
  const bool parked=source.key.family==LegacyUnitFamily::Taxi;
  if (!unit || boat==std::end(boats) || (parked ? source.linkedVehicleAttribute!="vehicle.attr.wtr_boat" ||
      source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" : source.key.family!=LegacyUnitFamily::People ||
      source.motionSource!="People.ON_WATER"))
    throw std::runtime_error("unsupported ship: "+source.attribute);
  const bool motor=boat->id==2059;
  const ModelParts points{Baseline(context,source,boat->fingerprint,boat->count),{}};
  std::vector<std::vector<Point3>> parts;
  for (int i=0;i<points.base.NumBodies();++i) parts.push_back(points({i}));
  const double mass=parked ? LegacySourceValue(source,"vessel.fMass") : 1000;
  double draft=parked ? 0 : -LegacySourceValue(source,"m_centerHeight")-source.bounds.minimum.y;
  const auto hull=PrepareVehicleHull(parts);
  if (motor) {
    // The original powered boat supplies its mass. Solve for the draft at
    // which its submerged volume displaces that mass of fresh water.
    double low=0,high=source.bounds.maximum.y-source.bounds.minimum.y;
    for (int i=0;i<24;++i) {
      draft=.5*(low+high);
      if (1000*DisplacementAtDraft(*hull,draft).volume<mass) low=draft;
      else high=draft;
    }
  } else if (draft<=0) {
    // A keel authored on the surface needs a working draft to displace
    // water. Six percent of beam is 35 cm on the Victorian sloop.
    draft=.06*(source.bounds.maximum.x-source.bounds.minimum.x);
  }
  const auto wet=DisplacementAtDraft(*hull,draft);
  if (wet.volume<=0 || (motor && std::abs(1000*wet.volume-mass)>1))
    throw std::runtime_error("no hydrostatic equilibrium for "+source.model);
  auto ballast=wet.center;
  ballast.y-=.04*draft;
  const auto com=LegacyModelToPhysicsLocal(ballast);
  for (auto& part:parts) for (auto& p:part) {
    p.x-=ballast.x; p.y-=ballast.y; p.z-=ballast.z;
  }
  LegacyMovementProfile result{boat->name,{},com,source.bounds.minimum.y};
  auto& body=result.body;
  body.unit=unit; body.profile=boat->id;
  body.mass=motor ? mass : 1000*wet.volume;
  body.motion=MotionKind::Boat; body.shape=ShapeKind::VehicleHull;
  body.boat.submersible=source.model=="sk.Peop.cln_smn2" || source.model=="sk.Peop.cln_smn1";
  body.vehicleHull=PrepareVehicleHull(parts);
  body.boat.draft=draft;
  body.boat.minimumDepth=parked ? draft : (std::max)(draft,LegacySourceValue(source,"m_maxDeep"));
  body.boat.speed=LegacySourceValue(source,parked ? "vessel.fMaxSpeed" : "m_speed");
  body.boat.reverseSpeed=parked ? LegacySourceValue(source,"vessel.fMaxBackSpeed") : 0;
  // The scripted submarine has only a cruising speed in People. Give its
  // propeller a low astern gear for turning away from a shoal.
  if (body.boat.submersible) body.boat.reverseSpeed=(std::min)(2.,.5*body.boat.speed);
  body.boat.turnRate=parked ? LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180 :
      LegacySourceValue(source,"m_rollSpeed");
  if (parked) body.boat.acceleration=body.boat.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
  return result;
}

LegacyMovementProfile PrepareLegacyCartPlacement(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  const bool mill=source.attribute=="Peop.Attr.vhl_ml" && source.model=="sk.peop.vhl_ml";
  const bool wagon=source.attribute=="Peop.Attr.vhl_wag" && source.model=="sk.peop.vhl_wag";
  if (!unit || source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.ON_OBJ" || !(mill || wagon))
    throw std::runtime_error("unsupported cart: "+source.attribute);
  const int parts=mill ? 29 : 16;
  const Point3 com=mill ? Point3{0,1.8,0} : Point3{0,1.15,1.7};
  const ModelParts points{Baseline(context,source,mill ? 6558123861781674037ULL : 467906656518287875ULL,parts),com};
  LegacyMovementProfile result{mill ? "mill_cart" : "horse_wagon",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=mill ? 2031 : 2032; body.mass=mill ? 2000 : 750;
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Wheeled;
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,"m_speed"); c.reverseSpeed=.5*c.speed;
  c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  // The powered mill can climb, brake and hold an 80% grade on dry ground.
  // Keep the wagon's independent limit. Its hoof contacts differ from tyres.
  if (mill) c.slopeRadians=std::atan(.80);
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  // Wagon parts 13 to 15 span the gap between the horse's feet. Two
  // pairs of hoof contacts carry them. Part 12 is the solid torso.
  const int solidParts=wagon ? 13 : parts;
  for (int i=0;i<solidParts;++i) {
    auto vertices=points({i});
    const bool wheel=mill ? (i==14 || i==16 || i==18 || i==20) : (i==3 || i==4);
    if (wheel) {
      AddModelWheel(c,vertices);
      continue;
    }
    hulls.push_back(std::move(vertices));
  }
  if (wagon) for (double z:{1.912,-1.7})
    c.axles.push_back({{.625,.15-com.y+neutral,com.z-z},.15,.25});
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b){return a.attachment.z<b.attachment.z;});
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyRaceBarrier(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.ON_OBJ" ||
      source.model!="sk.peop.kozly" || LegacySourceValue(source,"m_speed")!=0 || !unit)
    throw std::runtime_error("invalid race barrier: "+source.attribute);
  const Point3 com{0,1,0};
  const ModelParts points{Baseline(context,source,744312233866547101ULL,5),com};
  LegacyMovementProfile result{"race_barrier",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=2084; body.mass=60;
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Rigid;
  body.vehicleHull=PrepareLandingHull({points({0}),points({1}),points({2}),points({3}),points({4})});
  return result;
}

static LegacyMovementProfile Pusher(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.ON_OBJ" || !unit)
    throw std::runtime_error("invalid pusher source");
  const Point3 com{0,2.3,7.75};
  const ModelParts points{Baseline(context,source,2825221652020484133ULL,29),com};
  LegacyMovementProfile result{"steam_pusher",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=2085; body.mass=4500;
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Wheeled;
  auto& c=body.chassis;
  c.trailingSupportAxles=2;
  c.speed=LegacySourceValue(source,"m_speed"); c.reverseSpeed=.5*c.speed;
  c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<29;++i) {
    auto v=points({i});
    if (i==6 || i==8 || i==19) {
      AddModelWheel(c,v,i==6);
      continue;
    }
    if (i==16 || i==28) {
      if (i==28) {
        double rear=100,front=-100;
        for (const auto p:v) if (std::abs(p.y+com.y)<1e-6) {
          rear=(std::min)(rear,p.z); front=(std::max)(front,p.z);
        }
        AddSoleEnds(c,v,-com.y,rear,front,.15);
      }
      for (auto& p:v) p.y=(std::max)(p.y,neutral-c.suspensionMinimum-com.y);
    }
    hulls.push_back(std::move(v));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b){return a.attachment.z<b.attachment.z;});
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

std::optional<LegacyMovementProfile> SelectLegacyRoadVehicle(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  if (source.model=="sk.Tank.cln_f09") return Pusher(context,source,unit);
  struct RoadModel {
    const char* model;
    const char* parked;
    const char* name;
    unsigned id;
    int parts;
    std::uint64_t fingerprint;
    Point3 com;
    std::vector<int> wheels;
    double mass=1000;
  };
  static const RoadModel vehicles[]={
      {"sk.Peop.cln_f08","sk.Taxi.cln_f08","steam_car",2050,13,13493606742345315945ULL,{0,1.4,0},{7,8,11,12}},
      {"sk.Peop.lorr_f0b","","lorry",2051,26,15211331188135560091ULL,{0,1,-1.1},{0,1,2,3}},
      {"sk.car.car_tral","","transporter",2083,23,15109698294197855846ULL,{0,2.5,13.25},{0,1,2,3,4,5,14,15,16,17,18,19},14000},
      {"sk.peop.wtr_t01","sk.taxi.wtr_t01","wtr_t01",2052,18,10504816435664122630ULL,{0,.85,-.3},{2,3,4,5}},
      {"sk.peop.wtr_t02","","wtr_t02",2053,19,3303507077251336610ULL,{0,1.05,.25},{4,5,6,14}},
      {"","sk.taxi.wtr_t05","wtr_t05",2054,27,1560247655981316102ULL,{0,1.2,-.1},{2,3,4,5}}};
  const bool parked=source.key.family==LegacyUnitFamily::Taxi;
  if (source.model.empty()) return std::nullopt;
  const auto* model=std::find_if(std::begin(vehicles),std::end(vehicles),[&](const RoadModel& v){
    return source.model==(parked ? v.parked : v.model);
  });
  if (model==std::end(vehicles)) return std::nullopt;
  if (!unit || (parked ? source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" ||
      source.linkedTaxiAttribute!=source.attribute || source.linkedVehicleAttribute.empty() :
      source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.ON_OBJ"))
    throw std::runtime_error("invalid road vehicle source: "+source.attribute);
  const ModelParts points{Baseline(context,source,model->fingerprint,model->parts),model->com};
  LegacyMovementProfile result{model->name,{},model->com,source.bounds.minimum.y};
  auto& body=result.body;
  body.unit=unit; body.profile=model->id; body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Wheeled;
  const auto value=[&](const char* key){return LegacySourceValue(source,key);};
  body.mass=parked ? value("vessel.fMass") : model->mass;
  auto& c=body.chassis;
  if (parked) SetParkedChassis(c,source);
  else {
    c.speed=value("m_speed"); c.reverseSpeed=.5*c.speed; c.pivotTurnRate=value("m_rollSpeed");
  }
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<model->parts;++i) {
    auto v=points({i});
    if (std::find(model->wheels.begin(),model->wheels.end(),i)!=model->wheels.end()) AddModelWheel(c,v);
    else hulls.push_back(std::move(v));
  }
  if (c.axles.size()*2!=model->wheels.size()) throw std::runtime_error("road wheel pairing failed: "+source.model);
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b){return a.attachment.z<b.attachment.z;});
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

static LegacyMovementProfile SteamArmour(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  const bool fourFeet=source.model=="sk.Taxi.cln_f03";
  if ((!fourFeet && source.model!="sk.Taxi.cln_f05") || source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" ||
      source.linkedVehicleAttribute!=(fourFeet ? "Vehicle.Attr.f03" : "Vehicle.Attr.otank") ||
      source.linkedTaxiAttribute!=source.attribute)
    throw std::runtime_error("invalid steam armour source: "+source.attribute);
  const Point3 com=fourFeet ? Point3{0,3,1.7} : Point3{0,1.8,2.54};
  const auto count=fourFeet ? 32 : 16;
  const ModelParts points{Baseline(context,source,fourFeet ? 14402527372849280347ULL : 2255798339851867546ULL,count),com};
  LegacyMovementProfile result{fourFeet ? "steam_walker" : "steam_tank",{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=fourFeet ? 2055 : 2056;
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Tracked; body.mass=LegacySourceValue(source,"vessel.fMass");
  auto& c=body.chassis;
  SetParkedChassis(c,source);
  if (fourFeet && LegacySourceValue(source,"vessel.bAllowStrafe")!=0) {
    c.articulatedPads=true; c.strafeSpeed=LegacySourceValue(source,"vessel.fMaxStrafeSpeed");
  }
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<count;++i) {
    auto v=points({i});
    if (fourFeet ? i==24 || i==29 : i==2) {
      double rear=100,front=-100;
      for (const auto& p:v) if (std::abs(p.y+com.y)<1e-6) {
        rear=(std::min)(rear,p.z); front=(std::max)(front,p.z);
      }
      AddSoleEnds(c,v,-com.y,rear,front,fourFeet ? .32 : .55);
      if (!fourFeet) {
        auto middle=c.axles.back(); middle.attachment.z=.5*(front+rear);
        c.axles.push_back(middle);
      }
    }
    for (auto& p:v) p.y=(std::max)(p.y,c.suspensionMaximum-c.restCompression-c.suspensionMinimum-com.y);
    hulls.push_back(std::move(v));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b){return a.attachment.z<b.attachment.z;});
  // The four soles also carry load on their edges when a heel or toe
  // reaches the end of its suspension travel on uneven ground.
  body.vehicleHull=fourFeet ? PrepareFootedHull(hulls,{12,17,24,29}) : PrepareVehicleHull(hulls);
  return result;
}

static LegacyMovementProfile AmphibiousMount(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  const bool hopper=source.model=="sk.taxi.srg_ghop";
  if ((!hopper && source.model!="sk.taxi.wtr_t06") || source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" ||
      source.linkedVehicleAttribute!=(hopper ? "vehicle.attr.srg_ghop" : "vehicle.attr.wtr_t06") ||
      source.linkedTaxiAttribute!=source.attribute)
    throw std::runtime_error("invalid amphibious mount: "+source.attribute);
  const Point3 com=hopper ? Point3{0,1.8,6} : Point3{0,1.1,1.1};
  const int count=hopper ? 31 : 20;
  const ModelParts points{Baseline(context,source,hopper ? 15757807155503050852ULL : 17018068936141242371ULL,count),com};
  LegacyMovementProfile result{hopper ? "grasshopper" : "turtle",{},com,source.bounds.minimum.y};
  const auto value=[&](const char* key){return LegacySourceValue(source,key);};
  auto& body=result.body;
  body.unit=unit; body.profile=hopper ? 2060 : 2061; body.mass=value("vessel.fMass");
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Tracked;
  auto& c=body.chassis;
  SetParkedChassis(c,source);
  // The old sphere can compress by ten metres on the grasshopper. Use the
  // authored step height as the upward reach of its physical feet.
  c.suspensionMaximum=(std::min)(c.suspensionMaximum,c.suspensionMinimum+c.restCompression+value("vessel.fStepUp"));
  c.articulatedPads=true; c.strafeSpeed=value("vessel.fMaxStrafeSpeed");
  const auto neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<count;++i) {
    auto v=points({i});
    if (hopper ? (i==21 || i==24 || i==27) : (i==6 || i==7)) {
      const double low=std::min_element(v.begin(),v.end(),[](Point3 a,Point3 b){return a.y<b.y;})->y;
      // Three vertices form each insect sole. A turtle flipper bears along
      // its two low outer corners, sloped by as much as 9 cm in this pose.
      double left=100,right=-100,rear=100,front=-100;
      for (const auto p:v) if (p.y<=low+(hopper ? .001 : .09)) {
        left=(std::min)(left,p.x); right=(std::max)(right,p.x);
        rear=(std::min)(rear,p.z); front=(std::max)(front,p.z);
      }
      const double radius=(std::min)(.25,.5*(front-rear));
      if (right>=0 || right<=left || radius<.05) throw std::runtime_error("missing amphibian sole");
      c.axles.push_back({{-.5*(left+right),low+radius+neutral,.5*(front+rear)},radius,right-left});
    }
    for (auto& p:v) p.y=(std::max)(p.y,result.soleY-com.y+neutral-c.suspensionMinimum);
    hulls.push_back(std::move(v));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b){return a.attachment.z<b.attachment.z;});
  body.vehicleHull=PrepareVehicleHull(hulls);
  auto& swim=body.swim;
  swim.enabled=value("vessel.bSwimming")!=0; swim.speed=value("vessel.fSwimmingSpeed");
  swim.strafeSpeed=value("vessel.fSwimmingStrafeSpeed"); swim.verticalSpeed=swim.strafeSpeed;
  swim.acceleration=swim.speed/value("vessel.fSwimmingAccelTime");
  swim.turnRate=c.pivotTurnRate; swim.angularAcceleration=swim.turnRate/value("vessel.fMaxTurnSpeedTime");
  return result;
}

LegacyMovementProfile PrepareLegacyCrawlerPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool segmented=source.attribute=="Peop.Attr.msl_torp" && source.model=="sk.People.msl_torp";
  const bool rings=source.attribute=="Peop.Attr.vhl_cpil" && source.model=="sk.People.vhl_cpil";
  if (source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.ON_LAND" ||
      !(segmented || rings) || !unit) throw std::runtime_error("unsupported ground crawler: "+source.attribute);
  const int parts=segmented ? 5 : 23;
  const Point3 com=segmented ? Point3{0,source.bounds.minimum.y+.8,source.bounds.center.z} : Point3{0,2,.96};
  const ModelParts points{Baseline(context,source,segmented ? 13176283200697137423ULL : 16477314771134844114ULL,parts),com};
  LegacyMovementProfile result{segmented ? "crawler_torpeda" : "crawler_polzun",{},com,source.bounds.minimum.y};
  auto& body=result.body;
  body.unit=unit; body.profile=segmented ? 2010 : 2011;
  body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Tracked;
  body.mass=segmented ? 600 : 3500;
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,"m_speed"); c.reverseSpeed=.5*c.speed;
  c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  c.suspensionMinimum=.04; c.suspensionMaximum=segmented ? 1.16 : .43; c.restCompression=segmented ? .32 : .13;
  // Both crawlers bear on successive transverse members. Apply traction at
  // their loaded contact points, including the moment needed to turn in place.
  c.articulatedPads=true;
  if (segmented) {
    // Its authored ON_LAND routes continue along the terrain beneath the waterline.
    c.canDriveSubmerged=true;
    c.slopeRadians=1.0471975511965976;
    c.trackLateralFriction=2;
  }
  const double bottom=result.soleY-com.y;
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<parts;++i) {
    auto vertices=points({i});
    // Each segment has one low vertex. Each ring has a bottom crossbar
    // joining its sides. Sample the longitudinal position of the real sole.
    if (segmented || (i>=10 && (i-10)%4==0)) {
      double z=0; unsigned count=0;
      for (const auto p:vertices) if (std::abs(p.y-bottom)<1e-5) { z+=p.z; ++count; }
      if (count!=(segmented ? 1u : 4u)) throw std::runtime_error("invalid crawler contact geometry");
      const double radius=segmented ? .8 : .12;
      c.axles.push_back({{segmented ? .34 : .64,bottom+radius+neutral,z/count},radius,segmented ? .68 : 1.15});
    }
    for (auto& p:vertices) p.y=(std::max)(p.y,bottom+neutral-c.suspensionMinimum);
    hulls.push_back(std::move(vertices));
  }
  std::sort(c.axles.begin(),c.axles.end(),[](const ChassisAxle& a,const ChassisAxle& b) {
    return a.attachment.z<b.attachment.z;
  });
  // Keep the uphill end of a crossbar within suspension reach while the
  // downhill end carries weight. The COM must also stay over the frame.
  if (rings) {
    const double halfTrack=c.axles.front().attachment.x;
    c.stanceLeanRadians=(std::min)(std::atan2(halfTrack,-bottom),std::atan2(c.restCompression,2*halfTrack));
  }
  body.vehicleHull=PrepareVehicleHull(hulls);
  return result;
}

LegacyMovementProfile PrepareLegacyHighwayGroundPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  const bool robot=source.model=="sk.taxi.robot.medium" || source.model=="sk.htk.robot.medium";
  const bool tank=source.model=="sk.htk.tank.havy";
  const bool splitTrack=source.model=="sk.htk.tank.medium" &&
      (source.attribute=="Peop.Attr.Tank.Medium" || source.attribute=="Peop.Attr.Tank.Medium.Guide");
  const bool dozer=source.model=="sk.car.car_buld" && source.attribute=="Peop.Attr.Car.Buldoser";
  const bool taxi=source.key.family==LegacyUnitFamily::Taxi;
  const bool validTaxi=taxi && source.motionSource=="Taxi.parked/Vehicle.CVesselWheels" &&
      (robot ? (source.attribute=="Taxi.Attr.MRobot" || source.attribute=="Taxi.Attr.MRobot.Dead") &&
          source.model=="sk.taxi.robot.medium" && source.linkedVehicleAttribute=="Vehicle.Attr.MRobot" &&
          source.linkedTaxiAttribute=="Taxi.Attr.MRobot" && source.vesselProfile=="TankGenn3" :
          tank && source.attribute=="Taxi.Attr.HTank" && source.linkedVehicleAttribute=="Vehicle.Attr.HTank" &&
          source.linkedTaxiAttribute==source.attribute && source.vesselProfile=="TankGenn1");
  const bool validNPC=source.key.family==LegacyUnitFamily::People &&
      ((source.motionSource=="People.ON_OBJ" && ((source.model=="sk.htk.robot.medium" && source.attribute=="Peop.Attr.Robot.Medium") ||
       splitTrack || (tank && source.attribute=="Peop.Attr.Tank.Havy"))) || (dozer && source.motionSource=="People.ON_LAND"));
  if (!unit || !(validTaxi || validNPC)) throw std::runtime_error("unsupported highway vehicle: "+source.attribute);

  struct GroundModel { const char* name; unsigned id; int parts; std::uint64_t fingerprint; Point3 com; double mass; };
  constexpr GroundModel mediumWalker{"walker_medium",2016,35,7363560358041383427ULL,{0,3,.08},5000};
  constexpr GroundModel heavyTank{"tank_havy",2017,26,2940968983262611057ULL,{0,1.7,0},8000};
  constexpr GroundModel mediumTank{"tank_medium",2024,27,16638201189828470907ULL,{0,1.3,0},6000};
  // The campaign overlay lifts both implements for transit. Only that exact
  // mesh has clearance under the blade. Keep the stock working pose intact.
  constexpr std::uint64_t transportMesh=17612572227617354487ULL;
  const bool transport=dozer && source.bounds.vertexFingerprint==transportMesh;
  const GroundModel bulldozer{"bulldozer",2020,23,transport ? transportMesh : 3401715481052788157ULL,{0,2.8,0},7500};
  const auto& model=robot ? mediumWalker : dozer ? bulldozer : splitTrack ? mediumTank : heavyTank;
  const auto com=model.com;
  const ModelParts points{Baseline(context,source,model.fingerprint,model.parts),com};
  LegacyMovementProfile result{model.name,{},com};
  auto& body=result.body;
  body.unit=unit; body.profile=model.id; body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Tracked;
  body.mass=taxi ? LegacySourceValue(source,"vessel.fMass") : model.mass;
  auto& c=body.chassis;
  c.speed=LegacySourceValue(source,taxi ? "vessel.fMaxSpeed" : "m_speed");
  c.reverseSpeed=taxi ? LegacySourceValue(source,"vessel.fMaxBackSpeed") : c.speed*.5;
  c.pivotTurnRate=taxi ? LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180 :
      LegacySourceValue(source,"m_rollSpeed");
  if (taxi) {
    c.acceleration=c.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
    c.brakeAcceleration=c.speed/LegacySourceValue(source,"vessel.fStopTime");
    c.slopeRadians=LegacySourceValue(source,"vessel.fMaxClimbAngle")*3.14159265358979323846/180;
  }
  if (robot) {
    // Relative to the rest stance a leg can retract or extend by one step.
    LegacyUnitProfile driving;
    if (!taxi) legacy_profiles::VehicleAttribute(driving,context,"Vehicle.Attr.MRobot");
    const auto& vessel=taxi ? source : driving;
    const double step=LegacySourceValue(vessel,"vessel.fStepUp");
    c.suspensionMaximum=c.suspensionMinimum+2*step;
    c.restCompression=step;
    c.slopeRadians=LegacySourceValue(vessel,"vessel.fMaxClimbAngle")*3.14159265358979323846/180;
    if (LegacySourceValue(vessel,"vessel.bAllowStrafe"))
      c.strafeSpeed=LegacySourceValue(vessel,"vessel.fMaxStrafeSpeed");
  }
  if (tank) {
    // The city's Tank1 chassis has a half-metre normal spring travel and
    // two metres of total travel on its long lower runs.
    c.suspensionMaximum=c.suspensionMinimum+(taxi ? LegacySourceValue(source,"vessel.fMaxRessoreWay") : 2.);
    c.restCompression=taxi ? LegacySourceValue(source,"vessel.fNormalRessoreWay") : .5;
    if (!taxi) c.slopeRadians=1.0471975511965977;
  }
  if (dozer) {
    // The leading edge of the track rises 1.13 m above the flat tread.
    // Allow the bogies to articulate across the uneven quarry floor.
    c.suspensionMaximum=1.28;
    c.restCompression=.50;
    if (transport) c.slopeRadians=.7853981633974483; // 1:1 sustained grade, still subject to contact and traction
  }
  // Collect the actual right sole across all its component meshes. The
  // matching left side shares the same fore/aft span and bearing width.
  double minX=100,maxX=0,back=100,front=-100,backInner=-100,frontInner=100;
  const double neutral=c.suspensionMaximum-c.restCompression;
  std::vector<std::vector<Point3>> hulls;
  for (int i=0;i<model.parts;++i) {
    auto vertices=points({i});
    const bool carriesWeight=!dozer || i==0 || i==6;
    for (auto& p:vertices) {
      if (carriesWeight && p.x>0 && std::abs(p.y+com.y)<1e-6) {
        minX=(std::min)(minX,p.x); maxX=(std::max)(maxX,p.x);
        back=(std::min)(back,p.z); front=(std::max)(front,p.z);
        if (p.z<0) backInner=(std::max)(backInner,p.z);
        if (p.z>0) frontInner=(std::min)(frontInner,p.z);
      }
      if (carriesWeight) p.y=(std::max)(p.y,neutral-c.suspensionMinimum-com.y);
    }
    hulls.push_back(std::move(vertices));
  }
  if (minX>=maxX || back>=0 || front<=0) throw std::runtime_error("missing physical sole: "+source.model);
  const double radius=robot ? .2 : .7;
  const unsigned stations=robot ? 2 : 5;
  const auto axle=[&](double z) {
    c.axles.push_back({{.5*(minX+maxX),radius-com.y+neutral,z},radius,maxX-minX});
  };
  if (splitTrack) {
    // Four independent treads have a physical gap between the bogies.
    for (double z:{back+radius,backInner-radius,frontInner+radius,front-radius}) axle(z);
  } else for (unsigned i=0;i<stations;++i)
    axle(back+radius+(front-back-2*radius)*i/(stations-1));
  if (robot) {
    // The outer shoe and two toe pieces on each foot touch the ground.
    body.vehicleHull=PrepareFootedHull(hulls,{7,19,29,30,31,32});
    c.articulatedPads=true;
    c.holdStraightHeading=true;
    c.uprightOnFeet=true;
  } else body.vehicleHull=dozer && !transport ? PrepareChassisHull(hulls,15) : PrepareVehicleHull(hulls);
  return result;
}

std::optional<LegacyMovementProfile> SelectLegacyHoverPlacement(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  struct Patrol {
    const char* attribute;
    const FlightModel& model;
    const char* name;
    unsigned id;
    double mass;
    const char* sharedAircraft=nullptr;
  };
  static constexpr Patrol patrols[]={
      {"Peop.Attr.cln_f00",autogyro,"patrol_autogyro",2040,1000},
      {"Peop.Attr.cln_f01",biplane,"patrol_biplane",2041,1000,"Taxi.Attr.cln_f01"},
      {"Peop.Attr.cln_f04",rotorcraft,"patrol_helicopter",2042,1000},
      {"Peop.Attr.shiz_f0a",balloon,"patrol_balloon",2043,2000},
      {"peop.attr.srg_dfly",dragonfly,"patrol_dragonfly",2075,1000},
      {"peop.attr.srg_duck",duck,"patrol_duck",2076,1000},
      {"peop.attr.war_t06",warship,"patrol_war_t06",2077,5000},
      {"Peop.Attr.provodnik",guideCrystal,"guide_crystal",2078,100},
      {"Peop.Attr.vhl_bee",bee,"patrol_bee",2079,1000},
      {"Peop.Attr.rat",bat,"patrol_bat",2080,10},
      {"Peop.Attr.vhl_hel",helix,"hover_helix",2027,1000},
      {"Peop.Attr.anl_02",flyingDragon,"flying_dragon",2028,1000},
      {"Peop.Attr.vhl_fly",patrolFly,"hover_vhl_fly",2012,2500},
      {"Peop.Attr.Flyer.Fly",cityFly,"patrol_fly",2018,1000},
      {"Peop.Attr.Flyer.Falcon",cityFalcon,"patrol_falcon",2019,1000},
      {"Peop.Attr.Car.StarCraft",cityShip,"city_ship",2022,15000},
      {"Peop.Attr.Car.StarCraft.Imm",cityShip,"city_ship",2022,15000},
      {"Peop.Attr.Train.Wagon",cityWagon,"city_train",2023,6000}};
  const auto sameSkin=[&](const Patrol& p){ return source.model==p.model.name; };
  auto* chosen=std::find_if(std::begin(patrols),std::end(patrols),[&](const Patrol& p){ return p.attribute==source.attribute; });
  if (chosen==std::end(patrols) && source.key.family==LegacyUnitFamily::People && source.motionSource=="People.NO_LAND")
    chosen=std::find_if(std::begin(patrols),std::end(patrols),sameSkin);
  if (chosen==std::end(patrols)) return std::nullopt;
  if (source.key.family!=LegacyUnitFamily::People || source.motionSource!="People.NO_LAND" || !unit)
    throw std::runtime_error("unsupported airborne patrol: "+source.attribute);
  if (chosen->sharedAircraft) {
    if (!sameSkin(*chosen)) throw std::runtime_error("unexpected patrol aircraft model: "+source.model);
    Baseline(context,source,chosen->model.fingerprint,chosen->model.parts);
    const auto taxi=legacy_profiles::TaxiArchetype(context,chosen->sharedAircraft);
    auto result=PrepareLegacyParkedProfile(context,taxi,unit);
    result.name=chosen->name;
    result.body.profile=chosen->id;
    return result;
  }
  LegacyMovementProfile result{chosen->name,{},chosen->model.com};
  result.fixedGuideway=&chosen->model==&cityWagon;
  auto& body=result.body;
  body.unit=unit; body.profile=chosen->id; body.shape=ShapeKind::VehicleHull;
  body.motion=MotionKind::Hover; body.mass=chosen->mass;
  body.vehicleHull=PrepareVehicleHull(FlightHull(context,source,chosen->model));
  auto& f=body.flight;
  f.speed=LegacySourceValue(source,"m_speed");
  f.reverseSpeed=f.strafeSpeed=f.climbSpeed=f.speed;
  f.turnRate=LegacySourceValue(source,"m_rollSpeed");
  f.liftingRotor=chosen->model.liftingRotor;
  return result;
}

static std::optional<LegacyMovementProfile> ParkedModel(SimulationContext& context,
    const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::Taxi || !unit)
    throw std::runtime_error("parked vehicle requires a Taxi source");
  if (source.attribute=="Taxi.Attr.CorpseFinal") {
    if (source.model!="sk.corpse.final" || source.linkedVehicleAttribute!="Vehicle.Attr.default" ||
        source.vesselProfile!="TankGenn0" || source.motionSource!="Taxi.parked/Vehicle.CVesselWheels")
      throw std::runtime_error("unexpected fallen pilot model or attribute");
    const ModelParts points{Baseline(context,source,12009535905605822481ULL,16),source.bounds.center};
    LegacyMovementProfile result{"fallen_pilot",{},points.com,source.bounds.minimum.y};
    auto& body=result.body;
    body.unit=unit; body.profile=2086; body.shape=ShapeKind::VehicleHull; body.motion=MotionKind::Rigid;
    body.mass=LegacySourceValue(source,"vessel.fMass");
    std::vector<std::vector<Point3>> hulls;
    for (int i=0;i<points.base.NumBodies();++i) hulls.push_back(points({i}));
    body.vehicleHull=PrepareLandingHull(hulls);
    return result;
  }
  if (source.attribute=="taxi.attr.vhl_roll") return PrepareLegacyRollerPlacement(context,source,unit);
  if (source.attribute=="taxi.attr.wtr_boat") return PrepareLegacyShipPlacement(context,source,unit);
  if (IsBipedMount(source)) return BipedMount(context,source,unit);
  if (source.attribute=="taxi.attr.srg_ghop" || source.attribute=="taxi.attr.wtr_t06") return AmphibiousMount(context,source,unit);
  if (source.attribute=="Taxi.Attr.cln_f03" || source.attribute=="Taxi.Attr.cln_f05") return SteamArmour(context,source,unit);
  if (source.attribute=="taxi.attr.war_t07" || source.attribute=="Taxi.Attr.Jeep") return PrepareLegacyJeepPlacement(context,source,unit);
  if (source.attribute=="taxi.attr.war_t00" || source.attribute=="taxi.attr.war_t01" || source.attribute=="Taxi.Attr.CarSmall")
    return PrepareLegacyTrackedPlacement(context,source,unit);
  if (source.attribute=="Taxi.Attr.MRobot" || source.attribute=="Taxi.Attr.MRobot.Dead" || source.attribute=="Taxi.Attr.HTank")
    return PrepareLegacyHighwayGroundPlacement(context,source,unit);
  if (auto road=SelectLegacyRoadVehicle(context,source,unit)) return std::move(*road);
  struct Aircraft {
    const char* attribute;
    const char* vehicle;
    const char* vessel;
    const FlightModel& model;
    const char* name;
    unsigned id;
    MotionKind motion;
    bool irregularSole;
  };
  static const Aircraft aircraft[]={
      {"Taxi.Attr.cln_f00","Vehicle.Attr.f00","Emveshka",autogyro,"autogyro",2044,MotionKind::Hover,true},
      {"Taxi.Attr.cln_f01","Vehicle.Attr.f01","Emveshka1",biplane,"biplane",2045,MotionKind::Plane,true},
      {"Taxi.Attr.cln_f04","Vehicle.Attr.helicop","Emveshka",rotorcraft,"helicopter",2046,MotionKind::Hover,true},
      {"taxi.attr.srg_dfly","vehicle.attr.srg_dfly","Emveshka",dragonfly,"dragonfly",2047,MotionKind::Hover,true},
      {"taxi.attr.srg_duck","vehicle.attr.srg_duck","Dragon",duck,"duck",2048,MotionKind::Plane,true},
      {"taxi.attr.war_t06","vehicle.attr.war_t06","Emveshka",warship,"hover_war_t06",2005,MotionKind::Hover,false},
      {"Taxi.Attr.Fly","Vehicle.Attr.Fly","Emveshka",cityFly,"hover_fly",2014,MotionKind::Hover,false},
      {"Taxi.Attr.vhl_fly","Vehicle.Attr.vhl_fly","Emveshka",patrolFly,"hover_vhl_fly",2012,MotionKind::Hover,true},
      {"Taxi.Attr.Falcon","Vehicle.Attr.Falcon","Emveshka1",cityFalcon,"plane_falcon",2015,MotionKind::Plane,false},
      {"Taxi.Attr.anl_02","Vehicle.Attr.anl_02","Dragon",parkedDragon,"dragon",2029,MotionKind::Hover,true},
      {"Taxi.Attr.vhl_hel","Vehicle.Attr.vhl_hel","Emveshka",helix,"helix",2030,MotionKind::Hover,true}};
  const auto* chosen=std::find_if(std::begin(aircraft),std::end(aircraft),[&](const Aircraft& a){return source.attribute==a.attribute;});
  if (chosen==std::end(aircraft)) return std::nullopt;
  if (source.linkedVehicleAttribute!=chosen->vehicle ||
      source.linkedTaxiAttribute!=source.attribute || source.vesselProfile!=chosen->vessel ||
      source.motionSource!=(chosen->motion==MotionKind::Plane ? "Taxi.parked/Vehicle.CVesselEmv.Plane" : "Taxi.parked/Vehicle.CVesselEmv.Emv"))
    throw std::runtime_error("unsupported parked vehicle: "+source.attribute);
  LegacyMovementProfile result{chosen->name,{},chosen->model.com,source.bounds.minimum.y};
  auto& body=result.body;
  body.unit=unit; body.profile=chosen->id;
  body.shape=ShapeKind::VehicleHull; body.motion=chosen->motion;
  const auto hulls=FlightHull(context,source,chosen->model);
  body.vehicleHull=chosen->irregularSole ? PrepareLandingHull(hulls) : PrepareSkidHull(hulls);
  body.mass=LegacySourceValue(source,"vessel.fMass");
  auto& f=body.flight;
  f.speed=LegacySourceValue(source,"vessel.fMaxSpeed");
  f.reverseSpeed=LegacySourceValue(source,"vessel.fMaxBackSpeed");
  f.strafeSpeed=LegacySourceValue(source,"vessel.fHorzStrafeSpeed");
  f.climbSpeed=LegacySourceValue(source,"vessel.fVertStrafeSpeed");
  f.acceleration=f.speed/LegacySourceValue(source,"vessel.fMaxSpeedTime");
  f.turnRate=LegacySourceValue(source,"vessel.fMaxTurnSpeed")*3.14159265358979323846/180;
  f.angularAcceleration=f.turnRate/LegacySourceValue(source,"vessel.fMaxTurnSpeedTime");
  if (body.motion==MotionKind::Plane) {
    f.minimumFlyingSpeed=LegacySourceValue(source,"vessel.fMinFlyingSpeed");
    f.gravity=LegacySourceValue(source,"vessel.g");
  }
  f.liftingRotor=chosen->model.liftingRotor;
  return result;
}

std::optional<LegacyMovementProfile> SelectLegacyParkedProfile(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  auto result=ParkedModel(context,source,unit);
  if (!result && !source.linkedTaxiAttribute.empty() && source.linkedTaxiAttribute!=source.attribute) {
    // Damaged variants reference the same drivable vehicle and skin. Only its
    // running gear is shared. Health, parking offset and script identity stay local.
    const auto standard=legacy_profiles::TaxiArchetype(context,source.linkedTaxiAttribute);
    if (standard.linkedVehicleAttribute==source.linkedVehicleAttribute && standard.model==source.model &&
        standard.motionSource==source.motionSource && standard.linkedTaxiAttribute==standard.attribute)
      result=ParkedModel(context,standard,unit);
  }
  if (result && IsChassis(result->body.motion)) SetChassisDriveOptions(result->body.chassis,source);
  return result;
}

LegacyMovementProfile PrepareLegacyParkedProfile(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  auto result=SelectLegacyParkedProfile(context,source,unit);
  if (!result) throw std::runtime_error("unsupported parked vehicle: "+source.attribute);
  return std::move(*result);
}

LegacyMovementProfile PrepareLegacyFixedGun(SimulationContext& context,const LegacyUnitProfile& source,UnitId unit) {
  if (source.key.family!=LegacyUnitFamily::Tank || !LegacySourceValue(source,"m_isCannon") ||
      LegacySourceValue(source,"maxSpeed")!=0 || !unit) throw std::runtime_error("expected stationary gun "+source.attribute);
  const auto& bounds=source.bounds;
  // Tank::getMatrix rotates about the authored mount, which may lie off the
  // centre of the bounding box of an asymmetric gun.
  const Point3 center{0,(bounds.minimum.y+bounds.maximum.y)*.5,0};
  const ModelParts points{Baseline(context,source,bounds.vertexFingerprint,bounds.firstBaseBodies),center};
  std::vector<std::vector<Point3>> hulls;
  for (int part=0;part<points.base.NumBodies();++part) hulls.push_back(points({part}));
  LegacyMovementProfile result{"fixed_gun",{},center,bounds.minimum.y};
  auto& body=result.body;
  body.unit=unit; body.profile=2090; body.motion=MotionKind::Fixed; body.shape=ShapeKind::VehicleHull;
  body.mass=LegacySourceValue(source,"massa");
  body.vehicleHull=PrepareLandingHull(hulls);
  return result;
}

std::optional<LegacyMovementProfile> ShareLegacyChassis(SimulationContext& context,const LegacyUnitProfile& source,
    const LegacyUnitProfile& donor,const LegacyMovementProfile& rig) {
  const bool parked=source.key.family==LegacyUnitFamily::Taxi;
  const bool tank=source.key.family==LegacyUnitFamily::Tank;
  if (!IsChassis(rig.body.motion) ||
      (parked ? source.motionSource!="Taxi.parked/Vehicle.CVesselWheels" || source.linkedTaxiAttribute!=source.attribute :
       tank ? source.motionSource!="Tank.model_drive" || LegacySourceValue(source,"maxSpeed")<=0 :
       source.motionSource!="People.ON_LAND" && source.motionSource!="People.ON_OBJ") ||
      source.bounds.vertexFingerprint!=donor.bounds.vertexFingerprint ||
      source.bounds.firstBaseBodies!=donor.bounds.firstBaseBodies) return std::nullopt;
  // The same vertex pool can be divided differently among the feet, wheels and hull.
  if (source.model!=donor.model) {
    const auto partPoints=[&](const std::string& name,int part) {
      auto& base=legacy_profiles::SkinModel(context,name)->BaseSet(0).Base(0);
      std::set<std::array<double,3>> result;
      for (const auto p:ModelParts{base,{}}({part})) result.insert({p.x,p.y,p.z});
      return result;
    };
    for (unsigned i=0;i<source.bounds.firstBaseBodies;++i)
      if (partPoints(source.model,i)!=partPoints(donor.model,i)) return std::nullopt;
  }
  auto model=rig;
  auto& body=model.body;
  auto& c=body.chassis;
  if (parked) {
    // Re-anchor the springs so changing suspension travel preserves the loaded stance.
    const auto oldNeutral=c.suspensionMaximum-c.restCompression;
    SetParkedChassis(c,source,IsBipedMount(donor));
    if (c.articulatedPads && LegacySourceValue(source,"vessel.bAllowStrafe")!=0)
      c.strafeSpeed=LegacySourceValue(source,"vessel.fMaxStrafeSpeed");
    for (auto& axle:c.axles) axle.attachment.y+=c.suspensionMaximum-c.restCompression-oldNeutral;
    body.mass=LegacySourceValue(source,"vessel.fMass");
    SetChassisDriveOptions(c,source);
  } else if (tank) {
    // model_drive advanced position by half its stored speed per second.
    c.speed=.5*LegacySourceValue(source,"maxSpeed");
    c.reverseSpeed=(std::min)(c.reverseSpeed,c.speed);
    c.pivotTurnRate=LegacySourceValue(source,"rotSpeed");
    body.mass=LegacySourceValue(source,"massa");
  } else {
    c.speed=LegacySourceValue(source,"m_speed");
    c.pivotTurnRate=LegacySourceValue(source,"m_rollSpeed");
  }
  return model;
}

}
