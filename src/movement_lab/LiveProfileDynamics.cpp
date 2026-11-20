#include "LiveProfileDetails.h"
#include <iomanip>
#include <iostream>

#define LAST_H__VIEW
#include "game.h"
#include "scene.h"
#include "h/vehicle.h"
#include "h/phisics.h"
#include "obase/vehicle/vh_vessel.h"
#include "obase/vehicle/vs_zav.h"

extern SEmvAttrs g_emvAttr0, g_emvAttr1, g_emvAttrDragon;
extern SWheelsAttrs g_walkAttr0, g_tankAttr1, g_tankAttr2, g_tankAttr3, g_tankAttr4, g_tankAttr5;

void PrintVehicleDynamics() {
  // Effective values after the legacy reader supplies defaults. Configured
  // profiles are not necessarily referenced by a vehicle in this Level.
  struct Wheels { const char* name; const SWheelsAttrs* value; };
  for (const auto row : {Wheels{"TankGenn0",&g_walkAttr0},Wheels{"TankGenn1",&g_tankAttr1},
      Wheels{"TankGenn2",&g_tankAttr2},Wheels{"TankGenn3",&g_tankAttr3},
      Wheels{"TankGenn4",&g_tankAttr4},Wheels{"TankGenn5",&g_tankAttr5}}) {
    const auto& p=*row.value;
    std::cout << "vessel-profile\tdynamic=" << std::quoted(row.name) << "\tkernel=wheels"
              << "\tmass=" << p.fMass << "\tradius=" << p.fRadius << "\tgravity=" << p.g
              << "\tspeed=" << p.fMaxSpeed << "\treverse_speed=" << p.fMaxBackSpeed
              << "\tacceleration_time=" << p.fMaxSpeedTime << "\tstop_time=" << p.fStopTime
              << "\tturn_degrees_per_second=" << p.fMaxTurnSpeed << "\tturn_time=" << p.fMaxTurnSpeedTime
              << "\tturn_stop_time=" << p.fTurnStopTime << "\tstrafe=" << p.bAllowStrafe
              << "\tstrafe_speed=" << p.fMaxStrafeSpeed << "\tclimb_degrees=" << p.fMaxClimbAngle
              << "\tslide_degrees=" << p.fMinSlideAngle << "\tstep_up=" << p.fStepUp
              << "\tsuspension_neutral=" << p.fNormalRessoreWay << "\tsuspension_max=" << p.fMaxRessoreWay
              << "\tfollow_inclination=" << p.bFollowInclination << "\tswimming=" << p.bSwimming
              << "\tswim_speed=" << p.fSwimmingSpeed << "\tjump=" << p.bJump
              << "\tjump_height=" << p.fMaxJumpHeight << '\n';
  }
  struct Air { const char* name; const SEmvAttrs* value; };
  for (const auto row : {Air{"Emveshka",&g_emvAttr0},Air{"Emveshka1",&g_emvAttr1},Air{"Dragon",&g_emvAttrDragon}}) {
    const auto& p=*row.value;
    std::cout << "vessel-profile\tdynamic=" << std::quoted(row.name) << "\tkernel=air"
              << "\tmass=" << p.fMass << "\tradius=" << p.fRadius << "\tgravity=" << p.g
              << "\tspeed=" << p.fMaxSpeed << "\treverse_speed=" << p.fMaxBackSpeed
              << "\tacceleration_time=" << p.fMaxSpeedTime << "\tturn_degrees_per_second=" << p.fMaxTurnSpeed
              << "\tturn_time=" << p.fMaxTurnSpeedTime << "\tturn_stop_time=" << p.fMaxTurnStopTime
              << "\thorizontal_strafe_speed=" << p.fHorzStrafeSpeed << "\tvertical_strafe_speed=" << p.fVertStrafeSpeed
              << "\tminimum_flying_speed=" << p.fMinFlyingSpeed << "\theight_limit=" << p.fMaxPossibleHeight
              << "\tgravity_mode=" << (p.eGravityMode==VAE_EMV_GM_PLANE ? "plane" : "hover") << '\n';
  }
}
