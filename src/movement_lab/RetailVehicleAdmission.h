#pragma once
#include "LegacyMovementProfiles.h"
#include <filesystem>
#include <functional>
namespace rr2nw::physics { class LegacyPhysicsSession; }
class People;
class KR_ObjectID;
class CFVector3;
void AdvanceRetailTicks(unsigned count);
void AuditRetailRoutes(SimulationContext& context,unsigned ticks);
void CheckRetailCrestStance(SimulationContext& context,const std::string& attribute);
void CheckRetailChassisOrder(SimulationContext& context,const std::shared_ptr<const rr2nw::physics::WorldDefinition>& level,
    const std::string& attribute);
void CheckRetailChassisStop(SimulationContext& context,const std::shared_ptr<const rr2nw::physics::WorldDefinition>& level,
    const std::string& attribute);
void CheckRetailFleetMobility(SimulationContext& context,
    const std::shared_ptr<const rr2nw::physics::WorldDefinition>& level,
    std::optional<std::uint32_t> seed,unsigned radius,bool routes=false);
void CheckRetailFleetGrade(SimulationContext& context,unsigned percent,bool park);
void CheckRetailPointOrder(SimulationContext& context,const std::string& actor,const std::string& level,
    const std::filesystem::path& record);
void CheckRetailFollowUnit(SimulationContext& context,const KR_ObjectID& leader,const CFVector3& goal,double radius,
    const std::string& level,const std::filesystem::path& record);
void CheckRetailUnitDuties(SimulationContext& context,const KR_ObjectID& unit,const CFVector3& post,double radius,
    const std::string& level,const std::filesystem::path& record);
enum class BindingArchiveMode { Read, Write, Driver, Guide };
void CheckRetailSavePosition(const std::filesystem::path& directory);
void CheckRetailMovementArchive(SimulationContext& context,const std::string& level,
    const std::filesystem::path& path,BindingArchiveMode mode,unsigned saveTick);
void CheckRetailBindingArchive(SimulationContext& context,const rr2nw::physics::LegacyPhysicsSession& session,
    const std::string& level,const std::filesystem::path& path,BindingArchiveMode mode);
void CheckRetailBoarding(SimulationContext& context,const std::string& mode,const std::function<void()>& preview);
void CheckRetailActekDeparture(SimulationContext& context);
void CheckRetailActekSupport(SimulationContext& context);
void CheckRetailActekTanks(SimulationContext& context);
void CheckRetailActekGroupOrders(SimulationContext& context,bool movementOnly);
void CheckRetailActekFormation(SimulationContext& context);
void CheckRetailActekRelations(SimulationContext& context);
void CheckRetailActekBridge(SimulationContext& context);
void CheckRetailActekGunnery(SimulationContext& context,bool covered,bool checkpoint=false);
void CheckRetailGunSight(SimulationContext& context,bool covered);
void CheckRetailRollerAtRest(const rr2nw::physics::LegacyPhysicsSession& session,People& actor);
void CheckRetailIdleDrums(People& actor,double renderTime);
void CheckRetailRollerAnimation(rr2nw::physics::LegacyPhysicsSession& session,People& actor,double start);

void CheckRetailHeavyWalker(rr2nw::physics::LegacyPhysicsSession& session,
    const rr2nw::physics::LegacyUnitProfile& source);
void CheckRetailPublishedPoses(rr2nw::physics::LegacyPhysicsSession& session,SimulationContext& context,
    const std::vector<rr2nw::physics::LegacyUnitProfile>& sources,double time);

void CheckRetailParkedGround(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    SimulationContext& context,const std::vector<rr2nw::physics::LegacyUnitProfile>& sources);
void CheckRetailRotorSlopes(SimulationContext& context);
void CheckRetailMountSlope(const rr2nw::physics::LegacyMovementProfile& profile);
void CheckRetailCartSlope(const rr2nw::physics::LegacyMovementProfile& profile);

void CheckRetailRollerPatrol(rr2nw::physics::PhysicsWorld& world,const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    rr2nw::physics::UnitId id,rr2nw::physics::Point3 modelCOM,const rr2nw::physics::LegacyPeopleRoute& route,unsigned waitTicks);
void CheckRetailRollerRoadEdge(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    const rr2nw::physics::BodyDefinition& roller);
void MeasureRetailRollerCrests(const rr2nw::physics::BodyDefinition& roller);
void CheckRetailRollerStation(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    const rr2nw::physics::BodyDefinition& roller);
void CheckRetailStationDeparture(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    const rr2nw::physics::SpawnRequest& player,const rr2nw::physics::BodyDefinition& roller);
void CheckRetailJeepRoute(const std::shared_ptr<const rr2nw::physics::WorldDefinition>& definition,
    SimulationContext& context,const rr2nw::physics::LegacyUnitProfile& guide,
    const rr2nw::physics::LegacyPeopleRoute& route,std::optional<unsigned> waitTicks);
