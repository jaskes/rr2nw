#include "GroundVehicleFollower.h"
#include "PhysicsArchiveIO.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace rr2nw::navigation {
using namespace physics;

namespace {
constexpr double spacing=.5;
constexpr double pi=3.141592653589793;
double TurningRadius(const BodyDefinition& body) {
  const auto bounds=GroundVehicleBounds(body);
  if (!bounds) return 0;
  return std::hypot(std::max(-bounds->minimum.x,bounds->maximum.x),
      std::max(-bounds->minimum.z,bounds->maximum.z));
}
}

std::optional<WalkerWallSearch> WalkerWallSearch::Begin(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const BodyState& state,const VehiclePathPoint& point) {
  if (!body.chassis.articulatedPads || !point.marker || point.use!=VehiclePathUse::Destination) return {};
  const double radius=TurningRadius(body);
  const auto p=state.pose.position;
  const auto q=state.pose.rotation;
  const auto goal=point.CenterAt(q);
  const double dx=goal.x-p.x,dz=goal.z-p.z,distance=std::hypot(dx,dz);
  if (distance<=point.radius || distance>radius+point.radius) return {};
  const double slope=body.chassis.slopeRadians;
  auto local=RotateVector({-q.x,-q.y,-q.z,q.w},{dx,0,dz});
  local.y=0;
  SurfaceId wall=0;
  double gap=0;
  Point3 normal{};
  if (!world.ChassisHullClearance(handle,local,slope,gap,nullptr,&wall,&normal) || !wall || world.IsTerrainSurface(wall)) return {};
  auto away=RotateVector(q,normal);
  const double length=std::hypot(away.x,away.z);
  if (length<.1) return {};
  away={away.x/length,0,away.z/length};
  auto retreat=RotateVector({-q.x,-q.y,-q.z,q.w},{radius*away.x,0,radius*away.z});
  retreat.y=0;
  WalkerWallSearch search;
  if (!world.ChassisHullClearance(handle,retreat,slope,search.room_)) return {};
  const auto forward=RotateVector(q,{0,0,1});
  search.heading_=std::atan2(forward.x,forward.z);
  search.radius_=radius;
  search.origin_=p;
  search.away_=away;
  return search;
}

std::array<double,WalkerWallSearch::headings+1> WalkerWallSearch::Turns() const {
  const double outward=std::atan2(away_.x,away_.z);
  // Keep the current stance first, then try both sides of the wall normal.
  std::array<double,headings+1> turns{};
  for (unsigned i=0;i<headings;++i) turns[i+1]=std::remainder(outward+2*pi*i/headings-heading_,2*pi);
  std::stable_sort(turns.begin()+1,turns.end(),[](double a,double b){return std::abs(a)<std::abs(b);});
  return turns;
}

struct WalkerWallSearch::Trial {
  Point3 arrival,site;
  double yaw;
  double pivot,walk;
};
WalkerWallSearch::Trial WalkerWallSearch::Plan(const VehiclePathPoint& point,double turn) const {
  const double yaw=heading_+turn;
  auto arrival=point.CenterAt({0,std::sin(yaw/2),0,std::cos(yaw/2)});
  if (inset_) {
    arrival.x+=.8*point.radius*away_.x;
    arrival.z+=.8*point.radius*away_.z;
  }
  const double d=back_*spacing;
  const Point3 site{origin_.x+d*away_.x,origin_.y,origin_.z+d*away_.z};
  const double span=std::hypot(arrival.x-site.x,arrival.z-site.z);
  return {arrival,site,yaw,std::ceil(radius_*std::abs(turn)/spacing),std::ceil(span/spacing)};
}

