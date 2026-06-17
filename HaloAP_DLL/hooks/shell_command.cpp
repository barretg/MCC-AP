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
        // Capture all 4 register args (rcx, rdx, r8, r9) so printf calls in the
        // detour don't corrupt r9 before we forward to the original function.
        typedef void (*ShellCommandFn)(void* engineObj, int msgType, void* c, void* d);
        ShellCommandFn g_original = nullptr;
        void* g_hookTarget = nullptr;
        PipeClient* g_pipe = nullptr;
        bool g_isCE = false;
        char g_activeDll[32] = {};
        bool g_seenCleanupCmd = false;  // true if type=0x17 fired since last level load

        // SEH cannot be mixed with C++ unwinding in one function body (C2712).
        // This helper has no local C++ objects so __try is legal here.
        void TryLogDParam(void* d) {
            __try {
                MEMORY_BASIC_INFORMATION mbi;
                if (VirtualQuery(d, &mbi, sizeof(mbi)) &&
                    mbi.State == MEM_COMMIT &&
                    !(mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
                    const char*    dc = (const char*)d;
                    const wchar_t* dw = (const wchar_t*)d;
                    if (dc[0] >= 0x20 && dc[0] < 0x7F)
                        printf("[hook]   0x0 d(char*): '%.128s'\n", dc);
                    else if (dw[0] >= 0x20 && dw[0] < 0x7FFF)
                        printf("[hook]   0x0 d(wchar*): '%.64ls'\n", dw);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {}
        }

        void DoQuitSequence(void* engineObj) {
            printf("[hook] SHELL_CMD: sending quit-to-menu sequence\n");
            if (!g_original) return;
            if (g_isCE) {
                g_original(engineObj, 0x0, nullptr, nullptr);
                g_original(engineObj, 0xD, nullptr, nullptr);
                g_original(engineObj, 0x1, nullptr, nullptr);
            } else {
                // For Reach the completion sequence has already sent 0x0 before 0x5.
                // Sending 0x1 (resume) after teardown causes the engine to resume into
                // the queued next mission instead of returning to the main menu.
                // Send only teardown and let the engine settle on its own.
                g_original(engineObj, 0x0, nullptr, nullptr);
                g_original(engineObj, 0xD, nullptr, nullptr);
            }
        }

        void DetourShellCommand(void* engineObj, int msgType, void* c, void* d) {
            if (g_isCE) {
                printf("[hook] SHELL_CMD: type=0x%x\n", msgType);

                if (g_quitAfterComplete.load()) {
                    g_quitAfterComplete.store(false);
                    DoQuitSequence(engineObj);
                    return;
                }

                if (g_original) g_original(engineObj, msgType, c, d);
                return;
            }

            // Non-CE: g_quitAfterComplete is set when a game-specific mission-complete
            // command fires. The next shell command triggers the quit-to-menu sequence.
            if (g_quitAfterComplete.load()) {
                g_quitAfterComplete.store(false);
                DoQuitSequence(engineObj);
                return;
            }

            printf("[hook] SHELL_CMD [%s]: type=0x%x c=%p d=%p\n",
                   g_activeDll, msgType, c, d);

            // Log the d parameter of 0x0 commands as a string to help discover the
            // level path: 0x0 consistently carries a non-null d in Reach.
            if (msgType == 0x0 && d) {
                TryLogDParam(d);
            }

            // type=0x17 fires in a batch when the game cleans up mission state
            // for a non-completion transition (settings reset, abort, etc.).
            // Track it so we can ignore the 0x5 that follows in those cases.
            if (msgType == 0x17) {
                g_seenCleanupCmd = true;
            }

            // Reach mission-complete: type=0x5.
            //
            // 0x5 fires in exactly two contexts:
            //   (a) Genuine completion: the player beat the mission.
            //       g_seenCleanupCmd is false -- send MISSION_COMPLETE, quit to menu.
            //   (b) Non-completion abort (settings reset, chapter skip, etc.):
            //       preceded by a 0x17 batch, so g_seenCleanupCmd is true -- suppress.
            //
            // There is NO load-time 0x5. The engine fires 0x0, 0x1, 0x1 when loading
            // a mission but does NOT fire 0x5 until mission completion.
            if (strcmp(g_activeDll, "haloreach.dll") == 0 && msgType == 0x5) {
                if (g_seenCleanupCmd) {
                    printf("[hook] reach 0x5 suppressed (cleanup cmd seen)\n");
                    g_seenCleanupCmd = false;
                    // fall through to g_original so the abort sequence completes
                } else {
                    const char* code = haloap::GetCurrentMissionCode();
                    if (code && g_pipe) {
                        printf("[hook] MISSION_COMPLETE (reach): %s\n", code);
                        g_pipe->SendAsync(std::string("MISSION_COMPLETE: ") + code);
                    } else {
                        printf("[hook] reach 0x5 (completion) but no mission code captured!\n");
                    }
                    // Intercept 0x5 and quit to menu instead of forwarding.
                    // Not forwarding prevents the engine from committing to the next
                    // mission load at this point in the state machine.
                    DoQuitSequence(engineObj);
                    return;
                }
            }

            if (g_original) g_original(engineObj, msgType, c, d);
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

        void** engineGlobal = FindEngineGlobal(hModule);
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
        if (status == MH_ERROR_ALREADY_CREATED) {
            // MinHook's code patch persists while the DLL stays loaded.
            // g_original is still valid from the previous install.
            printf("[hook] (shell_cmd) hook persists on %s -- resetting per-mission state.\n", dllName);
            g_seenCleanupCmd = false;
            return true;
        }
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

    void ResetMissionCompleteGuard() {
        g_seenCleanupCmd = false;
    }

    void UninstallShellCommandHook() {
        if (g_hookTarget) {
            MH_DisableHook(g_hookTarget);
            MH_RemoveHook(g_hookTarget);
            g_hookTarget = nullptr;
        }
        g_original       = nullptr;
        g_pipe           = nullptr;
        g_isCE           = false;
        g_seenCleanupCmd = false;
        g_activeDll[0]   = '\0';
    }

}  // namespace haloap
