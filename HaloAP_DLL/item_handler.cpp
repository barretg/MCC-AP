#include "item_handler.h"
#include <cstdio>

namespace haloap {

    namespace {
        struct GameScreenConfig {
            int screenId;      // value of controller+0x230 for this game's mission screen
            int base;          // AP item ID base (e.g. 100000 for CE)
            int posOffset;     // leading non-AP screen positions (cutscenes before first mission)
            int missionCount;  // number of AP missions
            // Item ID formula: base + (pos - posOffset + 1) * 1000
            // Valid positions: posOffset <= pos < posOffset + missionCount
        };

        // Confirmed screen IDs (observed in testing):
        //   CE = 21, H3 = 22
        // Unknown screen IDs are commented out — navigate to each game's chapter select
        // and look for "[hook] Chapter tab setup (screenId=X)" in the DLL console to find them.
        static const GameScreenConfig kScreenConfigs[] = {
            { 21, 100000, 0, 10 },   // CE:    pos 0-9  -> 101000-110000
            { 22, 300000, 1,  9 },   // H3:    pos 1-9  -> 301000-309000 (Arrival at pos 0)
            // { ??, 200000, 0, 15 }, // H2A:  pos 0-14 -> 201000-215000
            // { ??, 500000, 0, 10 }, // Reach: pos 0-9  -> 501000-510000
            // { ??, 600000, 1,  8 }, // H4:   pos 1-8  -> 601000-608000 (Prologue at pos 0)
        };
        static const int kConfigCount = (int)(sizeof(kScreenConfigs) / sizeof(kScreenConfigs[0]));

        // All AP mission item ID ranges across all games (for addItem validation).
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

    int ItemHandler::positionToItemId(int screenPos, int screenId) const {
        for (int i = 0; i < kConfigCount; i++) {
            if (kScreenConfigs[i].screenId != screenId) continue;
            const GameScreenConfig& g = kScreenConfigs[i];
            int idx = screenPos - g.posOffset;
            if (idx < 0 || idx >= g.missionCount)
                return 0;  // cutscene or trailing non-AP entry
            return g.base + (idx + 1) * 1000;
        }
        return -1;  // unknown screen ID
    }

    bool ItemHandler::isMissionAllowed(int screenPos, int screenId) const {
        int itemId = positionToItemId(screenPos, screenId);

        if (itemId == -1) {
            // Unknown game screen. Log once to help discover the screen ID, then allow all.
            // Navigate to this game's chapter select and look for:
            //   [hook] Chapter tab setup (screenId=X, ...)
            // Then add the entry to kScreenConfigs above.
            printf("[items] Unknown mission screen (screenId=%d, pos=%d) - allowing all\n",
                   screenId, screenPos);
            return true;
        }

        if (itemId == 0)
            return true;  // cutscene position, always visible

        std::lock_guard<std::mutex> lock(m_mutex);

        // Is this the final mission for its game?
        // The final is accessible only when all other missions in the same game are unlocked.
        if (m_finalItemIds.count(itemId)) {
            // Determine the game range for this item
            for (int i = 0; i < kRangeCount; i++) {
                if (itemId < kRanges[i][0] || itemId > kRanges[i][1]) continue;
                // Check that every other AP item in this game's range is unlocked
                for (int other = kRanges[i][0]; other <= kRanges[i][1]; other += 1000) {
                    if (other == itemId) continue;
                    if (!m_unlockedItems.count(other)) return false;
                }
                return true;
            }
            return false;  // shouldn't reach here
        }

        // Regular locked mission: unlocked when the Access item has been received.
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
