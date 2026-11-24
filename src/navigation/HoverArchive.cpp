#include "HoverFollower.h"
#include "PhysicsArchiveIO.h"

namespace rr2nw::navigation {
using namespace physics;
namespace {
void WritePose(archive::Writer& out,const std::optional<Pose>& pose) {
  out(bool(pose));
  if (pose) out(pose->position,pose->rotation);
}
std::optional<Pose> ReadPose(archive::Reader& in) {
  if (!in.Scalar<bool>()) return {};
  Pose pose;
  in(pose.position,pose.rotation);
  return pose;
}
}

void GuidewayPassage::WriteState(archive::Writer& out) const {
  out(layer_,sample_,first_,last_,spacing_,radius_,outbound_);
  out.Count(nodes_.size());
  for (const auto& node:nodes_) out(node.pose.position,node.pose.rotation,node.parent,node.yaw,node.pitch);
}
GuidewayPassage GuidewayPassage::ReadState(archive::Reader& in) {
  GuidewayPassage result;
  in(result.layer_,result.sample_,result.first_,result.last_,result.spacing_,result.radius_,result.outbound_);
  archive::Expect(result.layer_>=1 && result.layer_<=layers && result.sample_<=samplesPerLayer &&
      std::abs(result.spacing_)>=.5 && std::abs(result.spacing_)<=2 && result.radius_>0);
  const auto count=in.Count(1+(result.layer_-1)*samplesPerLayer+result.sample_);
  archive::Expect(result.first_<result.last_ && result.last_<=count &&
      (result.layer_>1 || (result.first_==0 && result.last_==1)));
  for (unsigned i=0;i<count;++i) {
    auto& node=result.nodes_.emplace_back();
    in(node.pose.position,node.pose.rotation,node.parent,node.yaw,node.pitch);
    archive::Expect(i ? node.parent<i : node.parent==0);
  }
  return result;
}

void HoverFollower::WriteState(archive::Writer& out) const {
  if (bake_) throw std::logic_error("offline passage recording is outside a campaign session");
  out(bool(goal_));
  if (goal_) out(*goal_);
  out(markerOffset_,guideway_,guidewayCandidate_,retryTick_,triedRecording_,loadedPassages_);
  WritePose(out,entrance_); WritePose(out,passageDestination_);
  out(bool(passage_));
  if (passage_) passage_->WriteState(out);
  out.Count(count_);
  if (count_) out(next_);
  for (unsigned i=0;i<count_;++i) {
    const auto& leg=path_[i];
    out(leg.end,std::uint8_t(leg.steering),leg.rotation);
  }
}
HoverFollower HoverFollower::ReadState(archive::Reader& in,const FlightProfile& flight,
    std::filesystem::path directory,GuidewayFileSource packaged) {
  HoverFollower result;
  result.SetPassageDirectory(std::move(directory),false,std::move(packaged));
  result.flight_=flight;
  if (in.Scalar<bool>()) result.goal_=in.Scalar<Point3>();
  in(result.markerOffset_,result.guideway_,result.guidewayCandidate_,result.retryTick_,result.triedRecording_,result.loadedPassages_);
  archive::Expect(result.guidewayCandidate_<=2*passSize+headings*ringSamples);
  result.entrance_=ReadPose(in); result.passageDestination_=ReadPose(in);
  if (in.Scalar<bool>()) result.passage_=GuidewayPassage::ReadState(in);
  archive::Expect(!result.passageDestination_ || result.passage_);
  result.count_=in.Count((in.end-in.pos)/(7*sizeof(double)+1));
  if (result.count_) {
    result.next_=in.Count(result.count_-1);
    archive::Expect(result.goal_.has_value() && !result.passage_);
  }
  for (unsigned i=0;i<result.count_;++i) {
    auto& leg=result.path_.emplace_back();
    in(leg.end);
    const auto steering=in.Scalar<std::uint8_t>();
    archive::Expect(steering<=std::uint8_t(Steering::TurnInTransit));
    leg.steering=Steering(steering);
    in(leg.rotation);
  }
  return result;
}
}
