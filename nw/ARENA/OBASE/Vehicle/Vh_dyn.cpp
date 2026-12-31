/*
 * File  : C:\NW\ARENA\OBASE\Vehicle\Vehicle.cpp
 * Autor :
 * Ver   1.0 
 */
#define LAST_H__VIEW
#include <cmath>
#include <stdexcept>

#include "game.h"
#include "scene.h"
#include "Vehicle.h"
#include "kernel/h/context.h"
#include "kernel/h/echo.h"
#include "kernel/h/s_debug.h"
#include "message/vehiclemsg.h"
#include "message/bulmsg.h"
#include "phisics.h"
#include "vh_vessel.h"
#include "vs_zav.h"
#include "hardware.h"
#include "kernel/h/session.h"
#include "graph.h"
#include "i/taxi.i"
#include "enum/spaceEnum.h"
#include "sound.h"
#include "filesys.h"
#include "briefing.h"

#include "obase/sound/wavobj.h"
#include "message/skinmsg.h"
#include "../taxi/taxi.h"
#include "h/olevel.h"

//CVesselEmv   SEmvAttrs;
//CVesselWheels SWheelsAttrs;




Vehicle *g_vehicle = 0;

SEmvAttrs      g_emvAttr0;
SEmvAttrs      g_emvAttr1;
SEmvAttrs      g_emvAttrDragon;
SWheelsAttrs   g_walkAttr0;
SWheelsAttrs   g_tankAttr1;
SWheelsAttrs   g_tankAttr2;
SWheelsAttrs   g_tankAttr3;
SWheelsAttrs   g_tankAttr4;
SWheelsAttrs   g_tankAttr5;
SWheelsAttrs   g_dead;

CVesselEmv     g_emv;
CVesselWheels  g_tank;
CVesselWheels  g_walk;

namespace
{
bool g_preserveExternalControlSubscription = false;
}


//==========================================================================
void Vehicle::addNotify()
{
	ct_Subject::addNotify();
	m_backendEnginePlayback = 0;
	m_backendBriefingPlayback = 0;

        carrierAddNotify(context,Session::m_moment);
        m_secBulletCnt = 30;
        m_attr   = 0;
        m_vessel = 0;
        m_firePrim = false;
        m_fireSec  = false;
        m_primEnable = true;
        m_secEnable  = true;
        m_firePrimPress = false;
        m_fireSecPress  = false;
        m_playedBrief   = false;
        lastDamageHit={};
        m_lastLeaveTime = -10;
        m_skipTime = -1;
        m_lastTime = Session::m_moment;
	
	m_dead = 0;
	m_isTakingTaxiNow = 0;                                                  
        
    m_vehicleAttrDefaultID = context->searchObject("Vehicle.Attr.default");
	m_vehicleAttrDeadID    = context->searchObject("Vehicle.Attr.dead");

    RTCHECK(!m_vehicleAttrDefaultID.isNUL(),"Unknown object 'Vehicle.Attr.default'");
	RTCHECK(!m_vehicleAttrDeadID.isNUL(),"Unknown object 'Vehicle.Attr.dead'");

	InitSound();
}

//-------------------------------------------------------------
void Vehicle::removeNotify()
{
	ct_Subject::removeNotify();
        carrierRemoveNotify(context,Session::m_moment);
	SoundState_StopPlayback(&m_backendEnginePlayback);
	SoundState_StopPlayback(&m_backendBriefingPlayback);

	if (m_lpCE)
	{
		m_lpCE->Release();
		m_lpCE = NULL;
	}

	/*if (m_lpCannonCE)
	{
		m_lpCannonCE->Release();
		m_lpCannonCE = NULL;
	}*/

	if (m_lpDL)
	{
        	m_lpDL->Release();
        	m_lpDL = NULL;        
	}
}
	

VehicleTable  __classTable;
AttributeTableVehicle __attrVehicleTable;

 /*************************************
  *
  *   VehicleTable implementation
  *
  *************************************/

void VehicleTable::ReadConfig()
{
    // Each Level overrides selected defaults. Preserve the same starting
    // state here as a fresh process, including zero-initialized legacy fields.
    static const SWheelsAttrs wheelDefaults;
    static const SEmvAttrs airDefaults;
    CConfigFile cf("vessels.cfg");
    const auto read = [&](auto& profile, const auto& defaults, const char* section) {
        profile = defaults;
        profile.Read(cf, section);
    };
    read(g_walkAttr0, wheelDefaults, "Walk0");
    read(g_tankAttr1, wheelDefaults, "Tank1");
    read(g_tankAttr2, wheelDefaults, "Tank2");
    read(g_tankAttr3, wheelDefaults, "Tank3");
    read(g_tankAttr4, wheelDefaults, "Tank4");
    read(g_tankAttr5, wheelDefaults, "Tank5");
    read(g_dead, wheelDefaults, "Dead");
    read(g_emvAttr0, airDefaults, "Emv0");
    read(g_emvAttr1, airDefaults, "Emv1");
    read(g_emvAttrDragon, airDefaults, "Dragon");
}



 //============================================================
void VehicleTable::allocObjects( int objectQnty )
 {
    ReadConfig();
    m_table = new Vehicle[ objectQnty ];

    if(  m_table == NULL  )
         m_maxObjectQnty = 0;
 }

 //============================================================
void VehicleTable::freeObjects()
 {
    delete [] m_table;
    m_table = NULL;
    m_maxObjectQnty = 0;
 }

 //============================================================
ct_Object *VehicleTable::getObjectPTR( int index )
 {
    s_ASSERT( index >= 0 && index <= m_maxObjectQnty ,"VehicleTable::getObjectPTR");
    return &(m_table[ index ]);
 }

int VehicleTable::freeObjectCount() const
 {
    int count = 0;
    for (const ct_Object *object = m_freeList; object != NULL;
         object = object->next())
        ++count;
    return count;
 }

 /*************************************
  *
  *   AttributeTable implementation
  *
  *************************************/

 //============================================================
void AttributeTableVehicle::allocObjects( int objectQnty )
 {
    m_table = new AttributeVehicle[ objectQnty ];

    if(  m_table == NULL  )
         m_maxObjectQnty = 0;
 }

 //============================================================
