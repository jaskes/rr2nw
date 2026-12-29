#pragma once
#include "kernel/h/ArenaMovement.h"
#include <cstdint>
#include <memory>
#include <vector>

namespace rr2nw::navigation { struct PatrolTurnSource; class PatrolWalks; }
class CViewScene;
class SimulationContext;
struct SActiveWorldSnapshot;
namespace rr2nw::physics { struct BodyHandle; struct BodyState; struct BoatTrim; struct BodyContacts; }
namespace rr2nw::physics { struct LegacyRouteObservation; struct SoloDriverSample; class LegacyPhysicsSession; }

// Created after seance/Vehicle initialization, before the first simulation
// tick. Destroy before clearing the Arena or releasing the drawable scene.
class LegacyLevelMovement final : public ArenaMovement {
public:
    struct TickTimes {
        double controlsMs=0,physicsMs=0,totalMs=0,mechanismsMs=0,peopleMs=0;
    };
    LegacyLevelMovement(CViewScene& scene,SimulationContext& context,const char* level,double initialTime);
    ~LegacyLevelMovement() override;
    void Tick(double time);
    // Offline route capture. Requires a single NPC and no player binding.
    void TickSoloPatrol(rr2nw::physics::SoloDriverSample& sample);
    TickTimes LastTickTimes() const;
    double NextTickTime() const;
    const rr2nw::physics::LegacyPhysicsSession& PhysicsSession() const;
    std::vector<std::uint8_t> CaptureArchive(const SActiveWorldSnapshot& arena,std::uint64_t build) const;
    bool RestoreArchive(const SActiveWorldSnapshot& arena,const std::vector<std::uint8_t>& bytes,std::uint64_t build);
    bool Owns(const KR_ObjectID &object) const override;
    std::uint64_t PhysicalUnitId(const KR_ObjectID &object) const override;
    bool WeaponSight(const KR_ObjectID &shooter,const KR_ObjectID &target,const CFVector3 &cannonOffset,
        const CFVector3 &aim,CFVector3 &muzzle,CFVector3 &forward,bool *yawMounted=nullptr) const override;
    bool TankWeaponSight(const KR_ObjectID &shooter,const KR_ObjectID &target,const ICannon *cannon,
        double range,CFVector3 &muzzle,CFVector3 &aim) const override;
    bool ConfirmTrackedShot(const KR_ObjectID &shooter,const ICannon &cannon,double time) override;
    bool CanBoard(const Vehicle &player,const KR_ObjectID &taxi) const override;
    void Board(Vehicle &player,const KR_ObjectID &taxi) override;
    bool Dismount(Vehicle &player,double time) override;
    bool Eject(Vehicle &player,double time) override;
    bool PlaceAtExit(Vehicle &player,const CFVector3 &viewpoint) override;
    bool ReadBody(const KR_ObjectID &actor,rr2nw::physics::BodyHandle &handle,rr2nw::physics::BodyState &state) const;
    bool ReadBoatTrim(const KR_ObjectID &actor,rr2nw::physics::BoatTrim &trim) const;
    bool ReadContacts(const KR_ObjectID &actor,rr2nw::physics::BodyContacts &contacts) const;
    unsigned RouteDetours(const KR_ObjectID &actor) const;
    PointMotion ReadPointOrder(const KR_ObjectID& actor,std::uint64_t sequence) const;
    std::vector<CFVector3> GroundApproach(const KR_ObjectID& actor,const CFVector3& destination,double radius,const CFVector3* blockedToward=nullptr);
    std::vector<rr2nw::physics::LegacyRouteObservation> ObserveRoutes() const;
    std::vector<rr2nw::navigation::PatrolTurnSource> PatrolBends() const;
    rr2nw::navigation::PatrolWalks& WalkingCoverage();
    bool Show(People &actor) override;
    void Place(Taxi &actor) override;
    void Place(Tank &actor,const CFVector3& marker,double time) override;
    GroupMotion MoveGroup(TankGroup& group,bool newOrder) override;
    PointMotion MoveTo(const KR_ObjectID& unit,std::uint64_t sequence,const CFVector3& destination,double radius,
        PointDuty duty=PointDuty::MoveTo) override;
    bool LeadAlongRoute(const KR_ObjectID& guide,const KR_ObjectID& companion,GuideSpacing spacing) override;
    bool FollowUnit(const KR_ObjectID& unit,std::uint64_t sequence,const KR_ObjectID& leader,double clearance) override;
    void Remove(const KR_ObjectID &object) override;
    void StartRoute(People &actor) override;
    void StopRoute(People &actor) override;
    void AimWithoutRoute(People &actor,const CFVector3 *target) override;
private:
    void Step(double time,rr2nw::physics::SoloDriverSample* solo);
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
