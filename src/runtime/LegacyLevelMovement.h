#pragma once
#include "kernel/h/ArenaMovement.h"
#include <memory>

class CViewScene;
class SimulationContext;

// Created after seance/Vehicle initialization, before the first simulation
// tick. Destroy before clearing the Arena or releasing the drawable scene.
class LegacyLevelMovement final : public ArenaMovement {
public:
    LegacyLevelMovement(CViewScene& scene,SimulationContext& context,const char* level,double initialTime);
    ~LegacyLevelMovement() override;
    void Tick(double time);
    bool Owns(const KR_ObjectID &object) const override;
    void Show(People &actor) override;
    void Place(Taxi &actor) override;
    void Remove(const KR_ObjectID &object) override;
    void StartRoute(People &actor) override;
    void StopRoute(People &actor) override;
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
