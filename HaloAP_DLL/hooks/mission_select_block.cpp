#include "mission_select_block.h"
#include "shell_level_load.h"
#include "../minhook/MinHook.h"
#include "../pattern_scan.h"
#include "../item_handler.h"
#include "shared/common.h"
#include <cstdio>
#include <cstdint>
#include <string>
#include <atomic>

namespace haloap {

    namespace
    {
        // =================================================================
        // UE4 constants
        // =================================================================
#define UE4_GUOBJECTARRAY_OFFSET 0x3E389B0
#define UE4_FNAME_TOSTRING_OFFSET 0xD3BF38
#define UE4_GMALLOC_OFFSET 0x3D32858

        // =================================================================
        // UE4 FName resolver
        // =================================================================
        
        struct FString {
            wchar_t* Data;
            int32_t Count;
            int32_t Max;
        };
        
        bool ResolveFName(uint8_t* exe, void* obj, int nameOffset, char* outBuf, int bufSize) {
            typedef void (*FNameToStringFn)(void* fname, FString* out);
            auto ToString = (FNameToStringFn)(exe + UE4_FNAME_TOSTRING_OFFSET);
            FString result = {};
            __try {
                ToString((uint8_t*)obj + nameOffset, &result);
                if (result.Data && result.Count > 0) {
                    int len = (result.Count < bufSize - 1) ? result.Count : bufSize - 1;
                    for (int i = 0; i < len; i++) outBuf[i] = (char)result.Data[i];
                    outBuf[len] = 0;
                    return true;
                }
            } __except (1) {}
            outBuf[0] = '?'; outBuf[1] = 0;
            return false;
        }

        // =================================================================
        // HOOK 1: Chapter tab setup (FUN_14050bdc0)
        // =================================================================
        typedef void (*ChapterTabSetupFn)(void* controller);
        ChapterTabSetupFn g_chapterTabOriginal = nullptr;
        void* g_chapterTabTarget = nullptr;

        // =================================================================
        // HOOK 2: Item allocator (FUN_14088dc6c)
        // =================================================================
        typedef void* (*AllocItemFn)(void* pool, uint32_t size, const char* type, int flags);
        AllocItemFn g_allocOriginal = nullptr;
        void* g_allocTarget = nullptr;

        // =================================================================
        // HOOK 3: Widget add item (discovered at runtime from vtable)
        // =================================================================
        typedef void (*AddItemFn)(void* widget, void* item, int param);
        AddItemFn g_addItemOriginal = nullptr;
        void* g_addItemTarget = nullptr;
        bool g_addItemHooked = false;

        // =================================================================
        // HOOK 4: Menu navigation handler (FUN_140adda74)
        // =================================================================
        typedef void (*MenuNavFn)(void* controller);
        MenuNavFn g_menuNavOriginal = nullptr;
        void* g_menuNavTarget = nullptr;
        

        // =================================================================
        // Button collapse state (populated by InitGameModeButtonCollapse)
        // =================================================================
        void* g_setVisFunc = nullptr;
        void* g_menuBtnClass = nullptr;
        void* g_cachedButtons[4] = {};
        bool g_ue4CacheReady = false;
        bool g_buttonsCached = false;
        int g_preNavCount = 0;
        void* g_collapseTargets[2] = {};  // cached Quickstart and Playlists pointers

        // =================================================================
        // Shared state
        // =================================================================
        std::atomic<bool> g_populatingMissions{ false };
        std::atomic<int> g_missionCounter{ 0 };
        std::atomic<bool> g_nextItemLocked{ false };
        std::atomic<uint32_t> g_collapseGeneration{ 0 };  // increments on each new navigation
        // Set by DetourMenuNav from the game title label before chapter tab fires.
        // Values: 100000=CE, 200000=H2A, 300000=H3, 400000=ODST, 500000=Reach, 600000=H4, 0=unknown
        std::atomic<int> g_currentGameBase{ 0 };
        PipeClient* g_pipe = nullptr;
        LockCheckFn g_lockCheck = nullptr;

