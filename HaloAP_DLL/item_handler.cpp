#include "item_handler.h"
#include <cstdio>

namespace haloap {

    namespace {
        struct GameConfig {
            int  gameBase;      // AP item offset base (100000, 200000, ...)
            int  posOffset;     // leading non-AP positions (cutscenes before first mission)
            int  missionCount;  // number of AP missions in this game
            // Item ID formula for a valid position:
            //   itemId = gameBase + (pos - posOffset + 1) * 1000
            // Valid when: posOffset <= pos < posOffset + missionCount
            // Positions outside that range return 0 (cutscene/trailing entry, always allowed).
        };

        // All enabled games plus ODST (missionCount=0 means allow every position).
        static const GameConfig kGames[] = {
            { 100000, 0, 10 },  // CE:    pos 0-9   -> 101000-110000
            { 200000, 0, 15 },  // H2A:   pos 0-14  -> 201000-215000
            { 300000, 1,  9 },  // H3:    pos 1-9   -> 301000-309000  (Arrival at pos 0)
            { 400000, 0,  0 },  // ODST:  no AP missions, allow all positions
            { 500000, 0, 10 },  // Reach: pos 0-9   -> 501000-510000  (Epilogue+Lone Wolf at pos 10-11)
            { 600000, 1,  8 },  // H4:    pos 1-8   -> 601000-608000  (Prologue at pos 0, Epilogue at pos 9)
        };
        static const int kGameCount = (int)(sizeof(kGames) / sizeof(kGames[0]));

        // Full AP item ID ranges for each game (used in addItem and finals check).
        static const int kRanges[][2] = {
            { 101000, 110000 },  // CE
            { 201000, 215000 },  // H2A
            { 301000, 309000 },  // H3
            { 501000, 510000 },  // Reach
            { 601000, 608000 },  // H4
        };
        static const int kRangeCount = (int)(sizeof(kRanges) / sizeof(kRanges[0]));
    }

    void ItemHandler::addItem(int itemID) {
        bool known = false;
        for (int i = 0; i < kRangeCount; i++) {
            if (itemID >= kRanges[i][0] && itemID <= kRanges[i][1] && itemID % 1000 == 0) {
                known = true;
                break;
            }
        }
        if (!known) {
            printf("[items] Non-mission item received: %d\n", itemID);
            return;
        }
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_unlockedItems.insert(itemID).second) {
            printf("[items] Mission unlocked: AP item %d\n", itemID);
        }
    }

    void ItemHandler::setFinalMissions(const std::vector<int>& finalItemIds) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_finalItemIds.clear();
        for (int id : finalItemIds) {
            m_finalItemIds.insert(id);
            printf("[items] Final mission registered: %d\n", id);
        }
    }

    int ItemHandler::positionToItemId(int screenPos, int gameBase) const {
        if (gameBase == 0) return -1;  // unknown game

        for (int i = 0; i < kGameCount; i++) {
            if (kGames[i].gameBase != gameBase) continue;
            const GameConfig& g = kGames[i];
            if (g.missionCount == 0) return 0;  // ODST: allow every position
            int idx = screenPos - g.posOffset;
            if (idx < 0 || idx >= g.missionCount) return 0;  // cutscene/trailing entry
            return g.gameBase + (idx + 1) * 1000;
        }
        return -1;  // gameBase not in table (shouldn't happen)
    }

    bool ItemHandler::isMissionAllowed(int screenPos, int gameBase) const {
        int itemId = positionToItemId(screenPos, gameBase);

        if (itemId == -1) {
            // Unknown game -- allow all (won't happen for named games after DetourMenuNav runs).
            return true;
        }

        if (itemId == 0) return true;  // cutscene / non-AP position

        std::lock_guard<std::mutex> lock(m_mutex);

        // Final mission: visible only when every other mission in its game is unlocked.
        if (m_finalItemIds.count(itemId)) {
            for (int i = 0; i < kRangeCount; i++) {
                if (itemId < kRanges[i][0] || itemId > kRanges[i][1]) continue;
                for (int other = kRanges[i][0]; other <= kRanges[i][1]; other += 1000) {
                    if (other == itemId) continue;
                    if (!m_unlockedItems.count(other)) return false;
                }
                return true;
            }
            return false;
        }

        // Regular locked mission: visible when its Access item has been received.
        return m_unlockedItems.count(itemId) > 0;
    }

    int ItemHandler::getUnlockedCount() const {
        std::lock_guard<std::mutex> lock(m_mutex);
        return static_cast<int>(m_unlockedItems.size());
    }

    ItemHandler& GetItemHandler() {
        static ItemHandler instance;
        return instance;
    }

}  // namespace haloap
