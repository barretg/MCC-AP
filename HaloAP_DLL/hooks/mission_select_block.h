#pragma once

#include "../pipe_client.h"
#include <functional>

namespace haloap {
    using LockCheckFn = std::function<bool(const char* missionId)>;

    void InitGameModeButtonCollapse();
    bool InstallMissionSelectBlockHook(PipeClient* pipe, LockCheckFn lockCheck = nullptr);
    void UninstallMissionSelectBlockHook();
    void SetMissionLockCheck(LockCheckFn lockCheck);

    // Returns the AP game base for the game the user last navigated to.
    // 100000=CE, 200000=H2A, 300000=H3, 400000=ODST, 500000=Reach, 600000=H4, 0=unknown.
    int GetCurrentGameBase();
}