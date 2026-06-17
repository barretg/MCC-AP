#include "shell_level_load.h"
#include "../minhook/MinHook.h"
#include "shared/common.h"
#include <cstdio>
#include <cstring>
#include <psapi.h>

#pragma comment(lib, "psapi.lib")

namespace haloap {

    namespace {
        typedef void (*ShellLevelLoadFn)(void* engineObj, const char* levelPath);
        ShellLevelLoadFn g_original = nullptr;
        void* g_hookTarget = nullptr;
        PipeClient* g_pipe = nullptr;
        void** g_engineGlobal = nullptr;
        char g_currentMissionCode[64] = {};

        static bool IsReadable(const void* p, size_t bytes = 8) {
            if (!p) return false;
            MEMORY_BASIC_INFORMATION mbi;
            if (!VirtualQuery(p, &mbi, sizeof(mbi))) return false;
            if (mbi.State != MEM_COMMIT) return false;
            if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
            return (size_t)p + bytes <= (size_t)mbi.BaseAddress + mbi.RegionSize;
        }

        void DetourShellLevelLoad(void* engineObj, const char* levelPath) {
            printf("[hook] SHELL_LEVEL_LOAD fired: engineObj=%p levelPath=%p\n",
                   engineObj, (void*)levelPath);

            // Guard all argument reads -- we don't yet know the true signature.
            __try {
                if (IsReadable(levelPath, 1)) {
                    printf("[hook]   levelPath = '%s'\n", levelPath);
                } else {
                    printf("[hook]   levelPath NOT READABLE (rdx as ptr: %p)\n", (void*)levelPath);
                }

                if (IsReadable(engineObj)) {
                    void** vt = *(void***)engineObj;
                    printf("[hook]   engineObj vtable=%p\n", vt);
                    if (IsReadable(vt, 80)) {
                        for (int i = 0; i < 10; i++) {
                            printf("[hook]     vtable[%d] = %p\n", i, vt[i]);
                        }
                    }
                } else {
                    printf("[hook]   engineObj NOT READABLE\n");
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                printf("[hook]   EXCEPTION reading args\n");
            }

            if (g_original) {
                printf("[hook]   calling original at %p\n", (void*)g_original);
                __try {
                    g_original(engineObj, levelPath);
                } __except (EXCEPTION_EXECUTE_HANDLER) {
                    printf("[hook]   EXCEPTION in original!\n");
                }
            }
        }
    }

    void** FindEngineGlobal(HMODULE hModule) {
        auto createEngine = (uint8_t*)GetProcAddress(hModule, "CreateGameEngine");
        if (!createEngine) return nullptr;

        MODULEINFO modInfo = {};
        GetModuleInformation(GetCurrentProcess(), hModule, &modInfo, sizeof(modInfo));
        size_t modBase = (size_t)modInfo.lpBaseOfDll;
        size_t modEnd  = modBase + modInfo.SizeOfImage;

        void** firstCandidate = nullptr;

        for (int i = 0; i < 1024; i++) {
            // MOV [RIP+disp32], reg64: 48 89 /5 (ModRM where mod=00, r/m=101)
            if (createEngine[i]     == 0x48 &&
                createEngine[i + 1] == 0x89 &&
                (createEngine[i + 2] & 0x07) == 0x05 &&
                (createEngine[i + 2] & 0xC0) == 0x00) {
                int32_t disp = *(int32_t*)(&createEngine[i + 3]);
                uint8_t* nextInstr = &createEngine[i + 7];
                void** candidate = (void**)(nextInstr + disp);

                // Skip candidates whose stored value is inside hModule's own range --
                // those are storing the DLL's module handle, not an engine object pointer.
                void* stored = *candidate;
                if (stored && modInfo.lpBaseOfDll &&
                    (size_t)stored >= modBase && (size_t)stored < modEnd) {
                    continue;
                }

                if (!firstCandidate) firstCandidate = candidate;
            }
        }
        return firstCandidate;
    }

