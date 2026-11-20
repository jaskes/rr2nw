#include "LiveProfileDetails.h"
#include "obase/tank/Tank.h"

bool PrintTankDetails(KR_Object* object) {
  auto* tank = dynamic_cast<Tank*>(object);
  if (!tank) return false;
  PrintProfileBounds(tank->m_skin.Model());
  return true;
}