void AttributeTableVehicle::freeObjects()
 {
    delete [] m_table;
    m_table         = NULL;
    m_maxObjectQnty = 0;
 }

 //============================================================
ct_Object *AttributeTableVehicle::getObjectPTR( int index )
 {
    s_ASSERT(index>=0 && index <m_maxObjectQnty,"AttributeTable::getObjectPTR");
    return &(m_table[ index ]);
 }


 /*********************************
  *
  *   Vehicle implementation
  *
  *********************************/

    // IDynamicObject interface

 //============================================================
CFVector3  Vehicle::getPos      ()
{
    return getPosition();
}

 //============================================================
double     Vehicle::getHAngle   ()
{
    const CFMatrix3x4 &m = m_vessel->GetDir();
    CFVector3 dir = -m.Row(2);
    if(  dir.x==0 && dir.z==0  )
         return 0;
    return atan2(dir.z,dir.x);
}

 //============================================================
CFVector3  Vehicle::getUpVector ()
{
    return CFVector3(0,1,0); // FIXME
}

 //============================================================
CFVector3  Vehicle::getCenter   () // Относительно 0 объекта
{
    return CFVector3(0,m_attr->m_centerOffsetY,0);
}

 //============================================================
double     Vehicle::getRadius   () // Относительно центра
{
    return m_attr->m_radius;
}

 //============================================================
double     Vehicle::getRadius0  () // Относительно 0 объекта
{
    return m_attr->m_radius0;
}

 //============================================================
CFVector3  Vehicle::getMoveDir  () // Направление движения
{
    return Normal(m_vessel->Speed());
}

 //============================================================
double     Vehicle::getMoveSpeed() // Скорость
{
    return Abs(m_vessel->Speed());
}

bool Vehicle::ApplyExplosionImpulse(const CFVector3 &impulse, double factor)
{
    if (m_vessel == 0 || !std::isfinite(impulse.x) ||
        !std::isfinite(impulse.y) || !std::isfinite(impulse.z) ||
        !std::isfinite(factor) || factor < 0.0)
        return false;
    const double mass = m_vessel->GetMass();
    if (!std::isfinite(mass) || mass <= 0.0)
        return false;
    const CFVector3 speedBefore = m_vessel->Speed();
    const double scale = factor/mass;
    const CFVector3 speedAfter = speedBefore + impulse*scale;
    if (!std::isfinite(scale) || !std::isfinite(speedBefore.x) ||
        !std::isfinite(speedBefore.y) || !std::isfinite(speedBefore.z) ||
        !std::isfinite(speedAfter.x) || !std::isfinite(speedAfter.y) ||
        !std::isfinite(speedAfter.z))
        return false;
    m_vessel->ApplyImpulse(impulse, factor);
    const CFVector3 appliedSpeed = m_vessel->Speed();
    return std::isfinite(appliedSpeed.x) &&
           std::isfinite(appliedSpeed.y) &&
           std::isfinite(appliedSpeed.z);
}

void CVesselEmv::ReadDriverInput(double seconds,PhysicalDriverInput &input)
{
    const double turn=MinMax(m_fInclineReq+m_joy.x+m_mouse.x/seconds,-1.,1.);
    const double pitch=MinMax(m_fVertRotReq+m_joy.y+m_mouse.y/seconds,-1.,1.);
    input.forward=m_fThrottle;
    input.side=MinMax(m_fStrafeReq+(m_bStrafe ? turn : 0.),-1.,1.);
    input.up=MinMax(m_fStrafeVertReq-(m_bStrafe ? pitch : 0.),-1.,1.);
    input.turn=m_bStrafe ? 0. : turn;
    input.pitch=m_bStrafe ? 0. : pitch;
    input.roll=m_fAxisRotReq;
    m_mouse=CFVector2(0,0);
}

bool Vehicle::AdvancePhysicalInput(double now)
{
    CVesselWheels *wheels = dynamic_cast<CVesselWheels *>(m_vessel);
    if (!m_vessel || !std::isfinite(now)) return false;
    if (now > m_lastTime) {
        if (wheels) wheels->AccumulatePhysicalInput(now-m_lastTime);
        m_lastTime = now;
    }
    return true;
}

bool Vehicle::OnFoot() const
{
    return m_vessel == &g_walk && m_vehicleAttrID == m_vehicleAttrDefaultID;
}

void Vehicle::LookOnFoot(double yaw, double pitchDown)
{
    if (OnFoot() && !m_dead && !m_isTakingTaxiNow)
        g_walk.LookOnFoot(yaw, pitchDown);
}

bool Vehicle::ReadWalkingIntent(double now, CFVector3 &velocity, CFVector3 &jumpImpulse)
{
    if (m_vehicleAttrID!=m_vehicleAttrDefaultID || !AdvancePhysicalInput(now)) return false;
    auto &wheels = *static_cast<CVesselWheels *>(m_vessel);
    velocity = wheels.WalkingIntent();
    CFVector3 delta;
    jumpImpulse = wheels.ResolveJump(delta) ? delta*wheels.GetMass() : CFVector3(0,0,0);
    return true;
}

bool Vehicle::ReadDriverInput(double now,double seconds,PhysicalDriverInput &input)
{
    if (!AdvancePhysicalInput(now) || seconds<=0) return false;
    input=PhysicalDriverInput{};
    if (auto *wheels=dynamic_cast<CVesselWheels *>(m_vessel)) {
        input.forward=wheels->ThrottleValue();
        input.boost=wheels->BoostHeld();
        input.turn=wheels->DriverTurn();
        input.side=wheels->DriverStrafe();
        input.up=wheels->DriverVertical();
        wheels->ResolveJump(input.jumpDeltaVelocity);
        return true;
    }
    if (auto *air=dynamic_cast<CVesselEmv *>(m_vessel)) {
        air->ReadDriverInput(seconds,input);
        return true;
    }
    return false;
}

void Vehicle::PublishDriverState(const CFMatrix3x4 &model,const CFVector3 &eye,
                                const CFVector3 &velocity,bool supported,bool swimming)
{
    if (auto *wheels=dynamic_cast<CVesselWheels *>(m_vessel)) wheels->PublishDriverState(model,eye,velocity,supported,swimming);
    else static_cast<CVesselEmv *>(m_vessel)->PublishDriverState(model,eye,velocity,supported);
    ct_Subject::setPosition(Pos());
}

