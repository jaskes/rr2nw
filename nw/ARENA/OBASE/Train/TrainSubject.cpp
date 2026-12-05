#include "TrainSubject.h"
#define LAST_H__VIEW
#include "game.h"
#include "scene.h"
#include "TrainAttribute.h"
#include "TrainRoute.h"
#include "TrainState.h"
#include "message/smokermsg.h"
#include "obase/people/PeopleActiveWorldState.h"
#include <algorithm>
#include "i/dynobj.i"
#include "i/skin.i"
#include "i/unit.i"
#include "kernel/h/context.h"
#include "kernel/h/session.h"
#include "message/unitmsg.h"
#include "message/fountmsg.h"
#include "obase/Smoke/Smoker.h"
#include "obase/smoke/SmokerAttributeState.h"
#include "obase/DynObj/DynObj.h"
#include "obase/Skin/SkinResourceState.h"
#include "storage/h/subject.h"
#include <cmath>
#include <memory>
#include <string>

namespace {
bool ReadName(s_EventData& data, char (&name)[s_EventData::BUFF_SIZE]) {
  for (int i = 0; data.remaining() > 0 && i < s_EventData::BUFF_SIZE; ++i) {
    data.getChar(name[i]);
    if (!name[i]) return true;
  }
  return false;
}

class Train final : public ct_Subject, public IDynamicObject, public IUnit {
 public:
  CFVector3 realPosition() override { return getPosition(); }
  void* queryInterface(int number) override {
    if (number == IUnknownIID) return static_cast<KR_Object*>(this);
    if (!profile_) return nullptr;
    if (number == IDynamicObjectIID) return static_cast<IDynamicObject*>(this);
    if (number == IUnitIID) return static_cast<IUnit*>(this);
    return nullptr;
  }
  bool Capture(TrainSectionState& row);
  bool RestoreBody(const TrainSectionState& row);
  bool Link(const TrainSectionState& row);
  bool PlaceConsist() { return !parent_.isNUL() || PlaceChildren(journey_.Distance(),getMoveSpeed()); }
  void Unlink() { child_ = parent_ = KR_ObjectID::NUL(); }

  void removeNotify() override {
    context->removeEvent(t_EVC_MOVING, getObjectID());
    if (auto* parent = Find(parent_)) parent->child_ = KR_ObjectID::NUL();
    if (auto* child = Find(child_)) {
      child->parent_ = KR_ObjectID::NUL();
      child->Schedule(Session::m_moment);
    }
    for (const auto& emitter : emitters_)
      if (context->isExist(emitter.object)) context->removeObject(emitter.object);
    emitters_.clear();
    if (context->isExist(routeID_))
      if (auto* route = static_cast<IRouteObject*>(context->queryInterface(routeID_, IRouteObjectIID)))
        route->DelRef();
    attributeID_ = KR_ObjectID::NUL();
    gap_ = carriedSpeed_ = 0;
    child_ = parent_ = routeID_ = KR_ObjectID::NUL();
    profile_ = nullptr;
    commander_ = KR_ObjectID::NUL();
    journey_ = TrainJourney{};
    ct_Subject::removeNotify();
  }
  int receiveEvent(KR_Event& event) override;
  bool shouldDump() override { return false; } // Train state belongs to the active-world continuation.
  void render(CViewDynamicList& list, double) override {
    if (!profile_) return;
    dynamic_.prepareToRender();
    list.Load(&dynamic_);
  }
  void endRender(CViewScene* scene) override { scene->RemoveLandDynamic(&dynamic_); }
  CFVector3 getPos() override { return skin_.Center(); }
  double getHAngle() override { return yaw_; }
  CFVector3 getUpVector() override { return skin_.GetDir().Column(1); }
  CFVector3 getCenter() override { return skin_.Model()->Center(); }
  double getRadius() override { return skin_.Model()->Radius(); }
  double getRadius0() override { return skin_.Model()->Radius0(); }
  CFVector3 getMoveDir() override { return forward_; }
  double getMoveSpeed() override {
    if (!parent_.isNUL()) return carriedSpeed_;
    return journey_.Wait() > 0 ? 0 : profile_->speed;
  }
  void getMatrix(CFMatrix3x4& out) override {
    out = skin_.GetDir();
    out.LoadOffset(CFVector3(0,0,0));
  }
  double getMass() override { return 1.; }
  TCCFMatrix3x4& GetDir() override { return skin_.GetDir(); }
  void SetDir(TCSFMatrix3x4& dir) override { skin_.GetDirModify() = dir; }
  double getPower() override { return profile_->power; }
  int isFriend(const KR_ObjectID& commander) override { return commander_.isNUL() || commander_ == commander; }
  double getDamage() override { return health_; }
  void setDamage(double damage, const CFVector3&, double, KR_ObjectID) override {
    if (!std::isfinite(damage) || damage <= 0) return;
    health_ -= damage;
    if (health_ <= 0) context->removeObject(getObjectID());
  }
  double desireShoot() override { return 0; }
  KR_ObjectID getCommander() override { return commander_; }
  void setCommander(KR_ObjectID commander) override { commander_ = commander; }

