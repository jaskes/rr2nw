#pragma once
#include <cstdint>

class People;
class Taxi;
class Tank;
class TankGroup;
class ICannon;
class Vehicle;
class KR_ObjectID;
class CFVector3;

// Optional movement owner for one open Arena. The script still owns actor
// lifetimes, route orders and combat events. No renderer calls enter here.
enum class GroupMotion { Legacy, Moving, Arrived };
enum class PointMotion { Rejected, Moving, Waiting, Blocked, Arrived, NoSupport, NoPathInRepresentation, SearchLimit };
enum class PointDuty { MoveTo, GuardPost };
struct GuideSpacing { double resumeWithin,waitBeyond; };

class ArenaMovement {
public:
    virtual ~ArenaMovement() = default;
    virtual bool Owns(const KR_ObjectID &object) const = 0;
    virtual std::uint64_t PhysicalUnitId(const KR_ObjectID &object) const = 0;
    virtual bool WeaponSight(const KR_ObjectID &shooter,const KR_ObjectID &target,
        const CFVector3 &cannonOffset,const CFVector3 &aim,CFVector3 &muzzle,CFVector3 &forward,bool *yawMounted=nullptr) const = 0;
    // A null cannon asks whether any gun on the member can see the target.
    virtual bool TankWeaponSight(const KR_ObjectID &shooter,const KR_ObjectID &target,const ICannon *cannon,
        double range,CFVector3 &muzzle,CFVector3 &aim) const = 0;
    virtual bool ConfirmTrackedShot(const KR_ObjectID &shooter,const ICannon &cannon,double time) = 0;
    virtual bool CanBoard(const Vehicle &player,const KR_ObjectID &taxi) const = 0;
    virtual void Board(Vehicle &player,const KR_ObjectID &taxi) = 0;
    virtual bool Dismount(Vehicle &player,double time) = 0;
    virtual bool Eject(Vehicle &player,double time) = 0;
    virtual bool PlaceAtExit(Vehicle &player,const CFVector3 &viewpoint) = 0;
    virtual bool Show(People &actor) = 0;
    virtual void Place(Taxi &actor) = 0;
    virtual void Place(Tank &actor,const CFVector3& marker,double time) = 0;
    virtual GroupMotion MoveGroup(TankGroup &group,bool newOrder) = 0;
    // World X/Z of the body centre, Y of the ground or water surface
    // (centre altitude for aircraft). Repeating a sequence polls that order.
    virtual PointMotion MoveTo(const KR_ObjectID &unit,std::uint64_t sequence,
        const CFVector3 &destination,double radius,PointDuty duty=PointDuty::MoveTo) = 0;
    // Maintain clearance between both physical footprints behind a moving leader.
    virtual bool FollowUnit(const KR_ObjectID &unit,std::uint64_t sequence,const KR_ObjectID &leader,double clearance) = 0;
    // Pace the unit's active route. A new route replaces this assignment.
    virtual bool LeadAlongRoute(const KR_ObjectID &guide,const KR_ObjectID &companion,GuideSpacing spacing) = 0;
    virtual void Remove(const KR_ObjectID &object) = 0;
    virtual void StartRoute(People &actor) = 0;
    virtual void StopRoute(People &actor) = 0;
    // A guard can turn towards a visible enemy before its first patrol order.
    virtual void AimWithoutRoute(People &actor,const CFVector3 *target) = 0;
};
