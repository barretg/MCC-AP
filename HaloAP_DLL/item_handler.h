#pragma once

#include <set>
#include <mutex>
#include <cstdint>
#include <vector>

namespace haloap {

    class ItemHandler {
    public:
        // Store a received AP item ID. Recognizes all game ranges.
        void addItem(int itemID);

        // Tell the handler which item IDs are final missions (one per enabled game).
        // A final mission is shown only when all other missions in its game are unlocked.
        void setFinalMissions(const std::vector<int>& finalItemIds);

        // Check whether the mission at screenPos on the given screen should be visible.
        // screenPos is the 0-based position counter from the mission select allocator.
        // screenId is read from controller+0x230 in DetourChapterTabSetup.
        bool isMissionAllowed(int screenPos, int screenId) const;

        int getUnlockedCount() const;

    private:
        mutable std::mutex m_mutex;
        std::set<int> m_unlockedItems;   // raw AP item IDs (101000, 207000, etc.)
        std::set<int> m_finalItemIds;    // raw AP item IDs of each game's final mission

        // Returns the AP item ID for (screenId, screenPos), or 0 for a cutscene/invalid
        // position, or -1 if the screen ID is unknown.
        int positionToItemId(int screenPos, int screenId) const;
    };

    ItemHandler& GetItemHandler();

}  // namespace haloap