 private:
  bool Begin(KR_Event& event);
  bool Bind(KR_ObjectID attributeID, const char* routeName, const char* commanderName,
            double start, bool absolute);
  Train* Find(const KR_ObjectID& objectID) const;
  bool Attach(KR_Event& event);
  bool AttachSmoker(KR_Event& event, const std::string& savedName = {});
  void MoveEmitter();
  bool PlaceChildren(double rearDistance, double speed);

  void Apply(const TrainRoute::Section& pose);
  void Schedule(double now);
  const TrainProfile* profile_ = nullptr;
  KR_ObjectID commander_ = KR_ObjectID::NUL(), routeID_ = KR_ObjectID::NUL();
  KR_ObjectID parent_ = KR_ObjectID::NUL(), child_ = KR_ObjectID::NUL();
  struct AttachedEmitter { KR_ObjectID object; CFVector3 offset; };
  std::vector<AttachedEmitter> emitters_;
  KR_ObjectID attributeID_ = KR_ObjectID::NUL();
  std::uint64_t geometry_ = 0;
  double gap_ = 0, carriedSpeed_ = 0;
  TrainJourney journey_;
  CViewObjectRef skin_;
  s_ViewDynamicObject dynamic_{skin_};
  CFVector3 forward_{0,0,-1};
  double health_ = 0, span_ = 0, yaw_ = 0, lastTime_ = 0;
};

bool Train::Begin(KR_Event& event) {
  auto& data = event.data;
  if (profile_ || data.size() < sizeof(KR_ObjectID) + sizeof(double) + 2 ||
      data.size() > s_EventData::BUFF_SIZE || !std::isfinite(event.timeStamp)) return false;
  KR_ObjectID attributeID;
  double fraction;
  char routeName[s_EventData::BUFF_SIZE], commanderName[s_EventData::BUFF_SIZE];
  data.open(EDO_READ).getObjectID(attributeID).getDouble(fraction);
  const bool names = ReadName(data, routeName) && ReadName(data, commanderName) && !data.remaining();
  data.close();
  if (!names || !Bind(attributeID,routeName,commanderName,fraction,false)) return false;
  Schedule(event.timeStamp);
  return true;
}

bool Train::Bind(KR_ObjectID attributeID, const char* routeName, const char* commanderName,
                 double start, bool absolute) {
  const auto* profile = FindTrainAttribute(attributeID);
  if (!profile || !std::isfinite(profile->calcPosIncrement) ||
      profile->calcPosIncrement <= 0 || !std::isfinite(profile->yOffset) ||
      !std::isfinite(profile->initialDamage) || !context->isExist(routeName)) return false;
  const KR_ObjectID routeID = context->searchObject(routeName);
  auto* route = static_cast<IRouteObject*>(context->queryInterface(routeID, IRouteObjectIID));
  KR_ObjectID skinID;
  CViewObjectModel* model = nullptr;
  if (!route || !SkinResourceState_ResolveLoadedModel(context, profile->skinName, &skinID, &model)) return false;
  auto* skin = static_cast<ISkin*>(context->queryInterface(skinID, ISkinIID));
  if (!skin || !journey_.Start(*route, absolute ? 0 : start, profile->speed)) return false;
  if (absolute && !journey_.Restore(start,0,{})) return false;
  // May Train::SetAttr uses 1.8 times the skin radius as the distance between route contacts.
  const double span = 1.8 * model->Radius();
  TrainRoute::Section pose;
  if (!journey_.Route().Place(journey_.Distance(), span, pose)) return false;

  std::vector<double> coordinates;
  for (int i = 0; i < route->GetNodeCnt(); ++i) {
    const CFVector3 p = route->GetNode(i);
    coordinates.insert(coordinates.end(), {p.x,p.y,p.z});
  }
  geometry_ = PeopleActiveWorldState_RouteGeometryFingerprint(coordinates.data(), coordinates.size());
  route->AddRef();
  routeID_ = routeID;
  attributeID_ = attributeID;
  profile_ = profile;
  span_ = span;
  health_ = profile->initialDamage;
  commander_ = context->isExist(commanderName) ? context->searchObject(commanderName) : KR_ObjectID::NUL();
  skin_.Attach(model);
  if (skin->isAutoAnim()) skin->skinSetAnimAuto(&skin_);
  Apply(pose);
  return true;
}

Train* Train::Find(const KR_ObjectID& objectID) const {
  if (!context->isExist(objectID)) return nullptr;
  return dynamic_cast<Train*>(static_cast<KR_Object*>(context->queryInterface(objectID, IUnknownIID)));
}

bool Train::Attach(KR_Event& event) {
  if (event.data.size() != sizeof(KR_ObjectID) + sizeof(double) || !child_.isNUL()) return false;
  KR_ObjectID childID;
  double gap;
  event.data.open(EDO_READ).getObjectID(childID).getDouble(gap).close();
  Train* child = Find(childID);
  if (!child || !child->profile_ || child->routeID_ != routeID_ ||
      !child->parent_.isNUL() || !std::isfinite(gap) || gap < 0) return false;
  for (Train* link = child; link; link = Find(link->child_))
    if (link == this) return false;

  gap_ = gap;
  child_ = childID;
  child->parent_ = getObjectID();
  if (!PlaceChildren(journey_.Distance(), getMoveSpeed())) {
    child_ = child->parent_ = KR_ObjectID::NUL();
    return false;
  }
  context->removeEvent(t_EVC_MOVING, childID);
  return true;
}

bool Train::PlaceChildren(double rearDistance, double speed) {
  Train* lead = this;
  while (Train* child = Find(lead->child_)) {
    const auto& route = child->journey_.Route();
    TrainRoute::Section pose;
    if (lead->gap_ > 0) {
      if (!route.Place(rearDistance, lead->gap_, pose, true)) return false;
      rearDistance = pose.rearDistance;
    }
    if (!route.Place(rearDistance, child->span_, pose, true)) return false;
    child->journey_.Follow(pose.rearDistance);
    child->carriedSpeed_ = speed;
    child->Apply(pose);
    rearDistance = pose.rearDistance;
    lead = child;
  }
  return true;
}

bool Train::AttachSmoker(KR_Event& event, const std::string& savedName) {
  emitters_.erase(std::remove_if(emitters_.begin(),emitters_.end(),
      [&](const AttachedEmitter& e) { return !context->isExist(e.object); }),emitters_.end());
  if (event.data.size() != sizeof(KR_ObjectID) + 3*sizeof(double) || emitters_.size() >= 4) return false;
  KR_ObjectID attribute;
  CFVector3 offset;
  event.data.open(EDO_READ).getObjectID(attribute).getDouble(offset.x).getDouble(offset.y).getDouble(offset.z).close();
  if (!std::isfinite(offset.x) || !std::isfinite(offset.y) || !std::isfinite(offset.z) ||
      !context->isExist(attribute)) return false;
  const auto table = g_arena.searchSeanceClassTable("Smoker");
  const std::string prefix = std::string(context->searchObject(getObjectID())) + ".smoke";
  std::string name = prefix;
  for (int slot = 2; slot <= 4 && context->isExist(name.c_str()); ++slot)
    name = prefix + std::to_string(slot);
  if (!savedName.empty()) name = savedName;
  if (table == ct_NULLID || name.size() >= MAX_SYMBOLIC_LENGHT || context->isExist(name.c_str())) return false;
  const CFVector3 pos = skin_.GetDir() * offset;
  KR_Event start;
  start.init(fou_EVCMD_START, event.timeStamp, getObjectID(), KR_ObjectID::NUL());
  start.data.open(EDO_WRITE).putObjectID(attribute).putDouble(pos.x).putDouble(pos.y).putDouble(pos.z).close();
  const auto object = g_arena.newObject(table, name.c_str(), start);
  auto* smoker = dynamic_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(object, IUnknownIID)));
  if (!smoker || !smoker->m_attr) {
    if (context->isExist(object)) context->removeObject(object);
    return false;
  }
  smoker->m_trainOwned = true;
  emitters_.push_back({object,offset});
  MoveEmitter();
  return true;
}

