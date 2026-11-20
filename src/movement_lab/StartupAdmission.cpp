#include <cstdio>
#include <iostream>
#include <map>
#include <stdexcept>
#include <string>

#define LAST_H__SCENE
#include "game.h"
#include "h/super.h"
#include "kernel/h/context.h"
#include "kernel/h/session.h"
#include "suavik.h"
#include "GameEntryRuntimeState.h"
#include "RecoveredArenaSeanceRuntime.h"
#include "RecoveredGameServicesRuntime.h"
#include "RecoveredModRuntime.h"
#include "RecoveredStaticMechanismRuntime.h"
#include "ZavShutdownState.h"

namespace {
void Require(bool value,const char* message) { if (!value) throw std::runtime_error(message); }
using Roster=std::map<int,std::string>;
bool Collect(KR_ObjectID object,void* data) {
  auto& roster=*static_cast<Roster*>(data);
  const char* name=g_super.m_context->searchObject(object);
  Require(name!=nullptr,"unnamed roster object");
  Require(roster.emplace(object.id,name).second,"duplicate roster identity");
  return true;
}
Roster Units() {
  Roster roster;
  for (const char* name : {"Taxi","People","Tank","Vehicle"}) {
    const auto table=g_arena.searchSeanceClassTable(name);
    if (table!=ct_NULLID) g_arena.userFind(table,Collect,&roster);
  }
  return roster;
}
void NoStartupProbes() {
  Require(!RecoveredGameServices_StartupDiagnosticsEnabled(),"production enabled startup diagnostics");
  Require(!RecoveredGameServices_VehicleMovementReady() && !RecoveredGameServices_VehicleDeathCameraReady() &&
      !RecoveredGameServices_VehicleControlReplayReady() && !RecoveredGameServices_TaxiVehicleTransitionReady(),
      "vehicle startup diagnostics ran in production");
  Require(!RecoveredArenaSeance_ActiveWorldPersistenceReady() && !RecoveredArenaSeance_BulletActiveWorldReady() &&
      !RecoveredArenaSeance_ExplosionActiveWorldReady() && !RecoveredArenaSeance_SparkActiveWorldReady() &&
      !RecoveredArenaSeance_SmokeActiveWorldReady() && !RecoveredArenaSeance_CorpseActiveWorldReady() &&
      !RecoveredArenaSeance_MissionTankLifecycleReady(),"destructive world probe ran in production");
  Require(RecoveredArenaSeance_VehicleActiveWorldReconstructedIDs()==0 &&
      RecoveredArenaSeance_VehicleActiveWorldRollbacks()==0 &&
      RecoveredArenaSeance_PeopleProbeRollbacks()==0 && RecoveredArenaSeance_TankProbeRollbacks()==0,
      "startup reconstructed live units");
  Require(g_super.m_context->searchObject("Taxi.VehicleTransition.Rollback").isNUL(),
      "startup replaced an authored Taxi with a probe object");
  const auto* mechanisms=RecoveredStaticMechanism_State();
  Require(mechanisms && mechanisms->initialized && !mechanisms->diagnosticsRan &&
      mechanisms->sampledPoses==0 && mechanisms->restoredModifiers==0,
      "startup sampled future mechanism animation");
}
}
int main(int argc,char** argv) {
  if (argc!=2) { std::fputs("expected retail Level directory\n",stderr); return 1; }
  struct Lifetime { ~Lifetime() { ZAV_Deinit(); RecoveredModRuntime_Release(); } } lifetime;
  try {
    RecoveredGameServices_UseRuntime();
    Require(ZAV_InitGraph(nullptr) && ZAV_InitLevel(argv[1]),"Level initialization failed");
    PIN_InitEverything(); SUA_InitEverything();
    Require(RecoveredGameServices_SessionReady() && g_super.m_context,"session initialization failed");
    NoStartupProbes();
    Require(g_super.m_context->searchObject("Vehicle.Default").id==RecoveredArenaSeance_BootstrapVehicleID(),
        "production replaced the bootstrap vehicle identity");
    const auto roster=Units();
    Require(!roster.empty(),"startup lost unit roster");
    const double moment=Session::m_moment,viewTime=Session::m_viewTime;
    ZAV_BeginLoop();
    Require(RecoveredGameServices_IsReady(),"production service readiness incorrectly depends on a probe");
    bool refused=false;
    try { RecoveredGameServices_UseRuntime(true); }
    catch (const std::logic_error&) { refused=true; }
    Require(refused && !RecoveredGameServices_StartupDiagnosticsEnabled(),"live session enabled destructive diagnostics");
    Require(Units()==roster && Session::m_moment==moment && Session::m_viewTime==viewTime,
        "begin loop changed authored identities or simulation time");
    for (unsigned tick=1; tick<=40; ++tick)
      Require(RecoveredGameServices_RunFrameAt(viewTime+tick*0.025),"production startup frame failed");
    NoStartupProbes();
    std::cout << "startup PASS diagnostics=off initial_units=" << roster.size()
              << " begin_loop_identity=exact ticks=40 level=" << argv[1] << '\n';
    return 0;
  } catch (const std::exception& error) {
    std::cerr << "startup FAIL " << error.what() << " issues=" << RecoveredGameServices_Issues()
              << " arena=" << RecoveredArenaSeance_LastError() << '\n';
    return 1;
  }
}
