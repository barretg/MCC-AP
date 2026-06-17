#pragma once

#include "../pipe_client.h"
#include <atomic>
#include <windows.h>

namespace haloap {

    // Hooks vtable slot 3 (shell command producer) on the engine from hModule.
    // For halo1.dll: respects g_quitAfterComplete set by the game_won hook.
    // For other game DLLs: logs all command types so the mission-complete type
    // can be discovered empirically by completing a mission.
    bool InstallShellCommandHook(HMODULE hModule, const char* dllName, PipeClient* pipe);
    void UninstallShellCommandHook();

    // Set by the game_won hook (CE only) to signal that the next shell command
    // should be replaced with a quit-to-menu sequence.
    extern std::atomic<bool> g_quitAfterComplete;

    // Call when a new level loads to reset the cleanup-command guard.
    void ResetMissionCompleteGuard();
}