void Train::MoveEmitter() {
  for (const auto& e : emitters_) {
    if (!context->isExist(e.object)) continue;
    auto* smoker = dynamic_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(e.object,IUnknownIID)));
    if (!smoker) continue;
    smoker->m_position = skin_.GetDir() * e.offset;
    smoker->setPosition(smoker->m_position);
  }
}

void Train::Apply(const TrainRoute::Section& pose) {
  forward_ = pose.forward;
  yaw_ = profile_->rotateHorizontal ? std::atan2(-forward_.x, -forward_.z) : 0;
  const double pitch = profile_->rotateVertical ? std::atan2(forward_.y, std::hypot(forward_.x, forward_.z)) : 0;
  const CFVector3 position = pose.centre + CFVector3(0, profile_->yOffset, 0);
  skin_.GetDirModify().LoadIdentity().RotateOxL(pitch).RotateOyL(yaw_).TranslateL(position);
  setPosition(position);
  MoveEmitter();
}

void Train::Schedule(double now) {
  lastTime_ = now;
  KR_Event next;
  next.init(t_EVC_MOVING, now + profile_->calcPosIncrement, getObjectID(), getObjectID());
  issueEvent(next);
}

int Train::receiveEvent(KR_Event& event) {
  if (event.label == KR_SET_ATTR) return Begin(event);
  if (event.label == KR_WAKE_UP) return 1;
  if (!profile_) return 0;
  if (event.label == train_EV_ATTACH) return Attach(event);
  if (event.label == train_EV_ATTACH_SMOKER) return AttachSmoker(event);
  if (event.label == train_EV_SETPAUSE) {
    if (event.data.size() != sizeof(int) + sizeof(double)) return 0;
    int node;
    double seconds;
    event.data.open(EDO_READ).getInt(node).getDouble(seconds).close();
    return journey_.SetPause(node, seconds) && PlaceChildren(journey_.Distance(), getMoveSpeed());
  }
  if (event.label != t_EVC_MOVING || event.source != getObjectID() ||
      !std::isfinite(event.timeStamp) || event.timeStamp <= lastTime_) return 0;
  if (!parent_.isNUL()) return 1;
  journey_.Advance(event.timeStamp - lastTime_);
  TrainRoute::Section pose;
  if (!journey_.Route().Place(journey_.Distance(), span_, pose)) return 0;
  Apply(pose);
  if (!PlaceChildren(journey_.Distance(), getMoveSpeed())) return 0;
  Schedule(event.timeStamp);
  return 1;
}