        // ----- UE4 object cache -----
        void CacheUE4Objects()
        {
            if (g_ue4CacheReady) return;

            uint8_t* exe = (uint8_t*)GetModuleHandleA(nullptr);
            uint8_t* gArray = exe + UE4_GUOBJECTARRAY_OFFSET;
            void** Objects = *(void***)(gArray + 0x10);
            int numElements = *(int*)(gArray + 0x24);
            int numChunks = *(int*)(gArray + 0x2C);
            if (!Objects || numElements <= 0) return;

            printf("[cache] Scanning %d UObjects...\n", numElements);

            for (int i = 0; i < numElements; i++) {
                int c = i / 0x10000, n = i % 0x10000;
                if (c >= numChunks || !Objects[c]) continue;
                void* obj = *(void**)((uint8_t*)Objects[c] + (n * 0x18));
                if (!obj) continue;

                __try {
                    char name[128] = {};
                    if (!ResolveFName(exe, obj, 0x18, name, sizeof(name))) continue;

                    // Find SetVisibility UFunction owned by Widget
                    if (!g_setVisFunc && strcmp(name, "SetVisibility") == 0) {
                        void* outer = *(void**)((uint8_t*)obj + 0x20);
                        if (outer) {
                            char outerName[64] = {};
                            ResolveFName(exe, outer, 0x18, outerName, sizeof(outerName));
                            if (strcmp(outerName, "Widget") == 0)
                                g_setVisFunc = obj;
                        }
                    }

                    // Find WBP_MCCMenuButton_C class
                    if (!g_menuBtnClass) {
                        void* cls = *(void**)((uint8_t*)obj + 0x10);
                        char cn[128] = {};
                        if (ResolveFName(exe, cls, 0x18, cn, sizeof(cn)) &&
                            strcmp(cn, "WBP_MCCMenuButton_C") == 0) {
                            g_menuBtnClass = cls;
                            }
                    }
                } __except (1) {}

                if (g_setVisFunc && g_menuBtnClass) break;
            }

            g_ue4CacheReady = (g_setVisFunc && g_menuBtnClass);
            printf("[cache] SetVis=%p BtnClass=%p ready=%d\n",
                   g_setVisFunc, g_menuBtnClass, g_ue4CacheReady);
        }
        
        int32_t g_cachedTargetNums[2] = { -1, -1 };

        // ----- Collapse Quickstart/Playlists -----
        // Change return type to bool
bool CollapseGameModeButtons() {
    if (!g_ue4CacheReady || !g_setVisFunc || !g_menuBtnClass) return false;

    uint8_t* exe = (uint8_t*)GetModuleHandleA(nullptr);
    uint8_t* gArray = exe + UE4_GUOBJECTARRAY_OFFSET;
    void** Objects = *(void***)(gArray + 0x10);
    int numElements = *(int*)(gArray + 0x24);
    int numChunks = *(int*)(gArray + 0x2C);
    if (!Objects || numElements <= 0) return false;

    int32_t classNameIndex = *(int32_t*)((uint8_t*)g_menuBtnClass + 0x18);

    typedef void (__fastcall *ProcessEventFn)(void* obj, void* func, void* parms);
    int collapsed = 0;
    int scanned = 0;
    int noLabel = 0;

    for (int i = 0; i < numElements; i++) {
        int c = i / 0x10000, n = i % 0x10000;
        if (c >= numChunks || !Objects[c]) continue;
        void* obj = *(void**)((uint8_t*)Objects[c] + (n * 0x18));
        if (!obj) continue;
        __try {
            if (*(void**)((uint8_t*)obj + 0x10) != g_menuBtnClass) continue;
            int32_t objNameIndex = *(int32_t*)((uint8_t*)obj + 0x18);
            int32_t objNameNum = *(int32_t*)((uint8_t*)obj + 0x1C);
            if (objNameIndex != classNameIndex || objNameNum <= 0) continue;

            scanned++;
            char label[32] = {};
            void* textBlock = *(void**)((uint8_t*)obj + 0x4B8);
            if (!textBlock) { noLabel++; continue; }
            void* textData = *(void**)((uint8_t*)textBlock + 0x180);
            if (!textData) { noLabel++; continue; }
            wchar_t* ws = *(wchar_t**)((uint8_t*)textData + 0x28);
            if (!ws) { noLabel++; continue; }

            for (int j = 0; j < 28 && ws[j] && ws[j] < 0x7F; j++)
                label[j] = (char)ws[j];

            if (strcmp(label, "QUICKSTART") == 0 || strcmp(label, "PLAYLISTS") == 0) {
                uint8_t params[16] = {};
                params[0] = 1;
                uint64_t* vtable = *(uint64_t**)obj;
                ProcessEventFn pe = (ProcessEventFn)vtable[0x40];
                pe(obj, g_setVisFunc, params);
                collapsed++;
                printf("[collapse] Hidden '%s' (num=%d)\n", label, objNameNum);
            }
        } __except (1) {}
    }

    printf("[collapse] scanned=%d noLabel=%d collapsed=%d\n", scanned, noLabel, collapsed);
    return collapsed > 0;
}

