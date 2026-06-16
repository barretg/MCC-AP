#pragma once

#include <string>
#include <unordered_map>
#include <cstdint>

namespace haloap {

    // Mission code (from the DLL's hook) -> AP location/item ID base.
    // These offsets match the APWorld's definitions:
    // - Used as the location ID for "Mission Complete: <mission>"
    // - Used as the item ID for "Mission Unlock: <mission>"
    inline const std::unordered_map<std::string, int64_t>& GetMissionIdMap() {
        static const std::unordered_map<std::string, int64_t> map = {
            // CE (halo1.dll)
            {"a10", 101000},  // Pillar of Autumn
            {"a30", 102000},  // Halo
            {"a50", 103000},  // Truth and Reconciliation
            {"b30", 104000},  // The Silent Cartographer
            {"b40", 105000},  // Assault on the Control Room
            {"c10", 106000},  // 343 Guilty Spark
            {"c20", 107000},  // The Library
            {"c40", 108000},  // Two Betrayals
            {"d20", 109000},  // Keyes
            {"d40", 110000},  // The Maw
            // H2A (halo2.dll)
            {"00a_introduction",  201000},  // The Heretic
            {"01a_tutorial",      202000},  // The Armory
            {"01b_spacestation",  203000},  // Cairo Station
            {"03a_oldmombasa",    204000},  // Outskirts
            {"03b_newmombasa",    205000},  // Metropolis
            {"04a_gasgiant",      206000},  // The Arbiter
            {"04b_floodlab",      207000},  // The Oracle
            {"05a_deltaapproach", 208000},  // Delta Halo
            {"05b_deltatowers",   209000},  // Regret
            {"06a_sentinelwalls", 210000},  // Sacred Icon
            {"06b_floodzone",     211000},  // Quarantine Zone
            {"07a_highcharity",   212000},  // Gravemind
            {"07b_forerunnership",213000},  // High Charity
            {"08a_deltacliffs",   214000},  // Uprising
            {"08b_deltacontrol",  215000},  // The Great Journey
            // H3 (halo3.dll)
            {"010_jungle",   301000},  // Sierra 117
            {"020_base",     302000},  // Crow's Nest
            {"030_outskirts",303000},  // Tsavo Highway
            {"040_voi",      304000},  // The Storm
            {"050_floodvoi", 305000},  // Floodgate
            {"070_waste",    306000},  // The Ark
            {"100_citadel",  307000},  // The Covenant
            {"110_hc",       308000},  // Cortana
            {"120_halo",     309000},  // Halo
            // Reach (haloreach.dll)
            {"m05", 501000},  // Noble Actual
            {"m10", 502000},  // Winter Contingency
            {"m20", 503000},  // ONI: Sword Base
            {"m30", 504000},  // Nightfall
            {"m35", 505000},  // Tip of the Spear
            {"m45", 506000},  // Long Night of Solace
            {"m50", 507000},  // Exodus
            {"m52", 508000},  // New Alexandria
            {"m60", 509000},  // The Package
            {"m70", 510000},  // The Pillar of Autumn
            // H4 (halo4.dll)
            {"m10_crash",      601000},  // Dawn
            {"m020",           602000},  // Requiem
            {"m30_cryptum",    603000},  // Forerunner
            {"m40_invasion",   604000},  // Reclaimer
            {"m60_rescue",     605000},  // Infinity
            {"m70_liftoff",    606000},  // Shutdown
            {"m80_delta",      607000},  // Composer
            {"m90_sacrifice",  608000},  // Midnight
        };
        return map;
    }

    // For logging only — reverse mapping from ID to human name.
    inline std::string GetMissionDisplayName(int64_t id) {
        static const std::unordered_map<int64_t, std::string> names = {
            // CE
            {101000, "Pillar of Autumn"},
            {102000, "Halo"},
            {103000, "Truth and Reconciliation"},
            {104000, "The Silent Cartographer"},
            {105000, "Assault on the Control Room"},
            {106000, "343 Guilty Spark"},
            {107000, "The Library"},
            {108000, "Two Betrayals"},
            {109000, "Keyes"},
            {110000, "The Maw"},
            // H2A
            {201000, "The Heretic"},
            {202000, "The Armory"},
            {203000, "Cairo Station"},
            {204000, "Outskirts"},
            {205000, "Metropolis"},
            {206000, "The Arbiter"},
            {207000, "The Oracle"},
            {208000, "Delta Halo"},
            {209000, "Regret"},
            {210000, "Sacred Icon"},
            {211000, "Quarantine Zone"},
            {212000, "Gravemind"},
            {213000, "High Charity"},
            {214000, "Uprising"},
            {215000, "The Great Journey"},
            // H3
            {301000, "Sierra 117"},
            {302000, "Crow's Nest"},
            {303000, "Tsavo Highway"},
            {304000, "The Storm"},
            {305000, "Floodgate"},
            {306000, "The Ark"},
            {307000, "The Covenant"},
            {308000, "Cortana"},
            {309000, "Halo (H3)"},
            // Reach
            {501000, "Noble Actual"},
            {502000, "Winter Contingency"},
            {503000, "ONI: Sword Base"},
            {504000, "Nightfall"},
            {505000, "Tip of the Spear"},
            {506000, "Long Night of Solace"},
            {507000, "Exodus"},
            {508000, "New Alexandria"},
            {509000, "The Package"},
            {510000, "The Pillar of Autumn (Reach)"},
            // H4
            {601000, "Dawn"},
            {602000, "Requiem"},
            {603000, "Forerunner"},
            {604000, "Reclaimer"},
            {605000, "Infinity"},
            {606000, "Shutdown"},
            {607000, "Composer"},
            {608000, "Midnight"},
        };
        auto it = names.find(id);
        return it != names.end() ? it->second : ("id:" + std::to_string(id));
    }

}  // namespace haloap