bool Train::Capture(TrainSectionState& row) {
  if (!profile_ || !context->isExist(routeID_) || !context->isExist(attributeID_)) return false;
  row.name = context->searchObject(getObjectID());
  row.attribute = context->searchObject(attributeID_);
  row.route = context->searchObject(routeID_);
  if (context->isExist(commander_)) row.commander = context->searchObject(commander_);
  if (Find(child_)) row.child = context->searchObject(child_);
  row.geometry = geometry_;
  row.distance = journey_.Distance();
  row.wait = journey_.Wait();
  row.pauses = journey_.Stops();
  row.health = health_;
  row.gap = row.child.empty() ? 0 : gap_;
  row.lastMove = parent_.isNUL() ? lastTime_ : 0;
  if (!ReadSelfEvent(context,getObjectID(),t_EVC_MOVING,row.nextMove) ||
      parent_.isNUL() != (row.nextMove > 0)) return false;
  for (const auto& e : emitters_) {
    if (!context->isExist(e.object)) continue; // finite-lifetime attached effect expired
    auto* smoker = dynamic_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(e.object,IUnknownIID)));
    SmokerCheckpoint state;
    if (!smoker || !ReadSmokerCheckpoint(context,*smoker,state)) return false;
    state.x = e.offset.x; state.y = e.offset.y; state.z = e.offset.z;
    row.emitters.push_back(state);
  }
  return true;
}

