#pragma once

class ISkin;
class Skin;
class CViewObjectRef;

// Per actor presentation history. The retail skin and its shared modifiers
// never own the physical angles of an individual vehicle.
struct SkinAxleAnimation {
    Skin *source = nullptr;
    double previous[2] = {}, current[2] = {}; // Front, rear in model +X.
    double previousWeight = 0;

    void Publish(Skin &skin, CViewObjectRef &reference, double front, double rear);
    void Release(CViewObjectRef &reference);
};

// Accept only separate front/rear baseline restores followed by rotation
// around the expected model-local axles.
Skin *SkinWithDriveAxles(ISkin *source, double frontY, double frontZ, double rearY, double rearZ);
bool SkinMatchesDriveAxles(ISkin *source, Skin *validated);
