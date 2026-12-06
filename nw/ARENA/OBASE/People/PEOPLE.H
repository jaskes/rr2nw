/*
 * File  : C:\WinGame\OBASE\People\People.h
 * Autor :
 * Ver   1.0 
 */
#ifndef __People_H__INCLUDED
#define __People_H__INCLUDED

#if !defined(__VIEW_H__) || !defined(__LAND_H__)
#define LAST_H__VIEW
#include "game.h"
#endif
#include <cstdint>
#include "scene.h"
#include "..\DynObj\DynObj.h"
#include "storage/h/subject.h"
#include "storage/h/attr.h"
#include "kernel/h/active.h"
#include "i/dynobj.i"
#include "i/skin.i"
#include "obase/skin/SkinVehicleAnimation.h"
#include "i/unit.i"

enum
{
  KILL_NONE,
  KILL_FALLOW_1,
  KILL_FALLOW_2,
  KILL_WALK_1,
  KILL_WALK_2,
  KILL_SINK
};

enum
{
  pe_STATE_DEFAULT,
  pe_STATE_ATTACK,
  pe_STATE_BACK
};

class AttributePeople;


#pragma warning 004 10

typedef struct {
	
    KR_ObjectID		m_peopleAttrID;
    KR_ObjectID     m_routeID;
    int             m_curNode;
    double          m_damage;
    KR_ObjectID            m_commanderID;

    CFVector3              m_dir;
    CFVector3              m_nextNode;
    double                 m_prevTime;
    double                 m_rotateOx, 
                           m_rotateOy,
                           m_rotateOz;
    double                 m_calcPosInc;
    double                 m_hAngle;
    double                 m_prevShootTime;
    double                 m_correctScale;

    KR_ObjectID            m_snd;
    int                    m_killed;

    double                 m_kill_startPhase,
                           m_kill_deltaVAngle,
                           m_kill_time;
    int                    m_deleted;
    double                 m_lastDamageTime;
    CFVector3              m_returnPoint;
    int                    m_isNotCreate;
    CFVector3              m_minPos, m_maxPos;

    enum { MAX_STATE = 4 };

    int                    m_stateSP;
    int                    m_state[MAX_STATE];
    KR_ObjectID            m_enemyID[MAX_STATE];
    // May retail keeps the movement target that belongs to every state frame.
    // Popping an attack resumes the authored route instead of retaining the
    // vanished enemy position.
    CFVector3              m_stateNextNode[MAX_STATE];

    CFVector3              m_lastMovePos;
    double                 m_lastMoveDeltaT;
    int                    m_prevStartShoot;

    int                    m_stoped;
    int                    m_isClz;

    // May retail CreateManEx state. backSpaceNode controls the end-of-route
    // policy: -1 loops to node zero, 0 stops at the final node and positive N
    // rewinds N nodes. previousRouteNode anchors the active route segment.
    int                    m_startBackSpaceNode;
    double                 m_startMoveDelay;
    int                    m_previousRouteNode;
    double                 m_routeDeviationTime;
    // May retail ON_OBJ recovery shrinks the static sweep radius while a
    // contact is being escaped; it is independent from route deviation time.
    double                 m_obstacleRecoveryTime;
} PeopleData;

