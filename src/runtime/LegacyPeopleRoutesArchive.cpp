#include "LegacyPeopleMovement.h"
#include "LegacyUnitProfilesInternal.h"
#include "NavigationArchive.h"
#include "PlaneFollower.h"
#include "FollowingSlot.h"
#include "obase/people/People.h"
#include "obase/tank/Tank.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include <algorithm>
#include <cstdlib>
#include <limits>

namespace rr2nw::physics {
using namespace navigation;
namespace {
constexpr std::uint32_t patrolMagic=0x31544552,orderMagic=0x32544552; // RET1, RET2
constexpr std::uint32_t pointOrderMagic=0x33544552; // RET3
// ARC2 records unconfirmed grade estimates. ARC1 has no such bit and
// cannot be interpreted as ARC2, even inside a mismatched diagnostic save.
constexpr std::uint32_t steeringExtension=0x32435241; // ARC2
constexpr std::uint32_t dispatchExtension=0x32505344; // DSP2
constexpr std::uint32_t patrolTurnExtension=0x31444e42; // BND1
constexpr std::uint32_t fullLockTurnExtension=0x314e5254; // TRN1
constexpr std::uint32_t turnExtension=0x324e5254; // TRN2
constexpr std::uint32_t markerExtension=0x314b524d; // MRK1
constexpr std::uint32_t arrivalExtension=0x31525444; // DTR1
constexpr std::uint32_t detourExtension=0x32525444; // DTR2
constexpr std::uint32_t wallExtension=0x314c4157; // WAL1
constexpr std::uint32_t groundBakeExtension=0x314b4142; // BAK1
constexpr std::uint32_t selectedBakeExtension=0x324b4142; // BAK2
constexpr std::uint32_t trafficBakeExtension=0x334b4142; // BAK3
constexpr std::uint32_t dutyExtension=0x31595544; // DUY1
constexpr std::uint32_t followExtension=0x31574c46; // FLW1
std::uint64_t CourseFingerprint(const LegacyPeopleRoute& source) {
  archive::Writer out;
  out.Blob(source.name);
  out.Count(source.nodes.size());
  for (const auto& point:source.nodes) out(point);
  WriteIndex(out,source.repeatFrom);
  return archive::Checksum(out.bytes,out.bytes.size());
}
template<class IO,class Route> void Obstruction(IO& io,Route& r) {
  io(r.bumper.unit,r.bumper.surface,r.bumper.behind,r.waitingRegion.minimum,r.waitingRegion.maximum);
}
template<class IO,class Box> void Footprint(IO& io,Box& box) {
  io(box.top);
  for (auto& corner:box.base) io(corner);
}
template<class IO,class Course> void Passing(IO& io,Course& p) {
  io(p.via,p.destination,p.trafficDirection,p.rearClearance);
}
template<class IO,class Route> void Timing(IO& io,Route& r) {
  io(r.detourAttempts,r.detours,r.prepared,r.finished,r.blocked,r.retryTick,r.progressTick,r.speed);
}
template<class IO,class State> void BakeGrid(IO& io,State& state) {
  auto& a=state.area;
  auto& g=state.grid;
  io(a.x,a.z,a.width,a.height,state.tilesBuilt,g.cellSize,g.cellHeight,g.tileSize,
      g.maximumTiles,g.maximumSpansPerTile,g.maximumTriangleVisits,g.maximumPolygonsPerTile,g.triangulateDenseContours);
}
bool ValidBounds(const Bounds& b) {
  return b.minimum.x<=b.maximum.x && b.minimum.y<=b.maximum.y && b.minimum.z<=b.maximum.z;
}
}

std::vector<std::uint8_t> LegacyPeopleMovement::CaptureRoutes(std::uint64_t arenaFingerprint) const {
  if (!arenaFingerprint) throw std::logic_error("route checkpoint requires its Arena");
  archive::Writer out;
  const bool hasOrders=std::any_of(routes_.begin(),routes_.end(),[](const auto& entry){return entry.second.tank!=nullptr;});
  const bool hasPoints=std::any_of(routes_.begin(),routes_.end(),[](const auto& entry){return entry.second.pointOrder!=0;});
  out(hasPoints ? pointOrderMagic : hasOrders ? orderMagic : patrolMagic,arenaFingerprint,session_.World().TickNumber());
  out.Count(routes_.size());
  for (const auto& [unit,r]:routes_) {
    out(unit);
    if (hasPoints) out(r.pointOrder);
    if (r.pointOrder) out(std::uint8_t(r.pointFailure));
    if (!r.Patrol()) out(r.source.nodes.front(),r.source.nodes.back(),r.arrivalRadius);
    out(CourseFingerprint(r.source),r.source.previous,r.source.next,r.Previous(),r.Next());
    out(std::uint8_t(r.motion),r.walkingChassis);
    Timing(out,r);
    out(std::isfinite(r.bestDistance)); if (std::isfinite(r.bestDistance)) out(r.bestDistance);
    out(r.blocker.unit);
    Obstruction(out,r);
    out.Count(r.blockedBy.size());
    for (const auto& [other,box]:r.blockedBy) {
      out(other);
      Footprint(out,box);
    }
    out.Count(r.waitingObstacles.size());
    for (const auto& box:r.waitingObstacles) out(box.minimum,box.maximum);
    out(bool(r.passing));
    if (r.passing) {
      Passing(out,*r.passing);
      out(r.trafficOwner,r.trafficNode,r.passingLeg);
    }
    out(bool(r.vehicle));
    if (r.vehicle) r.vehicle->WriteState(out);
    // The ordinary ground follower owns a copy of the mission path. A
    // temporary yielding follower instead owns only its steps to the shoulder.
    if (!r.vehicle || r.passing) WritePath(out,r.path);
    out.Count(r.nodes.size());
    for (const auto index:r.nodes) WriteIndex(out,index);
    WriteIndex(out,r.repeat); out.Count(r.target);
    if (r.motion==MotionKind::Hover) r.hover.WriteState(out);
    if (r.motion==MotionKind::Boat) r.ship.WriteState(out);
  }
  const auto waiting=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.dispatch);});
  if (waiting) {
    out(dispatchExtension); out.Count(waiting);
    for (const auto& [unit,r]:routes_) if (r.dispatch) out(unit,r.dispatch->first,r.dispatch->second,r.departure);
  }
  const auto pending=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.steeringSearch);});
  if (pending) {
    out(steeringExtension); out.Count(pending);
    for (const auto& [unit,r]:routes_) if (r.steeringSearch) { out(unit); r.steeringSearch->WriteState(out); }
  }
  const auto bends=std::count_if(routes_.begin(),routes_.end(),[](const auto& p) {
    return p.second.patrolTurn || p.second.usingPatrolTurn;
  });
  if (bends) {
    out(patrolTurnExtension); out.Count(bends);
    for (const auto& [unit,r]:routes_) if (r.patrolTurn || r.usingPatrolTurn) {
      out(unit,r.usingPatrolTurn);
      if (!r.usingPatrolTurn) r.patrolTurn->Write(out);
    }
  }
  const auto turns=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.turnaround);});
  if (turns) {
    out(turnExtension); out.Count(turns);
    for (const auto& [unit,r]:routes_) if (r.turnaround) { out(unit); r.turnaround->WriteState(out); }
  }
  const auto markers=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.markerSearch);});
  if (markers) {
    out(markerExtension); out.Count(markers);
    for (const auto& [unit,r]:routes_) if (r.markerSearch) { out(unit); r.markerSearch->WriteState(out); }
  }
  const auto detours=std::count_if(routes_.begin(),routes_.end(),[](const auto& p){return bool(p.second.detourSearch);});
  if (detours) {
    out(detourExtension); out.Count(detours);
    for (const auto& [unit,r]:routes_) if (r.detourSearch) { out(unit); r.detourSearch->WriteState(out); }
  }
  const auto walls=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.wallSearch);});
  if (walls) {
    out(wallExtension); out.Count(walls);
    for (const auto& [unit,r]:routes_) if (r.wallSearch) { out(unit); r.wallSearch->WriteState(out); }
  }
  const auto baking=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.groundBake);});
  if (baking) {
    const bool traffic=std::any_of(routes_.begin(),routes_.end(),[](const auto& entry) {
      const auto& job=entry.second.groundBake;
      return job && job->HasTraffic();
    });
    out(traffic ? trafficBakeExtension : selectedBakeExtension); out.Count(baking);
    for (const auto& [unit,r]:routes_) if (r.groundBake) {
      const auto saved=r.groundBake->Checkpoint();
      out(unit); BakeGrid(out,saved);
      out(std::uint64_t(saved.grid.scratchBytes),std::uint64_t(saved.grid.residentBytes));
      out.Count(saved.movingSurfaces.size());
      for (const auto& box:saved.movingSurfaces) out(box.minimum,box.maximum);
      out.Count(saved.grid.selectedTiles.size());
      for (const auto tile:saved.grid.selectedTiles) out(tile.x,tile.z);
      // Replay the original cuts, including surface obstacles. Today's
      // bumper and the live positions can already differ from this snapshot.
      if (traffic) {
        out.Count(saved.grid.obstacles.size());
        for (const auto& box:saved.grid.obstacles) Footprint(out,box);
      }
    }
  }
  const auto duties=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry) {
    return entry.second.guide || entry.second.duty==PointDuty::GuardPost;
  });
  if (duties) {
    out(dutyExtension); out.Count(duties);
    for (const auto& [unit,r]:routes_) if (r.guide || r.duty==PointDuty::GuardPost) {
      out(unit,bool(r.guide));
      if (r.guide) out(r.guide->companion,r.guide->spacing.resumeWithin,r.guide->spacing.waitBeyond,std::uint8_t(r.guide->status));
    }
  }
  const auto following=std::count_if(routes_.begin(),routes_.end(),[](const auto& entry){return bool(entry.second.follow);});
  if (following) {
    out(followExtension); out.Count(following);
    for (const auto& [unit,r]:routes_) if (r.follow) {
      const auto& f=*r.follow;
      out(unit,f.leader,f.clearance,f.nextProbe,f.slot,f.waiting);
    }
  }
  return out.Seal();
}

