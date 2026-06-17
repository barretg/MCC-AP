#include "shell_level_load.h"
#include "shell_command.h"
#include "../minhook/MinHook.h"
#include "shared/common.h"
#include <cstdio>
#include <cstring>
#include <psapi.h>

#pragma comment(lib, "psapi.lib")

namespace haloap {

    namespace {
        // Capture all 4 register args (rcx, rdx, r8, r9) so we can pass them
        // through to the original intact. If the real function uses r8/r9 and we
        // only declared 2 params, our printf calls would trash those registers
        // before we called g_original, causing a crash inside the original.
        typedef void (*ShellLevelLoadFn)(void* a, void* b, void* c, void* d);
        ShellLevelLoadFn g_original = nullptr;
        void* g_hookTarget = nullptr;
        void** g_vtableEntry = nullptr;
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

        // a=rcx (engine), b=rdx (level path), c=r8, d=r9
        void DetourShellLevelLoad(void* a, void* b, void* c, void* d) {
            printf("[hook] SHELL_LEVEL_LOAD: a=%p b=%p c=%p d=%p\n", a, b, c, d);

            __try {
                // Try b as char* (CE uses this; non-CE may too).
                const char* maybePath = (const char*)b;
                if (IsReadable(maybePath, 1) && maybePath[0] >= 0x20 && maybePath[0] < 0x7F) {
                    printf("[hook]   b(char*): '%s'\n", maybePath);
                    // Extract last path component, strip extension -> mission code.
                    const char* last = strrchr(maybePath, '\\');
                    const char* fwd  = strrchr(maybePath, '/');
                    if (fwd > last) last = fwd;
                    const char* comp = last ? last + 1 : maybePath;
                    char code[64] = {};
                    strncpy_s(code, sizeof(code), comp, _TRUNCATE);
                    char* dot = strrchr(code, '.');
                    if (dot) *dot = '\0';
                    if (code[0]) {
                        strncpy_s(g_currentMissionCode, sizeof(g_currentMissionCode),
                                  code, _TRUNCATE);
                        printf("[hook]   mission code: '%s'\n", g_currentMissionCode);
                        haloap::ResetMissionCompleteGuard();
                    }
                }
                const wchar_t* maybePathW = (const wchar_t*)b;
                if (IsReadable(maybePathW, 2) && maybePathW[0] >= 0x20 && maybePathW[0] < 0x7FFF) {
                    printf("[hook]   b(wchar*): '%ls'\n", maybePathW);
                }
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                printf("[hook]   EXCEPTION reading args\n");
            }

            if (g_original) {
                __try {
                    g_original(a, b, c, d);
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

    void SetCurrentMissionCode(const char* code) {
        if (code && code[0]) {
            strncpy_s(g_currentMissionCode, sizeof(g_currentMissionCode), code, _TRUNCATE);
            printf("[hook] mission code set: '%s'\n", g_currentMissionCode);
        } else {
            g_currentMissionCode[0] = '\0';
        }
    }

    bool InstallShellLevelLoadHook(HMODULE hModule, const char* dllName, PipeClient* pipe) {
        g_pipe = pipe;
        bool isCE = (strcmp(dllName, "halo1.dll") == 0);

        if (!hModule) {
            printf("[hook] (shell_level_load) null module for %s\n", dllName);
            return false;
        }

        auto createEngine = (uint8_t*)GetProcAddress(hModule, "CreateGameEngine");
        if (!createEngine) {
            printf("[hook] (shell_level_load) CreateGameEngine not found in %s\n", dllName);
            return false;
        }

        if (!g_engineGlobal) {
            void** engineGlobal = FindEngineGlobal(hModule);
            if (!engineGlobal) {
                printf("[hook] (shell_level_load) engine global not found in %s\n", dllName);
                return false;
            }
            g_engineGlobal = engineGlobal;
            printf("[hook] (shell_level_load) [%s] global=%p\n", dllName, g_engineGlobal);
        }

        void* engineObj = *g_engineGlobal;
        if (!engineObj) return false;

        MEMORY_BASIC_INFORMATION mbi;
        if (!VirtualQuery(engineObj, &mbi, sizeof(mbi)) ||
            mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            printf("[hook] (shell_level_load) engine object not readable\n");
            return false;
        }

        void** vtable = *(void***)engineObj;
        if (!VirtualQuery(vtable, &mbi, sizeof(mbi)) ||
            mbi.State != MEM_COMMIT ||
            (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD))) {
            printf("[hook] (shell_level_load) vtable not readable\n");
            return false;
        }

        void* slot9 = vtable[9];
        printf("[hook] (shell_level_load) [%s] vtable[9]=%p\n", dllName, slot9);

        MODULEINFO modInfo;
        if (GetModuleInformation(GetCurrentProcess(), hModule, &modInfo, sizeof(modInfo))) {
            size_t funcAddr = (size_t)slot9;
            size_t modBase  = (size_t)hModule;
            if (funcAddr < modBase || funcAddr >= modBase + modInfo.SizeOfImage) {
                printf("[hook] (shell_level_load) vtable[9] outside %s! Aborting.\n", dllName);
                return false;
            }
        }

        if (isCE) {
            // CE: MinHook is safe; vtable[9]'s function has a clean prologue.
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
        } else {
            // Non-CE: vtable[9]'s function starts with a relative branch that
            // MinHook's trampoline misrelocates, causing a UE4 first-chance
            // exception at install time. Swap the vtable slot instead -- no
            // code patching, no trampoline, no thread-safety race.
            g_original    = (ShellLevelLoadFn)slot9;
            g_vtableEntry = &vtable[9];
            DWORD oldProtect;
            if (!VirtualProtect(g_vtableEntry, 8, PAGE_READWRITE, &oldProtect)) {
                printf("[hook] (shell_level_load) VirtualProtect failed\n");
                g_original    = nullptr;
                g_vtableEntry = nullptr;
                return false;
            }
            *g_vtableEntry = (void*)DetourShellLevelLoad;
            VirtualProtect(g_vtableEntry, 8, oldProtect, &oldProtect);
        }

        printf("[hook] (shell_level_load) installed on %s vtable[9]=%p (%s)\n",
               dllName, slot9, isCE ? "MinHook" : "vtable mod");
        return true;
    }

    void UninstallShellLevelLoadHook() {
        if (g_vtableEntry && g_original) {
            DWORD oldProtect;
            VirtualProtect(g_vtableEntry, 8, PAGE_READWRITE, &oldProtect);
            *g_vtableEntry = (void*)g_original;
            VirtualProtect(g_vtableEntry, 8, oldProtect, &oldProtect);
            g_vtableEntry = nullptr;
        }
        if (g_hookTarget) {
            MH_DisableHook(g_hookTarget);
            MH_RemoveHook(g_hookTarget);
            g_hookTarget = nullptr;
        }
        g_original              = nullptr;
        g_pipe                  = nullptr;
        g_engineGlobal          = nullptr;
        g_currentMissionCode[0] = '\0';
    }

}  // namespace haloap