bool Vehicle::SwitchToWalking(double time)
{
    const auto previous=m_vehicleAttrID;
    closePanel(time);
    m_vehicleAttrID=m_vehicleAttrDefaultID;
    if (!setVehicleAttr()) { m_vehicleAttrID=previous; openPanel(time); return false; }
    m_damage=m_player.getDamage();
    openPanel(time);
    return true;
}

bool Vehicle::ReadWheelSphere(CFVector3 &center, double &radius) const
{
    const CVesselWheels *wheels = dynamic_cast<const CVesselWheels *>(m_vessel);
    if (wheels == NULL) return false;
    center = wheels->CollisionCenter();
    radius = wheels->CollisionRadius();
    return true;
}

void Vehicle::PublishWalkingState(const CFVector3 &center, const CFVector3 &velocity,
                                  bool supported, const CFVector3 &normal, bool swimming)
{
    // Caller checked the current vessel and Arena owner before publication.
    static_cast<CVesselWheels *>(m_vessel)->PublishWalkingState(center, velocity, supported, normal, swimming);
    ct_Subject::setPosition(Pos());
}

double Vehicle::VesselMass() const
{
    return m_vessel == 0 ? 0.0 : m_vessel->GetMass();
}

const void *Vehicle::SaveVesselRuntimeState()
{
    return m_vessel == 0 ? 0 : m_vessel->SaveGame();
}

bool Vehicle::LoadVesselRuntimeState(const void *state)
{
    return m_vessel != 0 && state != 0 && m_vessel->LoadGame(state);
}

 //============================================================
void       Vehicle::getMatrix   ( CFMatrix3x4 &m )
{
    m.LoadTransposed(m_vessel->GetDir());
    //m.TranslateL( getPosition() );
}

    // IUnit interface
 //============================================================
double Vehicle::getPower() // Сила юнита 0..10
{
	return m_attr->m_power;
}

 //============================================================
int    Vehicle::isFriend( const KR_ObjectID &commanderID )
{
    return !(player().isRenegat(commanderID));
}

KR_ObjectID Vehicle::getCommander()
{
    return KR_ObjectID::NUL(); //FIXME
}

 //============================================================
double Vehicle::getDamage() // Целостность от 0..1
{
    return m_damage;
}

void *Vehicle::queryInterface( int interNum )
 {
    switch( interNum )
    {
    case IUnknownIID:       return (KR_Object*)this;
    case IDynamicObjectIID: return (IDynamicObject*)this;

    case IUnitIID:          if ((!m_dead) && (!m_playedBrief))
				return (IUnit*)this;
			    else
				return NULL;

    case IVehicleIID:       return this;
    case IPlayerIID:        return (IPlayer*)(&m_player);
    case ICarrierIID:       return (ICarrier*)this;
    }

    return 0;
 }

CFVector3  Vehicle::realPosition()
{
    return CFVector3(1e10,1e10,1e10);
}

void AttributeVehicle::update(double)
{
    if(  m_panelName[0] != 0  )
    {
         m_panel = new CGRPanel(m_panelName);
         m_panel->SetResolution(_gr_nScreenWidth,_gr_nScreenHeight);
    }
    else m_panel = 0;

    m_taxiID           = context->searchObject(m_taxiName);
    if( m_type )
        RTCHECK1(!m_taxiID.isNUL(),"Unknown object '%s'",m_taxiName);

    m_bulletTable     = g_arena.searchSeanceClassTable("Bullet");
    m_bulletAttrIndex = g_arena.getAttributeIndex(
                                       g_arena.searchSeanceClassTable("BulletAttr"),
                                       context->searchObject(m_bulletAttrName)
                                      );

    m_bulletSecAttrIndex = g_arena.getAttributeIndex(
                                       g_arena.searchSeanceClassTable("BulletAttr"),
                                       context->searchObject(m_bulletSecAttrName)
                                      );
}

void AttributeVehicle::removeNotify()
{
   ct_Attribute::removeNotify();
   delete m_panel;
   m_panel = 0;
}

void Vehicle::setBriefingSound(char * name, int cycle, double ts)
{
	if (name)
	 if (strcmp(name,"same")==0)
	 {
          return;
	 }

	SoundState_StopPlayback(&m_backendEnginePlayback);
	SoundState_StopPlayback(&m_backendBriefingPlayback);

	if (m_lpCE)
	{
		m_lpCE->Release();
		m_lpCE = 0;
	}

	m_playingBriefingSound = true;

	if (! name)
		return;	
	if (! * name)
		return;
	
		
	KR_ObjectID  	wavID( context->searchObject(name) );
	ct_ClassTableID ctsndID = g_arena.searchSeanceClassTable("SoundObj");
	
	if( wavID.isNUL() )
		return;
	
	KR_Event event;
	
	event.label       = sk_EV_QUERY_MODEL_PTR;
	event.destination = wavID;
	event.source      = getObjectID();
	event.timeStamp   = ts;
	context->sendEventNow( event ); // Возвращает адрес WAV-объекта
	
	WAVObj    *wav;	
	
	event.data.open(EDO_READ)
		.get(&wav,sizeof(void*))
		.close();

	SSoundStatePlaybackRequest request = {
		wav->m_rsxCE.szFilename,
		wav->m_flags,
		cycle,
		float(snd_engineIntensity),
		0,
		0.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 0.0f,
		SOUND_STATE_CATEGORY_CINEMATIC
	};
	(void)SoundState_AdmitWave(request.fileName, request.flags);
	if (SoundState_StartPlayback(&request, &m_backendBriefingPlayback))
		return;

	if (!lpRSX2Unk)
		return;

	HRESULT hr = CoCreateInstance(
		CLSID_RSXCACHEDEMITTER,     // GUID for cachedemitter object
		NULL,
		CLSCTX_INPROC_SERVER,
		IID_IRSXCachedEmitter,
		(void ** )&m_lpCE);
	
	if ( FAILED(hr) )
	{
		m_lpCE = 0;
		return;
	}
	
	
	RSXCACHEDEMITTERDESC ceDesc;
	
	ZeroMemory(& ceDesc, sizeof(RSXCACHEDEMITTERDESC));
	ceDesc.cbSize = sizeof(RSXCACHEDEMITTERDESC);
	ceDesc.dwFlags = RSXEMITTERDESC_NOSPATIALIZE | RSXEMITTERDESC_NOATTENUATE | RSXEMITTERDESC_NODOPPLER | RSXEMITTERDESC_NOREVERB | RSXEMITTERDESC_PREPROCESS | RSXEMITTERDESC_INMEMORY;
	
	strcpy(ceDesc.szFilename,wav->m_rsxCE.szFilename);
	
	hr = m_lpCE->Initialize(& ceDesc, lpRSX2Unk);
	if ( FAILED(hr) )
	{
		m_lpCE->Release();
		m_lpCE = 0;
		return;
	}
	
	RSXEMITTERMODEL theModel;
	
	memcpy(&theModel,&wav->m_rsxEModel,sizeof(RSXEMITTERMODEL));
	
	theModel.fIntensity = float(snd_engineIntensity);
	
	hr = m_lpCE->SetModel(& theModel);
	
	if ( FAILED(hr) )
	{
		m_lpCE->Release();
		m_lpCE = 0;
		return;
	}
	
	m_lpCE->ControlMedia(RSX_PLAY, cycle, 0);	
}