        // ----- Deferred collapse thread -----
        static volatile LONG g_collapseRunning = 0;

        // Replace the raw pointer cache with instance number tracking

        DWORD WINAPI CollapseThread(LPVOID param) {
            if (InterlockedCompareExchange(&g_collapseRunning, 1, 0) != 0) return 0;
            uint32_t myGen = (uint32_t)(uintptr_t)param;

            int delays[] = { 100, 200, 500 };
            for (int i = 0; i < 3; i++) {
                Sleep(delays[i]);
                if (g_collapseGeneration.load() != myGen) break;
                CollapseGameModeButtons();
            }

            g_collapseRunning = 0;
            return 0;
        }

        // ----- Menu navigation detour -----


        // Game titles that lead to game mode screens
        static bool IsGameTitle(const char* label) {
            return (strstr(label, "HALO") != nullptr ||
                    strstr(label, "CROSS-GAME") != nullptr);
        }

        // Map a game-local mission index (0-based, as seen by DetourAllocItem's missionId)
        // to the internal level code used in MISSION_COMPLETE messages.
        static const char* MissionCodeFromId(int missionId, int gameBase) {
            if (gameBase == 500000) {  // Reach
                static const char* codes[] = {
                    "m10", "m20", "m30", "m35", "m45", "m50", "m52", "m60", "m70", "m90"
                };
                if (missionId >= 0 && missionId < 10) return codes[missionId];
            }
            return nullptr;
        }

        // Map a mission display label to its internal level code for MISSION_COMPLETE.
        // Uses substring match so minor label variations don't break it.
        // Returns nullptr if the label is unrecognised (will be logged for the user to report).
        static const char* MissionCodeFromLabel(const char* label, int gameBase) {
            struct Entry { const char* fragment; const char* code; };
            if (gameBase == 500000) {  // Reach
                static const Entry reach[] = {
                    { "WINTER CONTINGENCY", "m10" },
                    { "SWORD BASE",         "m20" },
                    { "NIGHTFALL",          "m30" },
                    { "TIP OF THE SPEAR",   "m35" },
                    { "LONG NIGHT",         "m45" },
                    { "EXODUS",             "m50" },
                    { "NEW ALEXANDRIA",     "m52" },
                    { "THE PACKAGE",        "m60" },
                    { "PILLAR OF AUTUMN",   "m70" },
                    { "LONE WOLF",          "m90" },
                };
                for (auto& e : reach)
                    if (strstr(label, e.fragment)) return e.code;
            }
            return nullptr;
        }

        // Map game title label to AP item base offset.
        // ODST must be checked before "HALO 3" since its label contains both.
        static int GameBaseFromLabel(const char* label) {
            if (strstr(label, "ODST"))   return 400000;  // before "HALO 3"
            if (strstr(label, "HALO 4")) return 600000;  // before bare "HALO"
            if (strstr(label, "HALO 2")) return 200000;
            if (strstr(label, "HALO 3")) return 300000;
            if (strstr(label, "REACH"))  return 500000;
            if (strstr(label, "CE"))     return 100000;  // "HALO: CE ANNIVERSARY"
            return 0;
        }

        static bool g_shouldCollapse = false;