std::optional<WalkerWallApproach> WalkerWallSearch::Advance(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const VehiclePathPoint& point,unsigned samples) {
  if (!samples || Finished()) return {};
  SpawnRequest request;
  request.body=body;
  const auto fitPose=[&](Point3 center,double yaw)->std::optional<Pose> {
    request.pose={center,{0,std::sin(yaw/2),0,std::cos(yaw/2)}};
    request.supportMaximumY=center.y+body.chassis.suspensionMaximum;
    if (!world.SelectGroundLayer(request,point.terrainOnly)) return {};
    request.requiredSurface=point.requiredSurface;
    const auto fit=world.CheckPlacement(request);
    if (fit.status!=SpawnStatus::Created || std::abs(fit.pose.position.y-center.y)>point.verticalTolerance) return {};
    return fit.pose;
  };
  const auto turns=Turns();
  const auto nextTurn=[&] {
    ++turn_;
    if (Finished() && pass_==Pass::Deferred) {
      turn_=0;
      pass_=Pass::Exhaustive;
    }
    checkingArrival_=true;
    inset_=false;
    back_=sample_=0;
  };
  const auto nextSite=[&] {
    sample_=0;
    if (++back_*spacing>room_) nextTurn();
  };
  for (unsigned n=0;n<samples && !Finished();++n) {
    const double turn=turns[turn_];
    const auto [arrival,site,yaw,turnsAtSite,walk]=Plan(point,turn);
    if (checkingArrival_) {
      if (fitPose(arrival,yaw)) checkingArrival_=false;
      else if (!inset_) inset_=true;
      else nextTurn();
      continue;
    }

    // Check the exit before spending a full pivot on a blocked lane.
    // The horizontal chassis may clip a rise that the feet can climb.
    // If no preferred lane works, retry without this approximation.
    if (!sample_ && pass_!=Pass::Exhaustive) {
      const Quaternion facing{0,std::sin(yaw/2),0,std::cos(yaw/2)};
      if (!world.ClearHullMotion(handle,{site,facing},{arrival,facing})) {
        pass_=Pass::Deferred;
        nextSite();
        continue;
      }
    }

    // Sample zero is the retreat site. Subsequent samples rotate on
    // that spot and then move towards the qualified marker in one line.
    Point3 target=site;
    double facing=heading_;
    if (sample_>turnsAtSite) {
      const double t=(sample_-turnsAtSite)/walk;
      target={site.x+t*(arrival.x-site.x),site.y+t*(arrival.y-site.y),site.z+t*(arrival.z-site.z)};
      facing=yaw;
    } else if (sample_) facing+=turn*sample_/turnsAtSite;
    const auto pose=fitPose(target,facing);
    if (!pose || (sample_ && !world.ClearHullMotion(handle,previous_,*pose))) {
      nextSite();
      continue;
    }
    if (sample_==turnsAtSite+walk) {
      turn_=headings+1;
      VehiclePathPoint staging{site,.1,point.verticalTolerance,point.requiredSurface,point.terrainOnly};
      staging.step=WalkerStep{site,heading_};
      return WalkerWallApproach{staging,{arrival,yaw}};
    }
    previous_=*pose;
    ++sample_;
  }
  return {};
}

void WalkerWallSearch::WriteState(archive::Writer& out) const {
  out(origin_,away_,heading_,room_,turn_,back_,sample_,checkingArrival_,inset_,std::uint8_t(pass_));
  if (sample_) out(previous_.position,previous_.rotation);
}
WalkerWallSearch WalkerWallSearch::ReadState(archive::Reader& in,const BodyDefinition& body,const VehiclePathPoint& point) {
  WalkerWallSearch s;
  in(s.origin_,s.away_,s.heading_,s.room_,s.turn_,s.back_,s.sample_,s.checkingArrival_,s.inset_);
  s.pass_=Pass(in.Scalar<std::uint8_t>());
  archive::Expect(s.pass_<=Pass::Exhaustive);
  s.radius_=TurningRadius(body);
  archive::Expect(body.chassis.articulatedPads && point.marker && point.use==VehiclePathUse::Destination &&
      s.radius_>0 && s.room_>=0 && s.room_<=s.radius_+1.e-5 && s.back_*spacing<=s.room_ &&
      std::abs(s.heading_)<=pi && s.away_.y==0 && std::abs(std::hypot(s.away_.x,s.away_.z)-1)<1.e-6 &&
      !s.Finished() && (!s.checkingArrival_ || (!s.back_ && !s.sample_)));
  if (s.sample_) {
    in(s.previous_.position,s.previous_.rotation);
    const auto trial=s.Plan(point,s.Turns()[s.turn_]);
    archive::Expect(std::isfinite(trial.walk) && s.sample_<=trial.pivot+trial.walk);
  }
  return s;
}

std::optional<WalkerWallApproach> FindWalkerWallApproach(const PhysicsWorld& world,BodyHandle handle,
    const BodyDefinition& body,const BodyState& state,const VehiclePathPoint& point) {
  auto search=WalkerWallSearch::Begin(world,handle,body,state,point);
  if (!search) return {};
  return search->Advance(world,handle,body,point,std::numeric_limits<unsigned>::max());
}
}