    void* GetEngineObject() {
        return g_engineGlobal ? *g_engineGlobal : nullptr;
    }

    const char* GetCurrentMissionCode() {
        return g_currentMissionCode[0] ? g_currentMissionCode : nullptr;
    }

    bool InstallShellLevelLoadHook(HMODULE hModule, const char* dllName, PipeClient* pipe) {
        g_pipe = pipe;

        if (!hModule) {
            printf("[hook] (shell_level_load) null module for %s\n", dllName);
            return false;
        }

        auto createEngine = (uint8_t*)GetProcAddress(hModule, "CreateGameEngine");
        if (!createEngine) {
            printf("[hook] (shell_level_load) CreateGameEngine not found in %s\n", dllName);
            return false;
        }

        // Find the engine global once and cache it; subsequent calls reuse the cache.
        if (!g_engineGlobal) {
            void** engineGlobal = FindEngineGlobal(hModule);
            if (!engineGlobal) {
                printf("[hook] (shell_level_load) engine global not found in %s\n", dllName);
                return false;
            }
            g_engineGlobal = engineGlobal;
            printf("[hook] (shell_level_load) [%s] CreateGameEngine=%p global=%p\n",
                   dllName, createEngine, g_engineGlobal);
        }

        void* engineObj = *g_engineGlobal;
        if (!engineObj) return false;
        printf("[hook] (shell_level_load) engine object at %p\n", engineObj);

        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(engineObj, &mbi, sizeof(mbi)) ||
            mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            printf("[hook] (shell_level_load) engine object not readable, skipping\n");
            return false;
        }

        void** vtable = *(void***)engineObj;
        printf("[hook] (shell_level_load) vtable at %p\n", vtable);

        if (!VirtualQuery(vtable, &mbi, sizeof(mbi)) ||
            mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            printf("[hook] (shell_level_load) vtable pointer not readable, skipping\n");
            return false;
        }

        // Print vtable entries and the first bytes of vtable[9] for diagnosis.
        printf("[hook] (shell_level_load) vtable dump:\n");
        for (int i = 0; i < 16; i++) {
            void* fn = vtable[i];
            // Print first 8 bytes of each function for quick identification.
            char bytes[64] = {};
            if (IsReadable(fn)) {
                uint8_t* b = (uint8_t*)fn;
                snprintf(bytes, sizeof(bytes),
                         "  bytes: %02X %02X %02X %02X %02X %02X %02X %02X",
                         b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7]);
            }
            printf("[hook]   vtable[%2d] = %p%s\n", i, fn, bytes);
        }

        void* slot9 = vtable[9];

        MODULEINFO modInfo;
        if (GetModuleInformation(GetCurrentProcess(), hModule, &modInfo, sizeof(modInfo))) {
            size_t funcAddr = (size_t)slot9;
            size_t modBase  = (size_t)hModule;
            if (funcAddr < modBase || funcAddr >= modBase + modInfo.SizeOfImage) {
                printf("[hook] (shell_level_load) vtable[9] outside %s! Aborting.\n", dllName);
                return false;
            }
        }

        g_hookTarget = slot9;
        MH_STATUS status = MH_CreateHook(slot9, (void*)DetourShellLevelLoad, (void**)&g_original);
        if (status != MH_OK) {
            printf("[hook] (shell_level_load) MH_CreateHook failed: %d\n", status);
            return false;
        }
        status = MH_EnableHook(slot9);
        if (status != MH_OK) {
            printf("[hook] (shell_level_load) MH_EnableHook failed: %d\n", status);
            return false;
        }

        printf("[hook] (shell_level_load) installed on %s vtable[9]=%p\n", dllName, slot9);
        return true;
    }

    void UninstallShellLevelLoadHook() {
        if (g_hookTarget) {
            MH_DisableHook(g_hookTarget);
            MH_RemoveHook(g_hookTarget);
            g_hookTarget = nullptr;
        }
        g_original     = nullptr;
        g_pipe         = nullptr;
        g_engineGlobal = nullptr;
    }

}  // namespace haloap