bool Train::RestoreBody(const TrainSectionState& row) {
  if (!context->isExist(row.attribute.c_str()) ||
      (!row.commander.empty() && !context->isExist(row.commander.c_str())) ||
      !Bind(context->searchObject(row.attribute.c_str()),row.route.c_str(),row.commander.c_str(),
            row.distance,true) || geometry_ != row.geometry ||
      !journey_.Restore(row.distance,row.wait,row.pauses)) return false;
  lastTime_ = row.lastMove;
  if (row.nextMove > 0) {
    KR_Event next;
    next.init(t_EVC_MOVING,row.nextMove,getObjectID(),getObjectID());
    issueEvent(next);
  }
  health_ = row.health;
  for (const auto& e : row.emitters) {
    if (!context->isExist(e.attribute.c_str())) return false;
    KR_Event attach;
    attach.init(train_EV_ATTACH_SMOKER,e.start,getObjectID(),getObjectID());
    attach.data.open(EDO_WRITE).putObjectID(context->searchObject(e.attribute.c_str()))
        .putDouble(e.x).putDouble(e.y).putDouble(e.z).close();
    if (!AttachSmoker(attach,e.name)) return false;
    const auto smokerID = emitters_.back().object;
    auto* smoker = static_cast<Smoker*>(static_cast<KR_Object*>(context->queryInterface(smokerID,IUnknownIID)));
    if (!ApplySmokerCheckpoint(context,*smoker,e)) return false;
  }
  return true;
}

bool Train::Link(const TrainSectionState& row) {
  if (row.child.empty()) return true;
  auto* child = Find(context->searchObject(row.child.c_str()));
  if (!child || !child->parent_.isNUL() || child->routeID_ != routeID_) return false;
  gap_ = row.gap;
  child_ = child->getObjectID();
  child->parent_ = getObjectID();
  return true;
}

class TrainTable final : public ct_SubjectTable {
 public:
  TrainTable() { registerClass("Train"); }
  bool isRendering() override { return true; }
 private:
  void allocObjects(int count) override {
    objects_.reset(new (std::nothrow) Train[count]);
    if (!objects_) m_maxObjectQnty = 0;
  }
  void freeObjects() override {
    objects_.reset();
    m_maxObjectQnty = 0;
  }
  ct_Object* getObjectPTR(int index) override { return &objects_[index]; }
  std::unique_ptr<Train[]> objects_;
};
} // namespace

ct_SubjectTable& TrainSubjects() {
  static TrainTable table;
  return table;
}

bool ReadTrainSections(SimulationContext* context, std::vector<TrainSectionState>& records) {
  if (!context) return false;
  std::vector<TrainSectionState> captured;
  auto& table = TrainSubjects();
  for (auto* item=table.findFirstSubject(); item; item=table.findNextSubject(item)) {
    captured.emplace_back();
    if (!static_cast<Train*>(item)->Capture(captured.back())) return false;
  }
  std::sort(captured.begin(),captured.end(),[](const auto& a,const auto& b){ return a.name < b.name; });
  records.swap(captured);
  return true;
}

void ClearTrainSections(SimulationContext* context) {
  auto& table = TrainSubjects();
  for (auto* item=table.findFirstSubject(); item; item=table.findNextSubject(item))
    static_cast<Train*>(item)->Unlink();
  while (auto* first=table.findFirstSubject()) context->removeObject(first->getObjectID());
}

bool CreateTrainSections(SimulationContext* context, const std::vector<TrainSectionState>& records) {
  const auto table = g_arena.searchSeanceClassTable("Train");
  for (const auto& row : records)
    if (table == ct_NULLID || context->isExist(row.name.c_str()) ||
        g_arena.newObject(table,row.name.c_str()).isNUL()) return false;
  return true;
}

bool ApplyTrainSections(SimulationContext* context, const std::vector<TrainSectionState>& records) {
  std::vector<Train*> owners;
  for (const auto& row : records) {
    const auto id = context->searchObject(row.name.c_str());
    auto* actor = dynamic_cast<Train*>(static_cast<KR_Object*>(context->queryInterface(id,IUnknownIID)));
    if (!actor || !actor->RestoreBody(row)) return false;
    owners.push_back(actor);
  }
  for (std::size_t i=0; i<records.size(); ++i)
    if (!owners[i]->Link(records[i])) return false;
  for (auto* owner : owners)
    if (!owner->PlaceConsist()) return false;
  return true;
}
