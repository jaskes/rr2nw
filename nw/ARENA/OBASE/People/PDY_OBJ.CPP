#include "People.h"
#include "message/peopmsg.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include "kernel/h/s_debug.h"
#include "kernel/h/session.h"
#include "zav.h"
#include <cstdlib>
#include <cstring>

void      *People::queryInterface( int interNum )
{
    switch( interNum )
    {
    case IUnknownIID:       return (KR_Object*)this;
    case IDynamicObjectIID: if(  m_isNotCreate  )
                                 return 0;
                            return (IDynamicObject*)this;

    case IUnitIID:          
                            return (IUnit*)this;
    }

    return 0;
}

// ----- interface IDynamicObject
CFVector3  People::getPos()
{
    CFMatrix3x4 m;
    getMatrix(m);
    return getPosition()+m*getCenter();
}

double     People::getHAngle   ()
{
     return m_rotateOy;
}

CFVector3  People::getUpVector ()
{
     return CFVector3(0,1,0); // FIXME
}

CFVector3  People::getCenter   () // Относительно 0 объекта
{
    return m_skin.Model()->Center();
}

double     People::getRadius   () // Относительно центра
{
    return m_skin.Model()->Radius();
}

double     People::getRadius0  () // Относительно 0 объекта
{
    return m_skin.Model()->Radius0();
}

CFVector3  People::getMoveDir  () // Направление движения
{
    return Normal(m_dir);
}

double     People::getMoveSpeed() // Скорость
{
    return Abs(m_dir);
}

void       People::getMatrix   ( CFMatrix3x4 &m )
{
    m.LoadIdentity()
     .RotateOyL(-m_hAngle-M_PI/2); // FIXME
}


double People::getPower   () // Сила юнита 0..10
{
   return combatPower();
}

int    People::isFriend   ( const KR_ObjectID &commanderID )
{
   if(  m_commanderID.isNUL()  )
        return 1;
   return m_commanderID==commanderID;
}

double People::getDamage  () // Целостность от 0..1
{
   return m_damage;
}

void   People::setDamage  ( double d, const CFVector3 &pos, double ts, KR_ObjectID fromID)
{
   if(  isShooter() && m_killed==KILL_NONE )
   {
        pushState(pe_STATE_ATTACK,fromID);

        if(  ts-m_lastDamageTime>2.0 )
        {
             while(  context->removeEvent(pe_EVC_NEXTNODE,getObjectID())==1  ) {}
             KR_Event event;
             event.label  = pe_EVC_NEXTNODE;
             event.source = getObjectID();
             event.destination = getObjectID();
             event.timeStamp   = ts;
             issueEvent( event );
        }
        m_lastDamageTime = ts;
   }

   static const char* trace=std::getenv("RR2NW_DAMAGE_TRACE");
   if (trace) {
       const char* name=context->searchObject(getObjectID());
       if (name && std::strcmp(trace,name)==0) {
           const char* from=fromID.isNUL() ? nullptr : context->searchObject(fromID);
           echo("Damage %s at %.3f by %s amount %.5f impact %.2f %.2f %.2f",name,ts,
               from ? from : "<world>",d,pos.x,pos.y,pos.z);
       }
   }
   m_damage -= d;
   if(  m_damage <= 0  )
   {
        onKilled(pos,ts);
   }
}

KR_ObjectID People::getCommander()
{
   return m_commanderID;
}

double People::desireShoot()
{
   return isShooter();
}

void   People::setCommander(KR_ObjectID oID)
{
    m_commanderID = oID;
    if (context->movement && context->movement->Owns(getObjectID()) && isShooter())
        startPhysicalSensing(Session::m_moment,context->movement->PhysicalUnitId(getObjectID()));
    else
        replaceEnemySearch(Session::m_moment+5.0);
}

void People::startPhysicalSensing(double now,std::uint64_t unit)
{
    if (!isShooter()) return;
    if (m_commanderID.isNUL()) {
        if (getState()==pe_STATE_ATTACK) popState();
        return;
    }
    // Newly visible actors also need the same first scan after a save/load.
    // Arena slots are reassigned; physical unit IDs survive the checkpoint.
    const unsigned slot=unsigned(unit%4);
    const unsigned next=unsigned(Session::m_simulationTick+1)%4;
    replaceEnemySearch(now+(1+(slot+4-next)%4)*physicalAimPeriod);
}

void People::replaceEnemySearch(double when)
{
    // Retail scripts can assign a commander repeatedly. Commander assignment
    // replaces state, so keep only one future target-search owner instead of
    // accumulating competing combat ticks on the same unit.
    while(  context->removeEvent(pe_EVC_FIND_ENEMY,getObjectID())==1  ) {}
    KR_Event    event;

    event.label = pe_EVC_FIND_ENEMY;
    event.source = getObjectID();
    event.destination = getObjectID();
    event.timeStamp = when;
    issueEvent( event );
}
