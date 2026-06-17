#include "shell_command.h"
#include "shell_level_load.h"
#include "../minhook/MinHook.h"
#include "shared/common.h"
#include "../pipe_client.h"
#include <cstdio>
#include <cstring>
#include <psapi.h>

#pragma comment(lib, "psapi.lib")

namespace haloap {

    std::atomic<bool> g_quitAfterComplete{false};

    namespace {
        typedef void (*ShellCommandFn)(void* engineObj, int msgType, void* context);
        ShellCommandFn g_original = nullptr;
        void* g_hookTarget = nullptr;
        PipeClient* g_pipe = nullptr;
        bool g_isCE = false;
        char g_activeDll[32] = {};

        void DoQuitSequence(void* engineObj) {
            printf("[hook] SHELL_CMD: sending quit-to-menu sequence\n");
            if (g_original) {
                g_original(engineObj, 0x0, nullptr);  // pause
                g_original(engineObj, 0xD, nullptr);  // teardown
                g_original(engineObj, 0x1, nullptr);  // resume
            }
        }

        void DetourShellCommand(void* engineObj, int msgType, void* context) {
            if (g_isCE) {
                printf("[hook] SHELL_CMD: type=0x%x\n", msgType);

                if (g_quitAfterComplete.load()) {
                    g_quitAfterComplete.store(false);
                    DoQuitSequence(engineObj);
                    return;
                }

                if (g_original) g_original(engineObj, msgType, context);
                return;
            }

            // Non-CE: log every type so we can identify the mission-complete command.
            // Once the type is known per game it can be added to the detection below.
            printf("[hook] SHELL_CMD [%s]: type=0x%x\n", g_activeDll, msgType);

            // TODO: add per-game mission-complete type detection here, e.g.:
            // if (msgType == 0x??) {
            //     const char* code = GetCurrentMissionCode();
            //     if (g_pipe && g_pipe->IsConnected() && code)
            //         g_pipe->SendAsync(std::string("MISSION_COMPLETE: ") + code);
            //     DoQuitSequence(engineObj);
            //     return;
            // }

            if (g_original) g_original(engineObj, msgType, context);
        }
    }

    bool InstallShellCommandHook(HMODULE hModule, const char* dllName, PipeClient* pipe) {
        g_pipe  = pipe;
        g_isCE  = (strcmp(dllName, "halo1.dll") == 0);
        strncpy_s(g_activeDll, sizeof(g_activeDll), dllName, _TRUNCATE);

        auto createEngine = (uint8_t*)GetProcAddress(hModule, "CreateGameEngine");
        if (!createEngine) {
            printf("[hook] (shell_cmd) CreateGameEngine not found in %s\n", dllName);
            return false;
        }

        // Find the engine global using the same MOV [rip+disp] scan as shell_level_load.
        void** engineGlobal = nullptr;
        for (int i = 0; i < 1024; i++) {
            if (createEngine[i]     == 0x48 &&
                createEngine[i + 1] == 0x89 &&
                (createEngine[i + 2] & 0x07) == 0x05 &&
                (createEngine[i + 2] & 0xC0) == 0x00) {
                int32_t disp = *(int32_t*)(&createEngine[i + 3]);
                uint8_t* nextInstr = &createEngine[i + 7];
                engineGlobal = (void**)(nextInstr + disp);
            }
        }
        if (!engineGlobal) {
            printf("[hook] (shell_cmd) engine global not found in %s\n", dllName);
            return false;
        }

        void* engineObj = *engineGlobal;
        if (!engineObj) {
            printf("[hook] (shell_cmd) engine object not created yet\n");
            return false;
        }

        void** vtable = *(void***)engineObj;
        void*  slot3  = vtable[3];
        printf("[hook] (shell_cmd) vtable[3] (shell command) at %p\n", slot3);

        MODULEINFO modInfo;
        if (GetModuleInformation(GetCurrentProcess(), hModule, &modInfo, sizeof(modInfo))) {
            size_t funcAddr = (size_t)slot3;
            size_t modBase  = (size_t)hModule;
            if (funcAddr < modBase || funcAddr >= modBase + modInfo.SizeOfImage) {
                printf("[hook] (shell_cmd) vtable[3] outside %s! Aborting.\n", dllName);
                return false;
            }
        }

        g_hookTarget = slot3;
        MH_STATUS status = MH_CreateHook(slot3, (void*)DetourShellCommand, (void**)&g_original);
        if (status != MH_OK) {
            printf("[hook] (shell_cmd) MH_CreateHook failed: %d\n", status);
            return false;
        }
        status = MH_EnableHook(slot3);
        if (status != MH_OK) {
            printf("[hook] (shell_cmd) MH_EnableHook failed: %d\n", status);
            return false;
        }

        printf("[hook] (shell_cmd) installed on %s.\n", dllName);
        return true;
    }

    void UninstallShellCommandHook() {
        if (g_hookTarget) {
            MH_DisableHook(g_hookTarget);
            MH_RemoveHook(g_hookTarget);
            g_hookTarget = nullptr;
        }
        g_original = nullptr;
        g_pipe     = nullptr;
        g_isCE     = false;
        g_activeDll[0] = '\0';
    }

}  // namespace haloap