std::optional<LegacyPeopleMovement::RestoredRoutes> LegacyPeopleMovement::PrepareRoutes(
    std::uint64_t arenaFingerprint,const std::vector<std::uint8_t>& bytes,const PhysicsWorld& candidate,
    const LegacyPhysicsSession::RestoredBindings& bindings) const {
  using archive::Expect;
  UnitId diagnosticUnit=0;
  try {
    auto in=archive::Reader::Open(bytes);
    RestoredRoutes result(this);
    result.tick=candidate.TickNumber();
    const auto format=in.Scalar<std::uint32_t>();
    Expect((format==patrolMagic || format==orderMagic || format==pointOrderMagic) && arenaFingerprint && in.Scalar<std::uint64_t>()==arenaFingerprint &&
        in.Scalar<std::uint64_t>()==result.tick);
    const auto owners=bindings.RouteOwners();
    const auto count=in.Count(owners.size());
    for (unsigned i=0;i<count;++i) {
      const auto unit=in.Scalar<UnitId>();
      diagnosticUnit=unit;
      const auto person=owners.find(unit);
      BodyDefinition body;
      Expect(person!=owners.end() && candidate.ReadDefinition(candidate.Find(unit),body));
      Route r;
      r.actor=person->second.actor;
      r.tank=person->second.tank;
      if (format==pointOrderMagic) in(r.pointOrder);
      if (r.pointOrder) {
        r.pointFailure=PointMotion(in.Scalar<std::uint8_t>());
        Expect(r.pointFailure==PointMotion::Blocked || r.pointFailure==PointMotion::NoSupport ||
            r.pointFailure==PointMotion::NoPathInRepresentation || r.pointFailure==PointMotion::SearchLimit);
      }
      if (!r.Patrol()) {
        Expect(format!=patrolMagic && (!r.tank || IsChassis(body.motion) || body.motion==MotionKind::Fixed));
        Expect(!r.pointOrder || body.motion!=MotionKind::Fixed);
        r.source.name=legacy_profiles::Name(*g_arena.getContext(),r.Owner());
        r.source.nodes.resize(2);
        in(r.source.nodes.front(),r.source.nodes.back(),r.arrivalRadius);
        Expect(r.arrivalRadius>0);
      } else r.source=legacy_profiles::PeopleRoute(*g_arena.getContext(),*r.actor);
      Expect(in.Scalar<std::uint64_t>()==CourseFingerprint(r.source));
      const auto original=r.source.nodes.size();
      in(r.source.previous,r.source.next);
      Expect(std::size_t(r.source.previous)<original && std::size_t(r.source.next)<original);
      Expect(r.Patrol() || (r.source.previous==0 && r.source.next==1));
      const int previous=in.Scalar<int>(),next=in.Scalar<int>();
      r.SetTrace();
      r.motion=MotionKind(in.Scalar<std::uint8_t>());
      r.flight=body.flight;
      in(r.walkingChassis);
      Timing(in,r);
      Expect(previous==r.Previous() && next==r.Next());
      Expect(!r.pointOrder || !r.finished || r.prepared);
      Expect((r.motion==body.motion || (!r.prepared && r.motion==MotionKind::Rigid)) &&
          (!r.walkingChassis || body.chassis.articulatedPads) && r.progressTick<=result.tick && r.speed>=0);
      if (r.prepared && r.motion==MotionKind::Plane)
        r.wingCourse=PlanPlaneCourse(r.source.nodes,r.source.repeatFrom,r.flight,r.speed);
      r.bestDistance=in.Scalar<bool>() ? in.Scalar<double>() : std::numeric_limits<double>::infinity();
      Expect(r.bestDistance>=0);
      const auto blocker=in.Scalar<UnitId>();
      r.blocker=candidate.Find(blocker);
      // A waiting route may still observe a vehicle removed late in the saved
      // tick. Its first lookup must fail and wake the route in the usual way.
      if (blocker && !r.blocker.unit) r.blocker={blocker,0};
      Obstruction(in,r);
      Expect(ValidBounds(r.waitingRegion));
      const auto blocked=in.Count((in.end-in.pos)/(sizeof(UnitId)+13*sizeof(double)));
      for (unsigned n=0;n<blocked;++n) {
        const auto other=in.Scalar<UnitId>();
        GroundObstacle box;
        Footprint(in,box);
        for (const auto& corner:box.base) Expect(corner.y<=box.top);
        Expect(other && other!=unit && r.blockedBy.emplace(other,box).second);
      }
      const auto waiting=in.Count((in.end-in.pos)/(6*sizeof(double)));
      for (unsigned n=0;n<waiting;++n) {
        auto& box=r.waitingObstacles.emplace_back(); in(box.minimum,box.maximum);
        Expect(ValidBounds(box));
      }
      if (in.Scalar<bool>()) {
        auto& place=r.passing.emplace();
        Passing(in,place); in(r.trafficOwner,r.trafficNode,r.passingLeg);
        Expect(r.blocked && r.trafficOwner && r.trafficOwner==blocker && r.passingLeg<=2 && place.rearClearance>0 &&
            std::abs(std::hypot(place.trafficDirection.x,place.trafficDirection.z)-1)<1.e-6);
      }
      if (in.Scalar<bool>()) r.vehicle=GroundVehicleFollower::ReadState(in,session_.World(),candidate,unit);
      Expect(!r.passing || !IsChassis(r.motion) || r.vehicle);
      r.path=r.vehicle && !r.passing ? r.vehicle->Path() : ReadPath(in);
      const auto nodes=in.Count(in.end-in.pos);
      for (unsigned n=0;n<nodes;++n) r.nodes.push_back(ReadIndex(in,original));
      // Early RET1 writers could retain the authored repeat index while
      // waiting after a failed detour bake. A retry discards that entire path.
      const auto repeatLimit=!r.prepared && r.blocked ? (std::max)(r.path.size(),original+1) : r.path.size();
      r.repeat=ReadIndex(in,repeatLimit);
      r.target=in.Count((std::max)(std::size_t(1),r.path.size()));
      if (body.motion==MotionKind::Fixed) Expect(r.tank && r.motion==body.motion && !r.prepared && !r.blocked &&
          !r.vehicle && r.path.empty() && r.nodes.empty() && !r.repeat && !r.passing && r.speed==0);
      if (r.prepared) {
        Expect(r.path.size()==r.nodes.size() && !r.path.empty() && (r.finished || r.target<r.path.size()));
        const auto first=r.nodes.begin()+r.repeat.value_or(r.nodes.size()-1);
        if (r.WalkingPrefix()) {
          Expect(r.target>0 && r.nodes.front()==std::size_t(0) &&
              std::none_of(r.nodes.begin()+1,r.nodes.end(),[](auto n){return n.has_value();}) &&
              std::all_of(r.path.begin()+1,r.path.end(),[](const auto& p){return p.use==VehiclePathUse::Transit;}));
        } else Expect(std::any_of(first,r.nodes.end(),[](auto n){return n.has_value();}));
      }
      if (r.motion==MotionKind::Hover) {
        const bool guide=person->second.guideway;
        r.hover=HoverFollower::ReadState(in,body.flight,guide ? archive_.Directory() : std::filesystem::path{},
            guide ? LevelNavigationFiles(level_->identity) : GuidewayFileSource{});
      }
      if (r.motion==MotionKind::Boat) {
        BoatTrim trim;
        Expect(candidate.ReadBoatTrim(candidate.Find(unit),trim));
        r.ship=WaterFollower::ReadState(in,trim);
      }
      Expect(result.routes.emplace(unit,std::move(r)).second);
    }
    bool sawDispatch=false,sawBend=false,sawDetour=false,sawSteering=false,sawMarker=false,sawBake=false,sawDuty=false,sawFollow=false,sawWall=false,sawTurn=false;
    while (in.pos<in.end) {
      const auto extension=in.Scalar<std::uint32_t>();
      if (extension==steeringExtension) { Expect(!sawSteering); sawSteering=true; }
      else if (extension==dispatchExtension) { Expect(!sawDispatch); sawDispatch=true; }
      else if (extension==patrolTurnExtension) { Expect(!sawBend); sawBend=true; }
      else if (extension==turnExtension || extension==fullLockTurnExtension) { Expect(!sawTurn); sawTurn=true; }
      else if (extension==markerExtension) { Expect(!sawMarker); sawMarker=true; }
      else if (extension==detourExtension || extension==arrivalExtension) { Expect(!sawDetour); sawDetour=true; }
      else if (extension==wallExtension) { Expect(!sawWall); sawWall=true; }
      else if (extension==followExtension) { Expect(!sawFollow); sawFollow=true; }
      else if (extension==dutyExtension) { Expect(!sawDuty); sawDuty=true; }
      else { Expect((extension==groundBakeExtension || extension==selectedBakeExtension || extension==trafficBakeExtension) && !sawBake); sawBake=true; }
      const auto pending=in.Count(result.routes.size());
      for (unsigned i=0;i<pending;++i) {
        const auto found=result.routes.find(in.Scalar<UnitId>());
        Expect(found!=result.routes.end());
        auto& r=found->second;
        if (extension==dispatchExtension) {
          Expect(!r.dispatch);
          auto& slot=r.dispatch.emplace();
          in(slot.first,slot.second,r.departure);
          const auto plan=departures_.find(slot);
          Expect(plan!=departures_.end() && r.Patrol() && r.source.repeatFrom && r.motion==MotionKind::Wheeled);
          if (r.departure) {
            Expect(plan->second && r.departure>=result.tick && r.departure-result.tick<=plan->second &&
                r.departure>=plan->second);
            const auto start=r.departure-plan->second;
            Expect((std::max)(start,slot.second)-(std::min)(start,slot.second)<=PhysicsWorld::TicksPerSecond/4);
          }
          continue;
        }
        if (extension==followExtension) {
          Expect(!r.follow && !r.guide && r.duty==PointDuty::MoveTo && r.pointOrder);
          auto& f=r.follow.emplace();
          in(f.leader,f.clearance,f.nextProbe,f.slot,f.waiting);
          Expect(f.leader && f.leader!=found->first && f.clearance>0 && f.slot<navigation::FollowingSlot::Count && f.nextProbe<=result.tick+20);
          continue;
        }
        if (extension==dutyExtension) {
          Expect(!r.follow && !r.guide && r.duty==PointDuty::MoveTo);
          if (in.Scalar<bool>()) {
            Expect(r.motion==MotionKind::Character || IsChassis(r.motion) || r.motion==MotionKind::Drum ||
                r.motion==MotionKind::Boat || r.motion==MotionKind::Hover);
            auto& guide=r.guide.emplace();
            in(guide.companion,guide.spacing.resumeWithin,guide.spacing.waitBeyond);
            const auto status=in.Scalar<std::uint8_t>();
            Expect(guide.companion && guide.companion!=found->first && guide.spacing.resumeWithin>0 &&
                guide.spacing.waitBeyond>guide.spacing.resumeWithin && status<=std::uint8_t(GuideStatus::CompanionLost));
            guide.status=GuideStatus(status);
          } else {
            Expect(r.pointOrder!=0);
            r.duty=PointDuty::GuardPost;
          }
          continue;
        }
        if (extension==turnExtension || extension==fullLockTurnExtension) {
          Expect(r.Patrol() && r.motion==MotionKind::Wheeled && !r.prepared && !r.vehicle && !r.finished &&
              !r.blocked && !r.detourAttempts && !r.turnaround && !r.groundBake && !r.wallSearch &&
              r.path.empty() && r.nodes.empty() && !r.repeat && r.target==1 &&
              r.Previous()==r.source.previous && r.Next()==r.source.next);
          r.turnaround=WheeledTurnaround::ReadState(in,extension==fullLockTurnExtension);
          continue;
        }
        if (extension==patrolTurnExtension) {
          Expect(!r.patrolTurn && !r.usingPatrolTurn && r.Patrol() && r.source.repeatFrom &&
              r.motion==MotionKind::Wheeled && r.prepared && r.vehicle && !r.finished && r.target<r.nodes.size());
          in(r.usingPatrolTurn);
          if (!r.usingPatrolTurn) {
            const auto last=r.target+(r.nodes[r.target] ? 0u : 1u);
            BodyDefinition body;
            Expect(!r.passing && !r.steeringSearch && !r.blocked && last<r.nodes.size() && r.nodes[last] &&
                r.path[last].terrainOnly && r.path[last].marker && r.path[last].use==VehiclePathUse::Destination &&
                candidate.ReadDefinition(candidate.Find(found->first),body));
            r.patrolTurn=PatrolTurnCheck::Read(in,body.chassis,r.path[last].radius);
          }
          continue;
        }
        if (extension==markerExtension) {
          Expect(!r.markerSearch && !r.steeringSearch && r.Patrol() && r.prepared && !r.finished &&
              !r.blocked && r.vehicle && r.motion==MotionKind::Wheeled && r.target==r.vehicle->Next() &&
              r.nodes[r.target] && r.path[r.target].marker && r.path[r.target].use==VehiclePathUse::Destination);
          r.markerSearch=WheeledMarkerSearch::ReadState(in);
          continue;
        }
        if (extension==detourExtension || extension==arrivalExtension) {
          Expect(!r.detourSearch && !r.vehicle && !r.prepared && !r.finished && !r.blocked &&
              r.motion==MotionKind::Wheeled && (r.detourAttempts || r.pointOrder) &&
              r.path.empty() && r.nodes.empty() && !r.repeat);
          r.detourSearch=WheeledDetourSearch::ReadState(in,extension==arrivalExtension);
          continue;
        }
        if (extension==wallExtension) {
          Expect(!r.wallSearch && !r.groundBake && !r.vehicle && !r.prepared && !r.finished && !r.blocked &&
              r.walkingChassis && r.detourAttempts>0 && r.detourAttempts<3 && r.target==1 &&
              r.path.size()>1 && r.path.size()==r.nodes.size() && r.nodes[1]==std::size_t(r.source.next));
          BodyDefinition body;
          Expect(candidate.ReadDefinition(candidate.Find(found->first),body));
          r.wallSearch=WalkerWallSearch::ReadState(in,body,r.path[1]);
          continue;
        }
        if (extension!=steeringExtension) {
          if (extension==groundBakeExtension) Expect(format==pointOrderMagic && r.pointOrder);
          Expect(!r.groundBake && !r.turnaround && !r.prepared && !r.finished && !r.blocked &&
              r.path.empty() && r.nodes.empty() && (r.motion==MotionKind::Character || IsChassis(r.motion) || r.motion==MotionKind::Drum));
          GroundBakeCheckpoint saved;
          BakeGrid(in,saved);
          const auto scratch=in.Scalar<std::uint64_t>(),resident=in.Scalar<std::uint64_t>();
          Expect(scratch<=64u*1024*1024 && resident<=64u*1024*1024);
          saved.grid.scratchBytes=std::size_t(scratch); saved.grid.residentBytes=std::size_t(resident);
          const auto surfaces=in.Count((in.end-in.pos)/(6*sizeof(double)));
          for (unsigned n=0;n<surfaces;++n) {
            auto& box=saved.movingSurfaces.emplace_back(); in(box.minimum,box.maximum);
          }
          if (extension==selectedBakeExtension || extension==trafficBakeExtension) {
            const auto tiles=in.Count((std::min)(saved.grid.maximumTiles,8192u));
            for (unsigned n=0;n<tiles;++n) {
              auto& tile=saved.grid.selectedTiles.emplace_back(); in(tile.x,tile.z);
            }
          }
          if (extension==trafficBakeExtension) {
            const auto obstacles=in.Count((in.end-in.pos)/(13*sizeof(double)));
            for (unsigned n=0;n<obstacles;++n) Footprint(in,saved.grid.obstacles.emplace_back());
          }
          BodyDefinition body;
          Expect(candidate.ReadDefinition(candidate.Find(found->first),body));
          r.groundBake.emplace(level_,body,saved,&archive_,candidate);
          continue;
        }
        Expect(r.prepared && !r.finished && !r.blocked && r.vehicle && r.motion==MotionKind::Wheeled && !r.steeringSearch && !r.markerSearch);
        r.steeringSearch=WheeledApproachSearch::ReadState(in,r.path.size());
        Expect(r.target<=r.steeringSearch->Target());
      }
    }
    for (const auto& [unit,r]:result.routes) {
      if (r.departure) Expect(r.Routine()==UnitRoutine::Patrol && r.motion==MotionKind::Wheeled &&
          !r.prepared && !r.blocked && !r.finished && !r.passing && !r.detourAttempts && !r.turnaround &&
          !r.groundBake && !r.detourSearch && !r.wallSearch && r.path.empty() && r.nodes.empty() &&
          r.Previous()==r.source.previous && r.Next()==r.source.next);
      if (r.detourSearch) {
        Expect(!r.turnaround && !r.wallSearch && !r.markerSearch && !r.steeringSearch);
        if (r.detourSearch->StartedParking())
          Expect(r.groundBake && r.Routine()==UnitRoutine::Patrol && r.detourAttempts==1);
      }
      if (r.groundBake) Expect(r.groundBake->Finished()==bool(r.detourSearch));
      // Extensions may arrive in any order. A passing driver has a separate
      // follower and cannot be executing the prepared approach at the same time.
      if (!r.usingPatrolTurn && !r.patrolTurn) continue;
      Expect(r.Routine()==UnitRoutine::Patrol && !r.passing && !r.blocked && !r.detourAttempts &&
          !r.steeringSearch && !r.groundBake && !r.wallSearch && !r.detourSearch && !r.turnaround &&
          r.vehicle->Next()==r.target);
      if (r.patrolTurn) {
        Expect(!r.markerSearch || r.patrolTurn->fitted.empty());
        continue;
      }
      auto gate=r.target;
      while (gate<r.nodes.size() && !r.nodes[gate]) ++gate;
      Expect(gate<r.nodes.size() && r.path[gate].terrainOnly && r.path[gate].marker &&
          !r.path[gate].requiredSurface && r.path[gate].use==VehiclePathUse::Destination);
      // A through-marker fit can insert one steering disc just before the
      // authored gate once the last arc has been driven.
      auto end=gate;
      if (end && !r.nodes[end-1] && r.path[end-1].use==VehiclePathUse::Destination) {
        --end;
        Expect(r.target>=end && r.path[end].marker && !r.path[end].arc);
      }
      auto first=end;
      while (first && !r.nodes[first-1]) {
        const auto& point=r.path[--first];
        Expect(point.arc && point.marker && point.terrainOnly && !point.requiredSurface &&
            (point.use==VehiclePathUse::ReverseArc || point.use==VehiclePathUse::ForwardArc));
      }
      Expect(first && end-first>=2 && end-first<=PatrolTurn::maxLegs+1 &&
          r.path[first].use==VehiclePathUse::ReverseArc);
    }
    Expect(in.pos==in.end);
    return result;
  } catch (const archive::BadArchive&) { echo("Movement route archive rejected unit %u",unsigned(diagnosticUnit)); return {}; }
    catch (const std::runtime_error& e) { echo("Movement route archive rejected unit %u: %s",unsigned(diagnosticUnit),e.what()); return {}; }
}

void LegacyPeopleMovement::CommitRoutes(RestoredRoutes&& prepared) {
  if (prepared.target!=this || session_.World().TickNumber()!=prepared.tick)
    throw std::logic_error("route checkpoint belongs to a different level boundary");
  prepared.target=nullptr;
  routes_.swap(prepared.routes);
}
}