void Vehicle::updateSound(double ts)
{

	m_playingBriefingSound = false;
	SoundState_StopPlayback(&m_backendEnginePlayback);
	SoundState_StopPlayback(&m_backendBriefingPlayback);

	if (m_lpCE)
	{
		m_lpCE->Release();
		m_lpCE = 0;
	}

	if (!snd_engine || !m_attr)
		return;

	
	if (! * m_attr->m_soundName)
		return;
	
	KR_ObjectID  	wavID( context->searchObject(m_attr->m_soundName) );
	ct_ClassTableID ctsndID = g_arena.searchSeanceClassTable("SoundObj");
	
	if( wavID.isNUL() )
		return;
	
	KR_Event event;
	
	event.label       = sk_EV_QUERY_MODEL_PTR;
	event.destination = wavID;
	event.source      = getObjectID();
	event.timeStamp   = ts;
	context->sendEventNow( event ); // Возвращает адрес WAV-объекта
	
	WAVObj    *wav;	
	
	event.data.open(EDO_READ)
		.get(&wav,sizeof(void*))
		.close();

	SSoundStatePlaybackRequest request = {
		wav->m_rsxCE.szFilename,
		0,
		0,
		float(snd_engineIntensity),
		0,
		0.0f, 0.0f, 0.0f,
		0.0f, 0.0f, 0.0f, 0.0f,
		SOUND_STATE_CATEGORY_VEHICLE
	};
	(void)SoundState_AdmitWave(request.fileName, request.flags);
	if (SoundState_StartPlayback(&request, &m_backendEnginePlayback))
	{
		m_currentPitch = m_attr->m_soundMaxPitch;
		(void)SoundState_SetPlaybackPitch(
			m_backendEnginePlayback, float(m_currentPitch));
		return;
	}

	if (!lpRSX2Unk)
		return;
	
	HRESULT hr = CoCreateInstance(
		CLSID_RSXCACHEDEMITTER,     // GUID for cachedemitter object
		NULL,
		CLSCTX_INPROC_SERVER,
		IID_IRSXCachedEmitter,
		(void ** )&m_lpCE);
	
	if ( FAILED(hr) )
	{
		m_lpCE = 0;
		return;
	}
	
	
	RSXCACHEDEMITTERDESC ceDesc;
	
	ZeroMemory(& ceDesc, sizeof(RSXCACHEDEMITTERDESC));
	ceDesc.cbSize = sizeof(RSXCACHEDEMITTERDESC);
	ceDesc.dwFlags = RSXEMITTERDESC_NOSPATIALIZE | RSXEMITTERDESC_NOATTENUATE | RSXEMITTERDESC_NODOPPLER | RSXEMITTERDESC_NOREVERB | RSXEMITTERDESC_PREPROCESS | RSXEMITTERDESC_INMEMORY;
	
	strcpy(ceDesc.szFilename,wav->m_rsxCE.szFilename);
	
	hr = m_lpCE->Initialize(& ceDesc, lpRSX2Unk);
	if ( FAILED(hr) )
	{
		m_lpCE->Release();
		m_lpCE = 0;
		return;
	}
	
	RSXEMITTERMODEL theModel;
	
	memcpy(&theModel,&wav->m_rsxEModel,sizeof(RSXEMITTERMODEL));
	
	theModel.fIntensity = float(snd_engineIntensity);
	
	hr = m_lpCE->SetModel(& theModel);
	
	if ( FAILED(hr) )
	{
		m_lpCE->Release();
		m_lpCE = 0;
		return;
	}
	
	m_lpCE->ControlMedia(RSX_PLAY, 0, 0);
	m_currentPitch = m_attr->m_soundMaxPitch;
		
}



bool Vehicle::MasterBumpCallBack( ct_Subject  * master, SBumpDef &def )
{
	Vehicle	*veh = (Vehicle*)master;

    //SBumpDef &def = veh->m_vessel->GetBumpDef();
    def.fMass = 1;
    double oRadius;
    CFVector3 oPos, oSpeed;
    KR_ObjectID oID;
    checkDynamicCollision(
			def, // мы
                     veh->getObjectID(),  // кого игнорировать
                     oID,     // объект, о который стукнемся
                     oPos,    // позиция объекта
                     oRadius,
                     oSpeed,
                     s_curTime, veh->publishDynamicContacts );

    if (veh->publishDynamicContacts)
        veh->carrierOnCollision(veh->getObjectID(), oID);
//	nBump = 0;
    /*if(nBump) {
        def.fTime = clzTime;
        def.vel1 = -def.vel;
        def.nBumpFlags = BF_BUMPDYNAMIC;
    }*/

    return def.nBumpFlags != 0;
}


void Vehicle::setAttr(KR_Event &event)
{
   KR_ObjectID nextAttribute;
   event.data.open(EDO_READ)
               .getObjectID(nextAttribute)
             .close();

   const KR_ObjectID previousAttribute = m_vehicleAttrID;
   m_vehicleAttrID = nextAttribute;
   if (!setVehicleAttr())
       m_vehicleAttrID = previousAttribute;
}


