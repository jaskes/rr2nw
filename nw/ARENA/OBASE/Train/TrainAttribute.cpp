#include "TrainAttribute.h"
#include <memory>

namespace {
class AttributeTrain final : public ct_Attribute {
 public:
  AttributeTrain();
  void addNotify() override {
    ct_Attribute::addNotify();
    profile=TrainProfile{};
  }
  TrainProfile profile;
 private:
  ct_AttrItem fields_[14];
};
class TrainAttributeTable final : public ct_AttributeTable {
 public:
  TrainAttributeTable() { registerClass("TrainAttr"); }
 private:
  void allocObjects(int count) override {
    objects_.reset(new (std::nothrow) AttributeTrain[count]);
    if (!objects_) m_maxObjectQnty = 0;
  }
  void freeObjects() override {
    objects_.reset();
    m_maxObjectQnty = 0;
  }
  ct_Object* getObjectPTR(int index) override { return &objects_[index]; }
  std::unique_ptr<AttributeTrain[]> objects_;
};

AttributeTrain::AttributeTrain() {
  fields_[0].set("m_skinName",profile.skinName);
  fields_[1].set("m_calcPosIncrement",profile.calcPosIncrement);
  fields_[2].set("m_speed",profile.speed);
  fields_[3].set("m_rotateVertical",profile.rotateVertical);
  fields_[4].set("m_rotateHorizontal",profile.rotateHorizontal);
  fields_[5].set("m_smeshable",profile.smeshable);
  fields_[6].set("m_power",profile.power);
  fields_[7].set("m_initialDamage",profile.initialDamage);
  fields_[8].set("m_corpseAttrName",profile.corpseAttrName);
  fields_[9].set("m_speedMul",profile.speedMul);
  fields_[10].set("m_idleTime",profile.idleTime);
  fields_[11].set("m_targetFindDistance",profile.targetFindDistance);
  fields_[12].set("m_yOffset",profile.yOffset);
  fields_[13].set("m_soundName",profile.soundName);
  linkTable(fields_,14);
}
}

ct_AttributeTable& TrainAttributes() {
  static TrainAttributeTable table;
  return table;
}

const TrainProfile* FindTrainAttribute(const KR_ObjectID& id) {
  const auto* attr=static_cast<const AttributeTrain*>(TrainAttributes().searchAttribute(id));
  return attr ? &attr->profile : nullptr;
}
