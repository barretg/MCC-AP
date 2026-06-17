#pragma once

#include "../pipe_client.h"
#include <windows.h>

namespace haloap {

    // Scans CreateGameEngine in hModule for the MOV [rip+disp], reg64 that stores
    // the engine pointer. Returns the global's address, or nullptr if not found.
    void** FindEngineGlobal(HMODULE hModule);

    // Hooks vtable slot 9 (level-load producer) on the engine from hModule.
    // Logs every level path and caches the mission short code.
    bool InstallShellLevelLoadHook(HMODULE hModule, const char* dllName, PipeClient* pipe);
    void UninstallShellLevelLoadHook();

    // Returns the engine object pointer from the currently hooked module's global.
    void* GetEngineObject();

    // Returns the mission short code from the last SHELL_LEVEL_LOAD call
    // or the last SetCurrentMissionCode call.
    const char* GetCurrentMissionCode();

    // Explicitly set the mission code (used by mission-select hook for games
    // where vtable[9] does not fire during level loading).
    void SetCurrentMissionCode(const char* code);
}