bool Vehicle::setVehicleAttr()
{
   ct_Attribute *attr =__attrVehicleTable.searchAttribute(m_vehicleAttrID);
   if( attr==NULL )
   {
        const char *name = context == 0 ? 0 :
                           context->searchObject(m_vehicleAttrID);
        echo( "Vehicle::receiveEvent: Unknown attribute %s",
              name == 0 ? "<unknown>" : name);
        return false;
   }

   AttributeVehicle *nextAttr = (AttributeVehicle*)attr;
   IVessel *nextVessel = 0;

        if(  strcmp(nextAttr->m_dynamic,"Dragon")==0  )
        {
             g_emv.Attach(&g_emvAttrDragon);
             nextVessel = &g_emv;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"Emveshka")==0  )
        {
             g_emv.Attach(&g_emvAttr0);
             nextVessel = &g_emv;
         }
        else
        if(  strcmp(nextAttr->m_dynamic,"Emveshka1")==0  )
        {
             g_emv.Attach(&g_emvAttr1);
             nextVessel = &g_emv;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn0")==0  )
        {
             g_walk.Attach(&g_walkAttr0, m_vehicleAttrID == m_vehicleAttrDefaultID);
             nextVessel = &g_walk;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"Dead")==0  )
        {
             g_walk.Attach(&g_dead);
             nextVessel = &g_walk;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn1")==0  )
        {
             g_tank.Attach(&g_tankAttr1);
             nextVessel = &g_tank;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn2")==0  )
        {
             g_tank.Attach(&g_tankAttr2);
             nextVessel = &g_tank;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn3")==0  )
        {
             g_tank.Attach(&g_tankAttr3);
             nextVessel = &g_tank;
         }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn4")==0  )
        {
             g_tank.Attach(&g_tankAttr4);
             nextVessel = &g_tank;
        }
        else
        if(  strcmp(nextAttr->m_dynamic,"TankGenn5")==0  )
        {
             g_tank.Attach(&g_tankAttr5);
             nextVessel = &g_tank;
        }
        else
        {
             s_ASSERTNQ1("Vehicle::Unknown dynamic %s",nextAttr->m_dynamic);
             return false;
        }
        m_attr = nextAttr;
        m_panel = m_attr->m_panel;
        m_vessel = nextVessel;
        m_vessel->Restart();
        m_vessel->SetMaster( this, MasterBumpCallBack );

        // engine start sound is available
        updateSound(Session::m_moment);        

        static double bounds[6] = 
        {
            0,5120, 0, 245*1.25, -5120, 0
        };
        m_vessel->SetBounds(bounds);
        return true;
}

extern SGRViewport *ZAV_Viewport();

void Vehicle::openPanel(double ts)
{
	reconcilePanelPresentation(true);
	if (g_preserveExternalControlSubscription)
		return;
	KR_Event event;

	event.source	  = getObjectID();
	event.destination = g_hardware.getObjectID();
	event.label		  = CTRL_SUBSCRIBE;
	event.timeStamp	  = ts;
	event.data.open(EDO_WRITE)
				.putObjectID(getObjectID())
	            .putInt(NORMAL)
			  .close();
	getContext()->sendEventNow(event);
}


void Vehicle::drawPanel()
{
    if (!m_panel) return;
    if (m_panel->IsOpen() && m_vessel) {
        const double limit = m_vessel == &g_tank ? g_tank.GaugeSpeedLimit() :
                             m_vessel == &g_emv ? g_emv.GaugeSpeedLimit() :
                             m_vessel == &g_walk ? g_walk.GaugeSpeedLimit() : 0.;
        if (limit > 0. && std::isfinite(limit)) {
            m_panel->DrawInstrumented(getMoveSpeed()/limit, m_secBulletCnt,
                                      g_levelAttr.m_maxSecBulletCnt);
            return;
        }
    }
    m_panel->Draw();
}

bool Vehicle::panelReady() const
{
    return m_panel != 0 && m_panel->IsReady();
}

bool Vehicle::panelOpen() const
{
    return m_panel != 0 && m_panel->IsOpen();
}

unsigned int Vehicle::panelDrawCount() const
{
    return m_panel == 0 ? 0 : m_panel->DrawCount();
}

bool Vehicle::reconcilePanelPresentation(bool shouldOpen)
{
    if (!shouldOpen)
    {
        if (m_panel != 0)
            m_panel->Close();
        GRSetViewport(ZAV_Viewport());
        return !panelOpen();
    }
    if (m_panel == 0)
    {
        GRSetViewport(ZAV_Viewport());
        return true;
    }
    SGRViewport *vp = m_panel->Open();
    GRSetViewport(vp != 0 ? vp : ZAV_Viewport());
    return panelOpen();
}

bool Vehicle::taxiChangeEnabled() const
{
    return m_attr != 0 && m_attr->m_type == 0;
}

void Vehicle::closePanel(double ts)
{
	reconcilePanelPresentation(false);
	if (g_preserveExternalControlSubscription)
		return;
	KR_Event event;

    event.timeStamp   = ts;
	event.source	  = getObjectID();
	event.destination = g_hardware.getObjectID();
	event.label		  = CTRL_UNSUBSCRIBE;
	event.data.open(EDO_WRITE)
				.putObjectID(getObjectID())
			  .close();
	getContext()->sendEventNow(event);
}

void Vehicle::preserveExternalControlSubscription(bool preserve)
{
	g_preserveExternalControlSubscription = preserve;
}

KR_ObjectID Vehicle::nearestBoardableTaxi()
{
    KR_ObjectID nearest = KR_ObjectID::NUL();
    if (m_dead || m_isTakingTaxiNow || !taxiChangeEnabled()) return nearest;
    const CFVector3 origin = getPosition();
    ct_SubjectFindData nearby;
    g_arena.findFirstSubject(nearby, origin.x-40, origin.z-40, origin.x+40, origin.z+40);
    double bestDistance = 20.0;
    for (int i = 0; i < nearby.getCount(); ++i) {
        ITaxi *taxi = static_cast<ITaxi *>(context->queryInterface(nearby[i], ITaxiIID));
        if (!taxi) continue;
        const double distance = Abs(origin - taxi->taxiPos());
        if (distance < bestDistance && (!context->movement || context->movement->CanBoard(*this, nearby[i]))) {
            nearest = nearby[i];
            bestDistance = distance;
        }
    }
    return nearest;
}

void Vehicle::onChangeVehicle(double ts)
{

	if (m_dead)
		return;
	
	if (m_isTakingTaxiNow)
	{
		m_isTakingTaxiNow = 0;                                                  
		return;
    }
	
    switch( m_attr->m_type )
    {
    case 0: /*  Default */ 
		{
			KR_ObjectID nearest = nearestBoardableTaxi();

			/*
			* Такси поймали, Теперь нужно сесть
			*/
			if(  !nearest.isNUL()  )
			{
				
				m_vessel->Stop();
				
				ITaxi *ti = (ITaxi*)(context->queryInterface( nearest, ITaxiIID ));
				CFVector3 vect = ti->taxiPos() - g_vehicle->Pos();
				m_currentTaxiOurPos = - g_vehicle->Pos();
				double len = Abs(vect) - 1.0;
				
				if (len < 0)
				{
					KR_Event event;
					event.label       = EV_VEHICLE_SETTAXI;
					event.destination = getObjectID();
					event.source      = getObjectID();
					event.timeStamp   = ts;
					event.data.open(EDO_WRITE)
						.putObjectID(nearest)
						.close();			
					issueEvent(event);
					
					return;
				}
				
				
				double dt  = len / m_attr->m_taxiMoveSpeed;
				
				CFMatrix3x4	tdir = g_vehicle->GetDir();					
				
				CFVector3 dv = - tdir.Row(2);
				
				double angle1 = atan2(dv.x, dv.z);
				
				m_currentTaxiPos = ti->taxiPos();
				
				double angle2 = atan2(vect.x, vect.z);				
				
				m_takingTaxiFinalAngle   = angle1 - angle2;
				m_takingTaxiCurrentAngle = 0.0;
				
				m_isTakingTaxiNow = 1;
				m_lastEventTime   = Session::m_moment;
				m_taxiRotateSpeed = m_attr->m_taxiRotateSpeed;
				
				m_spX =   m_attr->m_taxiMoveSpeed * sin (angle2);
				m_spZ =   m_attr->m_taxiMoveSpeed * cos (angle2);
				m_spY =   - vect.y / dt; 
				
				
				KR_Event event;
				event.label       = EV_VEHICLE_SETTAXI;
				event.destination = getObjectID();
				event.source      = getObjectID();
				event.timeStamp   = ts + dt;
				event.data.open(EDO_WRITE)
					.putObjectID(nearest)
					.close();			
				issueEvent(event);
			}
		}
		break;
		
    case 1: 
		{
			
            if (context->movement && context->movement->Owns(getObjectID())) {
                auto* previous=m_attr;
                if (context->movement->Dismount(*this,ts)) PlayExitBriefing(*previous);
                break;
            }
			double dropTime;
			KR_ObjectID oID;				


			if(!checkCollision( 
				getPosition(),			  // начало движения
				CFVector3(0,-9.8,0),		  // напрвление со скоростью
				1,                        //g_walkAttr0.fRadius,      // радиус
				5000,                     // время для проверки
				g_vehicle->getObjectID(), // кого игнорировать
				dropTime,                 // время, через которое стукнемся
				oID))
			{
				ASSERT(0);
			}
		
			BOOL MakeOrphan = ! oID.isNUL();

			MakeOrphan |= (dropTime > 1);

			LeaveVehicle(ts, MakeOrphan );
		}       
		break;
		
    }
}


KR_ObjectID Vehicle::DropVehicle(double time,bool wreck)
{
    auto object=wreck ? g_arena.newObject("Orphan","Orphan.Object") : g_arena.newObject("Taxi","Taxi.Object");
    if (object.isNUL()) return object;
    KR_Event event;
    event.destination=object;
    event.label=EV_VEHICLE_DROP_TAXI;
    event.source=getObjectID();
    event.timeStamp=time;
    const auto position=getPosition();
    event.data.open(EDO_WRITE).putObjectID(m_attr->m_taxiID)
        .putDouble(position.x).putDouble(position.y).putDouble(position.z)
        .putDouble(m_damage).putInt(m_secBulletCnt).close();
    context->sendEventNow(event);
    return context->isExist(object) ? object : KR_ObjectID::NUL();
}

void Vehicle::PlayExitBriefing(AttributeVehicle &attribute)
{
    if (!attribute.m_outFlicName[0]) return;
    const bool previous=m_playedBrief;
    m_playedBrief=true;
    g_briefing.PlayBriefing(attribute.m_outFlicName);
    m_playedBrief=previous;
}

void Vehicle::LeaveVehicle(double ts, BOOL makeOrphan)
{
	
	if (m_dead)
		return;
	
	PlayExitBriefing(*m_attr);

	if (m_attr->m_type!=0 && context->movement && context->movement->Owns(getObjectID())) {
        const auto position=Pos();
        const auto heading=GetDir();
        if (context->movement->Eject(*this,ts)) return;
        // The destroyed cabin and every exit are inside solid geometry.
        // Run the ordinary death sequence at the last accepted pose.
        if (!SwitchToWalking(ts)) throw std::logic_error("missing original walking attribute");
        SetDir(heading);
        SetPos(position);
    }

    KR_Event event;
	CFMatrix3x4    tdir = g_vehicle->GetDir();     
	CFVector3      toDir(m_attr->m_outOfsX,0,m_attr->m_outOfsZ),				
	
        from = getPosition()+CFVector3(0,4,0);
	
	KR_ObjectID oID;	
	
	double clzTime;
	
	if(!checkCollision( 
		from,     // начало движения
		toDir,    // напрвление со скоростью
		1,                        //g_walkAttr0.fRadius,      // радиус
		1,                        // время для проверки
		g_vehicle->getObjectID(),            // кого игнорировать
		clzTime,                  // время, через которое стукнемся
		oID))                     // объект, о который стукнемся
		clzTime = 1;
	
	
	
	BOOL mustDie = (m_attr->m_type == 0);

	
	if (!mustDie)
	{
		
		if (DropVehicle(ts,makeOrphan!=FALSE).isNUL()) return;
		SetPos( from+toDir*clzTime );
	}
		else	// труп
	{
		

		
		if (context->movement) context->movement->Remove(getObjectID());
		m_dead  = true;
		m_isTakingTaxiNow = 1;
		m_currentTaxiOurPos = - g_vehicle->Pos();
		
		m_lastEventTime   = Session::m_moment;
                if (g_GameConsole.MessagesReady())
                     g_GameConsole.PrintUrgent("You're dead, loser!", 40, GameConsole::CENTER);

		// труп

		AttributeTaxi * taxiAttr = (AttributeTaxi *) __attrTaxiTable.searchAttribute(m_attr->m_taxiID);

		if (taxiAttr)
		 createCorpse(	g_vehicle->Pos(),
						ts,
						getObjectID(),
						taxiAttr->m_cacheCorpseTable, 
						taxiAttr->m_cacheCorpseAttr);

		SetPos( CFVector3(0,0,0));	// чтобы не стреляли по дохлякам
		m_currentTaxiOurPos.y -= 1.5;		// Начинаем взлетать вверх с 1.5 метров
	}
	
       /*
	* Садимся на умолчальную
	*/
	
	
	
	event.label       = KR_SET_ATTR;
	event.destination = getObjectID();
	event.source      = getObjectID();
	event.timeStamp   = ts;

	event.data.open(EDO_WRITE)
		.putObjectID(m_vehicleAttrDefaultID)
		.close();

		
	closePanel(ts);
	setAttr( event );
	openPanel(ts);
	
    SetDir(tdir);
}

bool Vehicle::forcePlayerDeath(double ts)
{
	if (m_dead || m_attr == 0 || m_attr->m_type != 0)
		return false;
	LeaveVehicle(ts, TRUE);
	return m_dead && m_isTakingTaxiNow != 0;
}

void  Vehicle::onSetTaxi( KR_Event & event)
{
	KR_ObjectID nearest;

	event.data.open(EDO_READ)
		.getObjectID(nearest)
	.close();
	if (!tryTakeTaxi(nearest, event.timeStamp, true))
		m_isTakingTaxiNow = 0;
}

bool Vehicle::tryTakeTaxi(const KR_ObjectID &nearest, double timeStamp,
                          bool updatePanel)
{
	KR_ObjectID nearestCopy = nearest;
	if (context == 0 || nearestCopy.isNUL() || !context->isExist(nearest))
		return false;

	ITaxi *ti = (ITaxi*)(context->queryInterface(nearest, ITaxiIID));
	IDynamicObject *ido =
		(IDynamicObject*)(context->queryInterface(nearest, IDynamicObjectIID));
	IUnit *unit = (IUnit*)(context->queryInterface(nearest, IUnitIID));
	if (ti == 0 || ido == 0 || unit == 0)
	{
		const char *name = context->searchObject(nearest);
		echo("Vehicle::onSetTaxi: bad taxi object %s",
			 name == 0 ? "<unknown>" : name);
		return false;
	}

	KR_ObjectID nextAttribute = ti->getAttributeForVehicle();
	if (nextAttribute.isNUL() ||
		__attrVehicleTable.searchAttribute(nextAttribute) == 0)
		return false;

    auto *movement=context->movement;
    if (movement && !movement->CanBoard(*this,nearest)) return false;
	const KR_ObjectID previousAttribute = m_vehicleAttrID;
	if (updatePanel)
		closePanel(timeStamp);
	m_vehicleAttrID = nextAttribute;
	if (!setVehicleAttr())
	{
		m_vehicleAttrID = previousAttribute;
		setVehicleAttr();
		if (updatePanel)
			openPanel(timeStamp);
		return false;
	}
	if (updatePanel)
		openPanel(timeStamp);

	m_secBulletCnt = ti->taxiGetBulletCnt();
    if (movement) m_player.getDamage()=m_damage;
    m_damage = unit->getDamage();
    if (movement) {
        movement->Board(*this,nearest);
        context->removeObject(nearest);
        m_isTakingTaxiNow=0;
        return !context->isExist(nearest);
    }
	CFMatrix3x4 direction;
	direction.LoadTransposed(ido->GetDir());
	SetDir(direction);
	CFVector3 vehicleUp = direction.Row(1);
	const double vehicleUpLength = Abs(vehicleUp);
	if (!std::isfinite(vehicleUpLength) || vehicleUpLength <= 1e-10)
		vehicleUp = CFVector3(0, 1, 0);
	else
		vehicleUp = Normal(vehicleUp);
	// The Win32 collision sweep treats exact tangency as an immediate static
	// bump.  Preserve the retail bornY contract but release the new vessel by
	// a sub-pixel world clearance along the supporting normal.
	const bool airborneVessel =
		strcmp(m_attr->m_dynamic, "Dragon") == 0 ||
		strcmp(m_attr->m_dynamic, "Emveshka") == 0 ||
		strcmp(m_attr->m_dynamic, "Emveshka1") == 0;
	const double surfaceReleaseClearance = airborneVessel ? 1.0 : 0.05;
	SetPos(ti->taxiPos() +
		vehicleUp * (m_attr->m_bornY + surfaceReleaseClearance));

	context->removeObject(nearest);
	m_isTakingTaxiNow = 0;
	return !context->isExist(nearest) && m_vehicleAttrID == nextAttribute;
}

static int Shoot(
                   const CFVector3    &position,
                   const CFVector3    &dir,
                   ct_ClassTableID     bulletTable,
                   int                 attrIndex,
                   KR_ObjectID         fromID,
                   SimulationContext  *context,
                   double              timeStamp
                 )
{
    KR_Event event;

    event.label       = b_EV_START;
    event.source      = fromID;
    event.destination = g_arena.newObject( bulletTable , "B" );

    if(  event.destination.isNUL() )
         return 0;

    event.data.open(EDO_WRITE)
                        .descend( VECTOR3D_F, 0 )
                          .putDouble(position.x)
                          .putDouble(position.y)
                          .putDouble(position.z)
                        .ascend()
                        .descend( VECTOR3D_F, 0 )
                          .putDouble(dir.x)
                          .putDouble(dir.y)
                          .putDouble(dir.z)
                        .ascend()
                        .putInt(attrIndex)
                        .putObjectID(fromID)
                   .close();
    event.timeStamp = timeStamp;
    context->sendEventNow( event );
    return 1;
}

void  Vehicle::onFireSec( double timeStamp)
{
    if(  m_attr->m_type==0  ) return;

    IDynamicObject *dobj=this;

    CFMatrix3x4 m;
    dobj->getMatrix(m);
//----------------------------
 
    if( Shoot(
                   getPosition()+m*CFVector3(0,-0.7,0),//+m*m_attr->m_cannonOffset,
                   -m.Column(2),
                   m_attr->m_bulletTable,
                   m_attr->m_bulletSecAttrIndex,
                   getObjectID(),
                   context,
                   timeStamp
                 )
      )
     {
         if(  m_secBulletCnt>0  )
              m_secBulletCnt--;

         /*if (m_lpCannonCE)
             m_lpCannonCE->ControlMedia(RSX_PLAY, 1, 0);*/
     }
}

void  Vehicle::onFire( double timeStamp )
{
    if(  m_attr->m_type==0  ) return;

    IDynamicObject *dobj=this;

    CFMatrix3x4 m;
    dobj->getMatrix(m);
//----------------------------
 
    if( Shoot(
                   getPosition()+m*CFVector3(0,-0.7,0),//+m*m_attr->m_cannonOffset,
                   -m.Column(2),
                   m_attr->m_bulletTable,
                   m_attr->m_bulletAttrIndex,
                   getObjectID(),
                   context,
                   timeStamp
                 )
      )
    {
         /*if (m_lpCannonCE)
             m_lpCannonCE->ControlMedia(RSX_PLAY, 1, 0);*/
    }
}

double Vehicle::desireShoot()
{
    return 1.0;
}

void  Vehicle::Restart()
{ 
  m_vessel->Restart(); 
  updateSound(Session::m_moment); 
}

extern int g_godMode;

void   Vehicle::setDamage( double d, const CFVector3 &/*pos*/, double ts, KR_ObjectID source )
{
   if (g_godMode || m_dead)
	return;

   if(  ts-m_lastLeaveTime < g_levelAttr.m_666Time  )
        return;


   const double previousHealth=m_damage;
   m_damage -= d;
   if (d>0) lastDamageHit={source,ts,previousHealth,m_damage};
   echo( "damage=%lg", m_damage);
   if(  m_damage <= 0  )
   {
        m_lastLeaveTime = ts;
        LeaveVehicle(ts, TRUE);	// always make the orphan
        m_lastLeaveTime = ts;
   }

}

void Vehicle::setCommander(KR_ObjectID)
{
   echo("Vehicle::setCommander don't support");
}

void Vehicle::carrierLoadMatrix  (CFMatrix3x4 &m)
{
    getMatrix( m );
    m.TranslateR(CFVector3(0,10,0));
}



bool	Vehicle::dump(PIN_SaveFile & sf)
{
		if (!ct_Subject::dump(sf) ||
			!ICarrier::dump(sf)   ||
			!sf.WriteData( (char *) & m_vehicleAttrID, sizeof(VehicleData)  ) ||
			!m_player.dump(sf))
			return false;

		void const * zavShit = m_vessel->SaveGame();
		DWORD size = *(DWORD *) zavShit;

		if (	!sf.WriteData( (char *) zavShit, size))	
			return false;

		return true;
}

bool	Vehicle::load(PIN_SaveFile & sf)
{
		echo ("Vehicle - load");

		if (!ct_Subject::load(sf) ||
			!ICarrier::load(sf)   ||
			!sf.GetData( (char *) & m_vehicleAttrID, sizeof(VehicleData)  ) ||
			!m_player.load(sf))
			return false;

		m_zavSavePoint = (DWORD *) sf.GetCurrentData() + 1;
		
		sf.Shift( (*(DWORD *) m_zavSavePoint) + sizeof(int));

		return true;
}


void Vehicle::loadNotify()
{
        lastDamageHit={};
	ct_Subject::loadNotify();
	ICarrier::loadNotify();
	m_player.loadNotify();
	
	m_attr   = 0;
    m_vessel = 0;
        
    RTCHECK(!m_vehicleAttrDefaultID.isNUL(),"Unknown object 'Vehicle.Attr.default'");
	RTCHECK(!m_vehicleAttrDeadID.isNUL(),"Unknown object 'Vehicle.Attr.dead'");

	InitSound();
	setVehicleAttr();
        m_vessel->LoadGame(m_zavSavePoint);
}


#ifndef RR2NW_VEHICLE_STATE_EXTERNAL
#include "VehicleStateIO.inl"
#endif


void Vehicle::InitSound()
{
	// Direct Listener Initialization
	
	if (!lpRSX2)
		return;        // RSX is not initialized
	
	
	HRESULT hr = CoCreateInstance(
		CLSID_RSXDIRECTLISTENER,                // GUID for direct listener object
		NULL,                                                   // the rest of the params are the same
		CLSCTX_INPROC_SERVER,           // as before
		IID_IRSXDirectListener,
		(void ** ) &m_lpDL);
	
	
	if ( FAILED(hr) || !m_lpDL)
	{
		m_lpDL = NULL;
		return;
	}                       
	
	RSXDIRECTLISTENERDESC rsxDL;            // listener description
	ZeroMemory(&rsxDL, sizeof(RSXDIRECTLISTENERDESC));
	
	// fill up the directlistener settings for the initialize call
	rsxDL.cbSize = sizeof(RSXDIRECTLISTENERDESC);
	if (snd_useDS)
		rsxDL.hMainWnd = _gr_hWnd;
	else
		rsxDL.hMainWnd = 0;
	
	
	rsxDL.dwUser = 0;
	rsxDL.lpwf = NULL;
	
	hr = m_lpDL->Initialize(&rsxDL, lpRSX2Unk);
	
	if ( FAILED(hr))
	{
		m_lpDL->Release();
		m_lpDL = NULL;
		return;
	}
	
}



/* End of file C:\NW\ARENA\OBASE\Vehicle\Vehicle.cpp */