class People : public ct_Subject,
               public IDynamicObject,
               public IUnit,
               public PeopleData
{
	void setPeopleAttr();
    void replaceEnemySearch(double when);
 public:
    static constexpr double physicalAimPeriod=.025;
    static constexpr double physicalSensePeriod=4*physicalAimPeriod;
    void startPhysicalSensing(double now,std::uint64_t unit);
    AttributePeople        *m_attr;    
    CViewObjectRef         m_skin;
    s_ViewDynamicObject    m_viewDynObj;
    ISkin                 *m_askin;
    SkinVehicleAnimation      m_vehicleAnimation;
        
    
    int                    getState() const
        { return m_stateSP > 0 ? m_state[m_stateSP-1] : pe_STATE_DEFAULT; }
    KR_ObjectID            getEnemyID() const
        { return m_stateSP > 0 ? m_enemyID[m_stateSP-1] : KR_ObjectID::NUL(); }
    void                   pushState( int state, KR_ObjectID enemyID );
    void                   initState() { m_stateSP = 0; pushState(pe_STATE_DEFAULT,KR_ObjectID::NUL()); }
    void                   popState ();


    void     onKilled( const CFVector3 &explPos, double ts );
    void     onShoot(double ts);
    bool     isShooter();
    double   movementSpeed() const;
    double   combatPower() const;
    bool     physicalWeaponSight(const KR_ObjectID &target,const CFVector3 &aim,CFVector3 &muzzle,CFVector3 &facing,bool *yawMounted=nullptr);
    bool     trackPhysicalTarget(CFVector3 &aim,bool &holdPosition,CFVector3 *weaponOrigin=nullptr);
	
             People();
    virtual ~People();
    virtual int  receiveEvent( KR_Event &event );
    virtual void draw        ();
    virtual void addNotify   ();
    virtual void removeNotify();

    virtual void render   ( CViewDynamicList &list, double ts );
    virtual void endRender( CViewScene *scene );
    virtual CFVector3     realPosition();
    virtual void          onView(double time);

    virtual void        onEnterAudibleZone(double ts);
    virtual void        onExitAudibleZone (double ts);

    void nexNodeDefault(KR_Event &event);
    void manoeuvre(KR_Event &event, 
                    const CFVector3 &pos,
                    const CFVector3 &mpos
                   );
    void attackAllways(KR_Event &event, const CFVector3 &pos);
    void moveKilled( KR_Event &event, double deltaT );
    void nexNodeAttackFar(KR_Event &event, 
                              const CFVector3 &pos,
                              const CFVector3 &mpos,
                              IDynamicObject *dobj
                             );
    void nexNodeAttackNear(KR_Event &event, 
                              const CFVector3 &pos,
                              const CFVector3 &mpos,
                              IDynamicObject *dobj
                             );

    virtual void      *queryInterface( int interNum );
    // ----- interface IDynamicObject
    virtual CFVector3  getPos      ();
    virtual double     getHAngle   ();
    virtual CFVector3  getUpVector ();
    virtual CFVector3  getCenter   (); // Относительно 0 объекта
    virtual double     getRadius   (); // Относительно центра
    virtual double     getRadius0  (); // Относительно 0 объекта
    virtual CFVector3  getMoveDir  (); // Направление движения
    virtual double     getMoveSpeed(); // Скорость
    virtual void       getMatrix   ( CFMatrix3x4 &m );

    // ----- interface IUnit
    virtual double getPower   (); // Сила юнита 0..10
    virtual int    isFriend   ( const KR_ObjectID &commanderID );
    virtual double getDamage  (); // Целостность от 0..1
    virtual void   setDamage  ( double d, const CFVector3 &pos, double ts, KR_ObjectID from );
    virtual double desireShoot();
    virtual KR_ObjectID getCommander();
    virtual void   setCommander(KR_ObjectID oID);

    virtual double 	getMass	   () {return 1;}	// Масса
    virtual TCCFMatrix3x4 &GetDir  () {return m_skin.GetDir(); }
    virtual void SetDir(TCSFMatrix3x4 &dir) { m_skin.GetDirModify() = dir; }
    
    virtual bool  shouldDump () { return true; } 	
    virtual bool  dump(PIN_SaveFile & sf);
    virtual bool  load(PIN_SaveFile & );
    virtual void  loadNotify();

    bool restoreStableReferences(const KR_ObjectID &attribute,
                                 const KR_ObjectID &route);
    bool stableReferencesReady() const;

    void crashExpl( CFVector3 pos, double time );
    void crashCreateCorpse( CFVector3 pos, double time );
    void moveKilled_FALLOW_checkClz( KR_Event &event );
    void moveKilled_FALLOW_1( KR_Event &event, double deltaT );
    void moveKilled_FALLOW_2( KR_Event &event, double deltaT );
    void moveKilled_FALLOW_SINK( KR_Event &event, double deltaT );

    void setPosition(  const CFVector3 &vec  );
    void setMovingPosition( const CFVector3 &vec, double deltaT );
    void setRoutePosition( const CFVector3 &vec, double movementDistance,
                           double deltaT, int moving );
    void setHAngle( double hAngle );
    void setHAngleFixDir( double hAngle );
};

int PeopleFreeObjectCount();
bool PeopleAttributeExists(const KR_ObjectID &attribute);


#pragma warning 004 1

#endif // ifndef __People_H__INCLUDED
/* End of file C:\WinGame\OBASE\People\People.h */
