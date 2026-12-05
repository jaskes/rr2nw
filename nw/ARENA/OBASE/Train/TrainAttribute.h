#pragma once

#include "storage/h/attr.h"

struct TrainProfile {
  ct_AttrStr skinName{}, soundName{}, corpseAttrName{};
  double calcPosIncrement=.04, speed=5, power=0, initialDamage=1;
  double speedMul=.99, idleTime=1, targetFindDistance=300, yOffset=0;
  int rotateVertical=1, rotateHorizontal=1, smeshable=2;
};

ct_AttributeTable& TrainAttributes();
const TrainProfile* FindTrainAttribute(const KR_ObjectID& id);
