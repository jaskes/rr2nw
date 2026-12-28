#pragma once
#include "GroundVehicleFollower.h"
#include <array>
#include <filesystem>

namespace rr2nw::navigation {
// Five consecutive authored gates. The outer pair establishes the incoming
// heading and the continuation beyond the bend. No actor identity or cursor.
using PatrolWindow=std::array<VehiclePathPoint,5>;
bool IsClimbingBend(const PatrolWindow& gates,const physics::ChassisProfile& chassis);
std::uint64_t PatrolTurnKey(std::uint64_t geometry,const physics::BodyDefinition& body,
    double cruise,const PatrolWindow& gates);
std::filesystem::path PatrolTurnFile(std::uint64_t key);

struct PatrolTurnSource {
  std::shared_ptr<const physics::WorldDefinition> level;
  physics::BodyDefinition body;
  double cruise;
  PatrolWindow gates;
};

// The only data shared between vehicles is an immutable geometric proposal.
// The last connection is fitted again inside the original arrival disc.
struct PatrolTurn {
  struct Leg { double curvature,distance; };
  static constexpr unsigned maxLegs=8;
  physics::Pose entry;
  std::vector<Leg> legs;
  double dx=0,dz=0;
  void Write(physics::archive::Writer& out) const;
  static PatrolTurn Read(physics::archive::Reader& in,const physics::ChassisProfile& chassis,double radius);
  std::vector<std::uint8_t> Encode(std::uint64_t key) const;
  static std::optional<PatrolTurn> Load(const std::filesystem::path& file,std::uint64_t key,
      const physics::ChassisProfile& chassis,double radius);
};

// One visit to a patrol gate. The normal driver continues braking and
// responding to traffic while we fit at most one leg per fixed step.
struct PatrolTurnCheck {
  PatrolTurn plan;
  physics::Pose start{},probe{};
  std::vector<VehiclePathPoint> fitted;
  // Empty result is a rejected hint. Pending work never owns the motor.
  std::optional<std::vector<VehiclePathPoint>> Advance(const physics::PhysicsWorld& world,
      physics::BodyHandle handle,const VehiclePathPoint& gate);
  void Write(physics::archive::Writer& out) const;
  static PatrolTurnCheck Read(physics::archive::Reader& in,const physics::ChassisProfile& chassis,double radius);
};
}