        void DetourMenuNav(void* controller) {
            uint32_t thisGen = g_collapseGeneration.fetch_add(1) + 1;
            char label[64] = {};
            bool hasLabel = false;
            printf("[hook] Nav called (controller=%p)\n", controller);
            
            void* viewModel = *(void**)((uint8_t*)controller + 0x2d8);
            if (viewModel) {
                __try {
                    void* textData = *(void**)((uint8_t*)viewModel + 0x28);
                    if (textData) {
                        wchar_t* ws = *(wchar_t**)((uint8_t*)textData + 0x28);
                        if (ws && ws[0]) {
                            for (int i = 0; i < 60 && ws[i]; i++)
                                label[i] = (char)ws[i];
                            hasLabel = true;
                        }
                    }
                } __except (1) {}
            }

            // Block Quickstart
            if (hasLabel && strcmp(label, "QUICKSTART") == 0) {
                printf("[hook] Blocked click on '%s'\n", label);
                return;
            }

            // Check if navigating to a game mode screen
            g_shouldCollapse = hasLabel && IsGameTitle(label);
            if (g_shouldCollapse) {
                printf("[hook] Navigating to game: '%s', will collapse buttons\n", label);
                g_currentGameBase.store(GameBaseFromLabel(label));
            } else if (hasLabel && g_currentGameBase.load() > 0) {
                // Not a game title and not QUICKSTART/PLAYLISTS -- this is a mission click.
                // Set the mission code now so it's ready before vtable[9] (which may never
                // fire on non-CE engines) and before the shell command hook installs.
                printf("[hook] Nav: mission click '%s' (gameBase=%d)\n",
                       label, g_currentGameBase.load());
                const char* code = MissionCodeFromLabel(label, g_currentGameBase.load());
                if (code) {
                    haloap::SetCurrentMissionCode(code);
                } else {
                    printf("[hook] Nav: unknown mission label -- add to lookup table\n");
                    haloap::SetCurrentMissionCode(label);  // raw label as fallback
                }
            }

            // Record pre-nav element count
            if (g_ue4CacheReady && g_shouldCollapse) {
                uint8_t* exe = (uint8_t*)GetModuleHandleA(nullptr);
                g_preNavCount = *(int*)(exe + UE4_GUOBJECTARRAY_OFFSET + 0x24);
            }

            g_menuNavOriginal(controller);

            if (g_ue4CacheReady && g_shouldCollapse)
                CreateThread(nullptr, 0, CollapseThread, (LPVOID)(uintptr_t)thisGen, 0, nullptr);

        }

        // ----- Add item detour -----
        void DetourAddItem(void* widget, void* item, int param) {
            if (g_populatingMissions.load() && g_nextItemLocked.load()) {
                printf("[hook] Skipping locked mission item\n");
                g_nextItemLocked.store(false);
                return;
            }
            g_nextItemLocked.store(false);
            if (g_addItemOriginal)
                g_addItemOriginal(widget, item, param);
        }

        // ----- Allocator detour -----
        void* DetourAllocItem(void* pool, uint32_t size, const char* type, int flags) {
            if (g_populatingMissions.load() && type != nullptr) {
                if (strcmp(type, "handleArrayMessage") == 0) {
                    int currentItem = g_missionCounter.fetch_add(1);
                    int missionId = currentItem / 2;
                    bool isVisualItem = (currentItem % 2 == 1);
                    int gameBase = g_currentGameBase.load();
                    if (isVisualItem && !GetItemHandler().isMissionAllowed(missionId, gameBase)) {
                        printf("[hook] Mission %d locked, will skip\n", missionId);
                        g_nextItemLocked.store(true);
                    } else {
                        g_nextItemLocked.store(false);
                        // Record the mission code for each visible (non-locked) item.
                        // When the player later clicks one, the click doesn't go through
                        // DetourMenuNav, so we fall back to the code set here.
                        // With one allowed mission this is always correct; with multiple,
                        // this captures the last rendered one (click detection TODO).
                        if (isVisualItem) {
                            const char* code = MissionCodeFromId(missionId, gameBase);
                            if (code) {
                                printf("[hook] Mission %d visible -> code '%s'\n", missionId, code);
                                haloap::SetCurrentMissionCode(code);
                            }
                        }
                    }
                }
            }
            return g_allocOriginal ? g_allocOriginal(pool, size, type, flags) : nullptr;
        }

