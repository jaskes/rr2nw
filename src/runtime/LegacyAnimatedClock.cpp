#include "LegacyAnimatedClock.h"
#include "PhysicsArchiveIO.h"
#include "RecoveredStaticMechanismRuntime.h"

#include <cmath>
#include <limits>
#include <map>
#include <sstream>
#include <stdexcept>

#define LAST_H__SCENE
#include "game.h"

namespace rr2nw::physics {
namespace {
constexpr std::uint32_t clockArchiveMagic=0x314b434d; // MCK1
bool SameLease(SRecoveredMechanismClockLease a,SRecoveredMechanismClockLease b) {
  return a.generation==b.generation && a.owner==b.owner;
}
double AuthoredTime(double origin,std::uint64_t steps) {
  const double result=origin+static_cast<double>(steps)*PhysicsWorld::TickSeconds;
  if (!std::isfinite(result)) throw std::runtime_error("authored mechanism clock overflow");
  return result;
}
const char* ReasonName(SurfaceAnimationFailureReason reason) {
  switch (reason) {
    case SurfaceAnimationFailureReason::None: return "unspecified";
    case SurfaceAnimationFailureReason::Occupied: return "occupied";
    case SurfaceAnimationFailureReason::Invalid: return "invalid";
    case SurfaceAnimationFailureReason::SpeedLimit: return "speed-limit";
    case SurfaceAnimationFailureReason::OutOfBounds: return "out-of-bounds";
  }
  return "unknown";
}
bool MatchesPose(const PhysicsWorld& world,SurfaceId surface,const Pose& expected) {
  BodyState actual;
  if (!surface || !world.ReadSurface(surface,actual)) return false;
  const double x=actual.pose.position.x-expected.position.x;
  const double y=actual.pose.position.y-expected.position.y;
  const double z=actual.pose.position.z-expected.position.z;
  const auto& a=actual.pose.rotation; const auto& b=expected.rotation;
  const double orientation=std::abs(a.x*b.x+a.y*b.y+a.z*b.z+a.w*b.w);
  return x*x+y*y+z*z<=1e-8 && std::abs(orientation-1)<=1e-5;
}
bool MatchesMechanism(const PhysicsWorld& world,const LegacyAnimatedPlacementProposal& proposed) {
  for (const auto& part:proposed.rigid)
    if (!MatchesPose(world,world.SurfaceForPlacement(part.placement),part.pose)) return false;
  for (const auto& part:proposed.boxes) {
    const auto surface=world.SurfaceForBox(part.box);
    Point3 half;
    if (!MatchesPose(world,surface,part.pose) || !world.ReadSurfaceBox(surface,half) ||
        half.x!=part.halfExtents.x || half.y!=part.halfExtents.y || half.z!=part.halfExtents.z) return false;
  }
  return true;
}
}

struct LegacyAnimatedClockSnapshot::Data {
  WorldSnapshot world;
  SRecoveredMechanismClockLease lease;
  std::uint64_t worldTick=0;
  double origin=0;
  std::vector<std::uint64_t> steps;
};

struct LegacyAnimatedClock::Impl {
  enum class Phase { Committed, Preparing, Prepared, Faulted };
  struct Batch {
    std::vector<RigidSurfaceUpdate> rigid;
    std::vector<BoxSurfaceUpdate> boxes;
    double time=0;
  };
  const LegacyAnimatedGeometry& geometry;
  const LegacyAnimatedWorldMapping& mapping;
  PhysicsWorld& world;
  const double origin;
  const std::vector<std::uint32_t> placements;
  std::map<std::uint32_t,std::size_t> slots;
  std::vector<std::uint64_t> steps,stagedSteps;
  std::vector<double> times,stagedTimes;
  SRecoveredMechanismClockLease lease;
  Phase phase=Phase::Committed;
  std::uint64_t committedTick=0;

