#pragma once

class ISkin;
class Skin;
class CViewObjectRef;

struct SkinGunAngle {
    int slot = -1;
    double yaw = 0;
};

struct SkinGunMount {
    Skin *skin = nullptr;
    int slot = -1;
    double pivotX = 0, pivotY = 0, pivotZ = 0;
};

SkinGunMount FindSkinGunMount(ISkin *source);

// Per actor presentation history. The retail skin and its shared modifiers
// never own the physical angles of an individual vehicle.
struct SkinVehicleAnimation {
    Skin *source = nullptr;
    double previous[2] = {}, current[2] = {}; // Front, rear in model +X.
    double previousWeight = 0;

    bool driveAxles = false;
    SkinGunAngle gun{};
    double previousGunYaw = 0;

    void PublishGun(const SkinGunMount &mount, CViewObjectRef &reference, double previousYaw, double yaw);
    void Publish(Skin &skin, CViewObjectRef &reference, double front, double rear);
    void Release(CViewObjectRef &reference);
};

// Accept only separate front/rear baseline restores followed by rotation
// around the expected model-local axles.
Skin *SkinWithDriveAxles(ISkin *source, double frontY, double frontZ, double rearY, double rearZ);
bool SkinMatchesSource(ISkin *source, Skin *validated);