        // ----- Chapter tab setup detour -----
        void DetourChapterTabSetup(void* controller) {
            // --- Screen identification ---
            int32_t screenId = 0;
            __try {
                screenId = *(int32_t*)((uint8_t*)controller + 0x230);
            } __except(1) {}

            // g_currentGameBase was set by DetourMenuNav from the game title label.
            // Any mission screen has screenId > 18.
            bool isMissionScreen = (screenId > 18);
            printf("[hook] Chapter tab setup (screenId=%d, isMission=%d)\n", screenId, isMissionScreen);

            if (!g_addItemHooked) {
                __try {
                    void* widget = (void*)((char*)controller + 0x910);
                    uint64_t* vt = *(uint64_t**)widget;
                    void* addFunc = (void*)vt[0x78 / 8];
                    MH_STATUS status = MH_CreateHook(addFunc, (void*)DetourAddItem,
                        (void**)&g_addItemOriginal);
                    if (status == MH_OK && MH_EnableHook(addFunc) == MH_OK) {
                        g_addItemTarget = addFunc;
                        g_addItemHooked = true;
                        printf("[hook] Add item hook installed at %p\n", addFunc);
                    }
                } __except (1) {
                    printf("[hook] Failed to discover add function\n");
                }
            }

            g_missionCounter.store(0);
            g_nextItemLocked.store(false);
            g_populatingMissions.store(isMissionScreen);

            if (g_chapterTabOriginal)
                g_chapterTabOriginal(controller);

            g_populatingMissions.store(false);
            g_nextItemLocked.store(false);
            printf("[hook] Chapter tab setup complete, %d items processed\n",
                g_missionCounter.load());
        }

    } // end anonymous namespace

    // =================================================================
    // Public API
    // =================================================================

    void InitGameModeButtonCollapse() {
        CacheUE4Objects();
    }

    bool InstallMissionSelectBlockHook(PipeClient* pipe, LockCheckFn lockCheck) {
        g_pipe = pipe;
        g_lockCheck = lockCheck;

        HMODULE exe = GetModuleHandleA(NULL);
        if (!exe) {
            printf("[hook] (mission_select) Couldn't get exe module handle\n");
            return false;
        }
        printf("[hook] (mission_select) exe base at %p\n", exe);

        // Hook 1: Chapter tab setup
        g_chapterTabTarget = (void*)((uint8_t*)exe + 0x50bdc0);
        MH_STATUS status = MH_CreateHook(g_chapterTabTarget, (void*)DetourChapterTabSetup,
            (void**)&g_chapterTabOriginal);
        if (status != MH_OK) {
            printf("[hook] (mission_select) Chapter tab hook failed: %d\n", status);
            return false;
        }
        MH_EnableHook(g_chapterTabTarget);
        printf("[hook] (mission_select) Chapter tab hook installed\n");

        // Hook 2: Allocator
        g_allocTarget = (void*)((uint8_t*)exe + 0x88dc6c);
        status = MH_CreateHook(g_allocTarget, (void*)DetourAllocItem, (void**)&g_allocOriginal);
        if (status == MH_OK) {
            MH_EnableHook(g_allocTarget);
            printf("[hook] (mission_select) Allocator hook installed\n");
        }

        // Hook 3: Add item — installed dynamically

        // Hook 4: Menu navigation
        g_menuNavTarget = (void*)((uint8_t*)exe + 0xADDA74);
        status = MH_CreateHook(g_menuNavTarget, (void*)DetourMenuNav, (void**)&g_menuNavOriginal);
        if (status == MH_OK) {
            MH_EnableHook(g_menuNavTarget);
            printf("[hook] (mission_select) Menu nav hook installed\n");
        } else {
            printf("[hook] (mission_select) Menu nav hook failed: %d\n", status);
        }

        return true;
    }

    void UninstallMissionSelectBlockHook() {
        if (g_addItemTarget) { MH_DisableHook(g_addItemTarget); MH_RemoveHook(g_addItemTarget); g_addItemTarget = nullptr; g_addItemHooked = false; }
        if (g_chapterTabTarget) { MH_DisableHook(g_chapterTabTarget); MH_RemoveHook(g_chapterTabTarget); g_chapterTabTarget = nullptr; }
        if (g_allocTarget) { MH_DisableHook(g_allocTarget); MH_RemoveHook(g_allocTarget); g_allocTarget = nullptr; }
        if (g_menuNavTarget) { MH_DisableHook(g_menuNavTarget); MH_RemoveHook(g_menuNavTarget); g_menuNavTarget = nullptr; }
        g_chapterTabOriginal = nullptr;
        g_allocOriginal = nullptr;
        g_addItemOriginal = nullptr;
        g_menuNavOriginal = nullptr;
        g_pipe = nullptr;
        g_lockCheck = nullptr;
        g_populatingMissions.store(false);
        g_nextItemLocked.store(false);
    }

    void SetMissionLockCheck(LockCheckFn lockCheck) {
        g_lockCheck = lockCheck;
    }

    int GetCurrentGameBase() {
        return g_currentGameBase.load();
    }

} // namespace haloap