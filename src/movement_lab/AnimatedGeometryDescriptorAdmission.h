#pragma once

class CViewScene;
class CViewObjectRef;

// These helpers only read live geometry. The parity helper is called after a
// disposable admission runner has already invoked the rendering callback.
void InspectAnimatedGeometryDescriptors(CViewScene& scene);
void VerifyLegacyRenderedMechanismPose(CViewObjectRef& reference,
                                       double authoredTime);
