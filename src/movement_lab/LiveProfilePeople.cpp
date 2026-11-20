#include "LiveProfileDetails.h"
#include <iomanip>
#include <iostream>

// These legacy family headers each include the non-repeatable game.h chain.
// Keep their adapters in separate translation units.
#include "obase/people/People.h"
#include "h/super.h"

bool PrintPeopleDetails(KR_Object* object) {
  auto* people = dynamic_cast<People*>(object);
  if (!people) return false;
  const char* attribute = g_super.m_context->searchObject(people->m_peopleAttrID);
  std::cout << "\tattribute=" << std::quoted(attribute ? attribute : "")
            << "\tdead=" << people->m_killed << "\tuncreated=" << people->m_isNotCreate;
  PrintProfileBounds(people->m_skin.Model());
  return true;
}
