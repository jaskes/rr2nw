#include "PlaneFollower.h"
#include <Jolt/Jolt.h>
#include <Jolt/Math/Mat44.h>
#include <algorithm>
#include <cmath>

namespace rr2nw::navigation {
using namespace physics;
namespace {
using JPH::Vec3;
Vec3 Delta(Point3 a,Point3 b) { return {float(a.x-b.x),float(a.y-b.y),float(a.z-b.z)}; }
Vec3 Across(Vec3 v,Vec3 axis) { return v-axis*v.Dot(axis); }
struct Curve {
  // Quintic Hermite segment in coordinates relative to its first marker.
  // Sharing tangent and curvature keeps the requested bank continuous.
  Vec3 a,b,c,d,e;
  Vec3 Position(float t) const { return t*(a+t*(b+t*(c+t*(d+t*e)))); }
  Vec3 Tangent(float t) const { return a+t*(2*b+t*(3*c+t*(4*d+t*5*e))); }
  Vec3 Bending(float t) const { return 2*b+t*(6*c+t*(12*d+t*20*e)); }
};
double ApproachSpeed(double exitSpeed,Vec3 remaining,const FlightProfile& flight,double minimum,double cruise) {
  // Kinetic energy at entry must cover the climb or leave sufficient room
  // to coast on a descent. Ignore load-dependent drag for this estimate.
  const double drag=.05*exitSpeed+flight.gravity*exitSpeed*exitSpeed/(2*flight.speed*flight.speed);
  const double limit=exitSpeed*exitSpeed+2*(drag*remaining.Length()+flight.gravity*remaining.GetY());
  return std::min(cruise,std::sqrt(std::max(minimum*minimum,limit)));
}
Curve Segment(const PlaneLeg& leg) {
  const auto chord=Delta(leg.end,leg.start);
  if (leg.secondDerivatives) {
    const auto entry=Delta((*leg.secondDerivatives)[0],{}),exit=Delta((*leg.secondDerivatives)[1],{});
    return {chord-(2*entry+exit)/6,entry/2,(exit-entry)/6,Vec3::sZero(),Vec3::sZero()};
  }
  const auto axis=chord.NormalizedOr(Vec3::sAxisZ());
  const auto previous=Delta(leg.start,leg.before),next=Delta(leg.after,leg.end);
  const auto incoming=previous.NormalizedOr(axis),outgoing=next.NormalizedOr(axis);
  const auto entry=(incoming+axis).NormalizedOr(axis)*chord.Length();
  const auto exit=(outgoing+axis).NormalizedOr(axis)*chord.Length();
  const auto a0=2*chord.LengthSq()/std::max(.001f,previous.Length()+chord.Length())*(axis-incoming);
  const auto a1=2*chord.LengthSq()/std::max(.001f,next.Length()+chord.Length())*(outgoing-axis);
  return {entry,.5f*a0,10*chord-6*entry-4*exit-1.5f*a0+.5f*a1,
      -15*chord+8*entry+7*exit+1.5f*a0-a1,6*chord-3*entry-3*exit-.5f*a0+.5f*a1};
}
}
PlaneLeg PatrolLeg(const std::vector<Point3>& points,std::optional<std::size_t> repeat,std::size_t start,std::size_t end) {
  const auto before=start ? start-1 : (repeat==0u ? points.size()-1 : start);
  const auto after=end+1<points.size() ? end+1 : repeat.value_or(end);
  return {points.at(before),points.at(start),points.at(end),points.at(after)};
}
namespace {
void FitClosedCircuit(const std::vector<Point3>& points,std::vector<PlaneLeg>& legs) {
  const auto count=points.size();
  std::vector<float> spans(count);
  for (std::size_t i=0;i<count;++i) {
    spans[i]=Delta(points[(i+1)%count],points[i]).Length();
    if (spans[i]<.001f) return;
  }
  // Solve for periodic cubic spline second derivatives in chord-length
  // coordinates. Each Jacobi sweep contracts the error by at least half.
  // 24 sweeps cover the mantissa of the single-precision flight vectors.
  std::vector<Vec3> bends(count,Vec3::sZero()),updated=bends;
  for (unsigned iteration=0;iteration<24;++iteration) {
    for (std::size_t i=0;i<count;++i) {
      const auto prior=(i+count-1)%count,next=(i+1)%count;
      const auto a=spans[prior],b=spans[i];
      const auto rhs=6*(Delta(points[next],points[i])/b-Delta(points[i],points[prior])/a);
      updated[i]=(rhs-a*bends[prior]-b*bends[next])/(2*(a+b));
    }
    bends.swap(updated);
  }
  const auto point=[](Vec3 v) {return Point3{v.GetX(),v.GetY(),v.GetZ()};};
  for (std::size_t i=0;i<count;++i) {
    const auto h2=spans[i]*spans[i];
    legs[i].secondDerivatives=std::array<Point3,2>{point(bends[i]*h2),point(bends[(i+1)%count]*h2)};
  }
}
}
std::vector<PlaneLeg> PlanPlaneCourse(const std::vector<Point3>& points,std::optional<std::size_t> repeat,
    const FlightProfile& flight,double cruise) {
  const double maximum=std::clamp(cruise,flight.minimumFlyingSpeed,flight.speed);
  const double minimum=std::min(maximum,1.35*flight.minimumFlyingSpeed);
  std::vector<PlaneLeg> legs;
  legs.reserve(points.size());
  for (std::size_t i=0;i<points.size();++i) {
    const auto next=i+1<points.size() ? i+1 : repeat.value_or(i);
    legs.push_back(PatrolLeg(points,repeat,i,next));
    legs.back().cruise=maximum;
  }
  if (repeat==0u && points.size()>=3) FitClosedCircuit(points,legs);
  for (std::size_t i=0;i<points.size();++i) {
    const auto next=i+1<points.size() ? i+1 : repeat.value_or(i);
    if (next==i) continue;
    const auto curve=Segment(legs[i]);
    for (unsigned sample=0;sample<=8;++sample) {
      const float t=sample/8.f;
      const auto derivative=curve.Tangent(t);
      const auto axis=derivative.NormalizedOr(Vec3::sAxisZ());
      const double curvature=Across(curve.Bending(t),axis).Length()/std::max(.001f,derivative.LengthSq());
      if (curvature>.0001)
        legs[i].cruise=std::min(legs[i].cruise,std::max(minimum,std::sqrt(.85*flight.gravity/curvature)));
    }
  }
  // A second pass propagates constraints across the closure of a loop.
  for (unsigned pass=0;pass<(repeat ? 2u : 1u);++pass) {
    for (std::size_t i=points.size();i--;) {
      const auto next=i+1<points.size() ? i+1 : repeat.value_or(i);
      if (next==i) continue;
      legs[i].cruise=ApproachSpeed(legs[next].cruise,Delta(points[next],points[i]),flight,minimum,legs[i].cruise);
    }
  }
  return legs;
}
FlightIntent FlyPlaneLeg(const PlaneLeg& leg,const BodyState& body,const FlightProfile& flight,double cruise,double exitSpeed) {
  const auto curve=Segment(leg);
  const auto chord=Delta(leg.end,leg.start);
  const auto p=Delta(body.pose.position,leg.start);
  float t=std::clamp(p.Dot(chord)/std::max(.001f,chord.LengthSq()),0.f,1.f);
  for (unsigned i=0;i<3;++i) {
    const auto tangent=curve.Tangent(t);
    t=std::clamp(t+(p-curve.Position(t)).Dot(tangent)/std::max(.001f,tangent.LengthSq()),0.f,1.f);
  }
  const auto tangent=curve.Tangent(t);
  const auto direction=tangent.NormalizedOr(Vec3::sAxisZ());

  const auto v=Delta(body.linearVelocity,{});
  const float speed=v.Length();
  const auto course=speed>float(flight.minimumFlyingSpeed*.5) ? v/speed : direction;
  const auto error=Across(curve.Position(t)-p,direction);
  const float response=float(flight.response);
  // Centripetal acceleration follows the changing tangent. Track the line
  // transversely, leaving along-track speed to the throttle.
  const float lead=1/response;
  const float future=std::min(1.f,t+lead*speed/std::max(1.f,tangent.Length()));
  const auto aheadTangent=curve.Tangent(future);
  const auto ahead=aheadTangent.NormalizedOr(direction);
  const auto curvature=Across(curve.Bending(future),ahead)/std::max(.001f,aheadTangent.LengthSq());
  // Set the bank from the planned turn. Rolling the fuselage displaces its
  // marker relative to the centre of mass; feeding that displacement back
  // into bank can induce oscillation even in a level turn. Elevator and
  // rudder make the residual cross-track correction below.
  const auto desired=speed*speed*curvature;
  const float g=float(flight.gravity);
  const auto lift=Across(desired+Vec3(0,g,0),ahead);
  const auto currentUp=Delta(RotateVector(body.pose.rotation,{0,1,0}),{});
  auto normal=lift.NormalizedOr(Across(currentUp,ahead).NormalizedOr(Vec3::sAxisY()));
  if (normal.Dot(currentUp)<0 && lift.Length()<.7f*g) normal=-normal;
  const auto right=normal.Cross(ahead).NormalizedOr(Vec3::sAxisX());
  JPH::Mat44 axes=JPH::Mat44::sIdentity();
  axes.SetAxisX(right); axes.SetAxisY(ahead.Cross(right)); axes.SetAxisZ(ahead);
  const auto q=axes.GetQuaternion().Normalized();
  FlightIntent control;
  control.attitude={q.GetX(),q.GetY(),q.GetZ(),q.GetW()};
  const auto bodyRight=Delta(RotateVector(body.pose.rotation,{1,0,0}),{});
  const auto wing=course.Cross(bodyRight).NormalizedOr(currentUp);
  const auto now=speed*speed*Across(curve.Bending(t),direction)/std::max(.001f,tangent.LengthSq())+
      response*response*error-2*response*Across(v,direction)+Vec3(0,g,0);
  const auto rudderAxis=wing.Cross(course);
  control.wing=WingControls{std::clamp(now.Dot(wing)/g,-1.f,3.f),
      std::clamp((now.Dot(rudderAxis)+v.Dot(bodyRight)*response)/g,-1.f,1.f)};
  const auto remaining=chord-curve.Position(t);
  const double minimum=std::min(cruise,1.35*flight.minimumFlyingSpeed);
  control.velocity.z=ApproachSpeed(exitSpeed,remaining,flight,minimum,cruise);
  return control;
}
}