  Impl(CViewScene& scene,const LegacyAnimatedGeometry& source,
       const LegacyAnimatedWorldMapping& links,PhysicsWorld& owner,double initialTime)
      :geometry(source),mapping(links),world(owner),origin(initialTime),
       placements(source.PlacementIndices()),steps(placements.size(),0),
       stagedSteps(placements.size(),0),times(placements.size(),initialTime),
       stagedTimes(placements.size(),initialTime),committedTick(owner.TickNumber()) {
    if (!std::isfinite(initialTime) || initialTime+PhysicsWorld::TickSeconds<=initialTime)
      throw std::runtime_error("invalid initial mechanism clock");
    std::vector<SRecoveredMechanismClockAssignment> assignments;
    assignments.reserve(placements.size());
    for (std::size_t i=0; i<placements.size(); ++i) {
      const auto placement=placements[i];
      if (placement>=scene.StaticPlacements().size() || !mapping.partsByPlacement.count(placement))
        throw std::runtime_error("mechanism clock has an incomplete scene mapping");
      slots.emplace(placement,i);
      assignments.push_back({scene.StaticPlacements()[placement].object,initialTime});
      // The factory's initial phase must already match physical geometry;
      // reject a wrong time/mapping before taking any renderer clock ownership.
      const auto initial=ProposeLegacyAnimatedPlacement(geometry,mapping,placement,initialTime);
      if (!MatchesMechanism(world,initial))
        throw std::runtime_error("initial mechanism geometry does not match its authored clock");
    }
    // Last potentially failing construction step: a successful lease must not
    // escape a partially constructed coordinator.
    if (!RecoveredStaticMechanism_AcquireClock(assignments,&lease))
      throw std::runtime_error("mechanism renderer clock lease was refused");
  }
  ~Impl() { RecoveredStaticMechanism_ReleaseClock(lease); }
  void ValidateLease() const {
    if (!RecoveredStaticMechanism_ClockValid(lease))
      throw std::runtime_error("mechanism clock outlived its Level bindings");
  }
  void ValidateCommitted() const {
    ValidateLease();
    if (phase!=Phase::Committed || committedTick!=world.TickNumber())
      throw std::logic_error("mechanism clock is not at a committed physics boundary");
  }
  void PublishRestored(std::vector<std::uint64_t>& counts,std::vector<double>& phases) {
    if (!RecoveredStaticMechanism_PublishClock(lease,phases.data(),phases.size())) {
      phase=Phase::Faulted;
      throw std::logic_error("validated renderer clock restore publication failed");
    }
    steps.swap(counts); times.swap(phases);
    committedTick=world.TickNumber();
    phase=Phase::Committed;
  }
};

LegacyAnimatedClock::LegacyAnimatedClock(CViewScene& scene,const LegacyAnimatedGeometry& geometry,
    const LegacyAnimatedWorldMapping& mapping,PhysicsWorld& world,double initialTime)
    :impl_(new Impl(scene,geometry,mapping,world,initialTime)) {}
LegacyAnimatedClock::~LegacyAnimatedClock()=default;

LegacyAnimatedClockTick LegacyAnimatedClock::PrepareTick() {
  auto& state=*impl_;
  state.ValidateCommitted();
  state.phase=Impl::Phase::Preparing;
  try {
    std::vector<Impl::Batch> batches;
    batches.reserve(state.placements.size());
    // Complete proposal generation and adapter allocations before the first
    // owner mutation. A later owner/solver exception faults the Level; normal
    // occupancy refusals are atomic per mechanism and remain recoverable.
    for (std::size_t i=0; i<state.placements.size(); ++i) {
      if (state.steps[i]==(std::numeric_limits<std::uint64_t>::max)())
        throw std::runtime_error("mechanism accepted-step counter overflow");
      Impl::Batch batch;
      batch.time=AuthoredTime(state.origin,state.steps[i]+1);
      if (batch.time<=state.times[i]) throw std::runtime_error("authored mechanism clock lost tick precision");
      const auto proposed=ProposeLegacyAnimatedPlacement(state.geometry,state.mapping,state.placements[i],batch.time);
      batch.rigid.reserve(proposed.rigid.size()); batch.boxes.reserve(proposed.boxes.size());
      for (const auto& part:proposed.rigid)
        batch.rigid.push_back({state.world.SurfaceForPlacement(part.placement),part.pose});
      for (const auto& part:proposed.boxes)
        batch.boxes.push_back({state.world.SurfaceForBox(part.box),part.pose,part.halfExtents});
      batches.push_back(std::move(batch));
      state.stagedSteps[i]=state.steps[i]; state.stagedTimes[i]=state.times[i];
    }
    LegacyAnimatedClockTick result;
    for (std::size_t i=0; i<batches.size(); ++i) {
      SurfaceAnimationFailure failure;
      const auto& batch=batches[i];
      if (state.world.TryAnimateSurfaces(batch.rigid,batch.boxes,&failure)) {
        state.stagedSteps[i]=state.steps[i]+1; state.stagedTimes[i]=batch.time;
        ++result.advanced;
      } else if (failure.reason==SurfaceAnimationFailureReason::Occupied) ++result.held;
      else {
        const auto descriptor=state.mapping.parts.at(state.mapping.partsByPlacement.at(state.placements[i]).front()).descriptor;
        std::ostringstream error;
        error << "authored mechanism rejected: name=" << state.geometry.Parts().at(descriptor).mechanismName
              << " placement=" << state.placements[i] << " time=" << batch.time
              << " surface=" << failure.surface << " reason=" << ReasonName(failure.reason);
        throw std::runtime_error(error.str());
      }
    }
    state.phase=Impl::Phase::Prepared;
    return result;
  } catch (...) {
    state.phase=Impl::Phase::Faulted;
    throw;
  }
}

void LegacyAnimatedClock::CommitTick() {
  auto& state=*impl_;
  if (state.phase!=Impl::Phase::Prepared)
    throw std::logic_error("mechanism clocks cannot commit without a prepared tick");
  try {
    state.ValidateLease();
    if (state.world.TickNumber()!=state.committedTick+1)
      throw std::logic_error("mechanism clocks require exactly one completed physics tick");
    // No allocations or callback evaluations after the physics success point.
    if (!RecoveredStaticMechanism_PublishClock(state.lease,state.stagedTimes.data(),state.stagedTimes.size()))
      throw std::logic_error("validated renderer clock publication failed");
    state.steps.swap(state.stagedSteps); state.times.swap(state.stagedTimes);
    state.committedTick=state.world.TickNumber();
    state.phase=Impl::Phase::Committed;
  } catch (...) {
    state.phase=Impl::Phase::Faulted;
    throw;
  }
}

void LegacyAnimatedClock::FailTick() noexcept { impl_->phase=Impl::Phase::Faulted; }

LegacyAnimatedClockState LegacyAnimatedClock::Read(std::uint32_t sourcePlacement) const {
  impl_->ValidateLease();
  const auto found=impl_->slots.find(sourcePlacement);
  if (found==impl_->slots.end()) throw std::runtime_error("unknown mechanism clock placement");
  const auto slot=found->second;
  return {impl_->steps[slot],impl_->times[slot]};
}

LegacyAnimatedClockSnapshot LegacyAnimatedClock::Capture() const {
  impl_->ValidateCommitted();
  auto data=std::make_shared<LegacyAnimatedClockSnapshot::Data>();
  data->steps=impl_->steps;
  data->lease=impl_->lease; data->origin=impl_->origin; data->worldTick=impl_->committedTick;
  data->world=impl_->world.Capture();
  LegacyAnimatedClockSnapshot result; result.data_=std::move(data); return result;
}

bool LegacyAnimatedClock::Restore(const LegacyAnimatedClockSnapshot& snapshot) {
  auto& state=*impl_;
  if (!snapshot.data_ || !RecoveredStaticMechanism_ClockValid(state.lease)) return false;
  const auto& source=*snapshot.data_;
  if (!SameLease(source.lease,state.lease) || source.origin!=state.origin || source.steps.size()!=state.steps.size()) return false;
  auto steps=source.steps;
  std::vector<double> times; times.reserve(steps.size());
  for (const auto count:steps) times.push_back(AuthoredTime(source.origin,count));
  // Validate/allocate clock data before the transactional backend replacement.
  // Restore performs no legacy callbacks, so the lease cannot expire between
  // this check and the no-fail publication in this single-threaded Level owner.
  if (!state.world.Restore(source.world)) return false;
  state.PublishRestored(steps,times);
  return true;
}

std::vector<std::uint8_t> LegacyAnimatedClock::CaptureArchive(std::uint64_t buildIdentity) const {
  const auto& s=*impl_;
  s.ValidateCommitted();
  archive::Writer out;
  out(clockArchiveMagic,std::uint32_t(1),s.origin,s.committedTick);
  out.Count(s.placements.size());
  for (std::size_t i=0;i<s.placements.size();++i) out(s.placements[i],s.steps[i]);
  out.Blob(s.world.CaptureArchive(buildIdentity));
  return out.Seal();
}

bool LegacyAnimatedClock::RestoreArchive(const std::vector<std::uint8_t>& bytes,std::uint64_t buildIdentity,
    const PhysicsWorld::BodyProfileLookup& lookup,const PhysicsWorld::RestoreCheck& beforeCommit) {
  auto& s=*impl_;
  if (!RecoveredStaticMechanism_ClockValid(s.lease)) return false;
  try {
    auto in=archive::Reader::Open(bytes);
    archive::Expect(in.Scalar<std::uint32_t>()==clockArchiveMagic && in.Scalar<std::uint32_t>()==1 &&
        in.Scalar<double>()==s.origin);
    const auto tick=in.Scalar<std::uint64_t>();
    archive::Expect(in.Count(s.placements.size())==s.placements.size());
    std::vector<std::uint64_t> steps;
    std::vector<double> times;
    for (const auto placement:s.placements) {
      archive::Expect(in.Scalar<std::uint32_t>()==placement);
      const auto n=in.Scalar<std::uint64_t>();
      archive::Expect(n<=tick);
      const double t=AuthoredTime(s.origin,n);
      archive::Expect(t+PhysicsWorld::TickSeconds>t);
      steps.push_back(n); times.push_back(t);
    }
    const auto physics=in.Bytes();
    archive::Expect(in.pos==in.end);
    if (!s.world.RestoreArchive(physics,buildIdentity,lookup,[&](const PhysicsWorld& candidate) {
      if (candidate.TickNumber()!=tick) return false;
      for (std::size_t i=0;i<s.placements.size();++i) {
        const auto phase=ProposeLegacyAnimatedPlacement(s.geometry,s.mapping,s.placements[i],times[i]);
        if (!MatchesMechanism(candidate,phase)) return false;
      }
      return !beforeCommit || beforeCommit(candidate);
    })) return false;
    s.PublishRestored(steps,times);
    return true;
  } catch (const archive::BadArchive&) { return false; }
}

bool LegacyAnimatedClock::SameState(const LegacyAnimatedClockSnapshot& snapshot) const {
  if (!snapshot.data_ || !RecoveredStaticMechanism_ClockValid(impl_->lease) || impl_->phase!=Impl::Phase::Committed) return false;
  const auto& state=*snapshot.data_;
  return SameLease(state.lease,impl_->lease) && state.origin==impl_->origin && state.worldTick==impl_->committedTick &&
      impl_->world.TickNumber()==impl_->committedTick && state.steps==impl_->steps && impl_->world.SamePhysicalState(state.world);
}
}  // namespace rr2nw::physics
