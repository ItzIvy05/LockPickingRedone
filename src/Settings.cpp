#include "Settings.h"

#include <ClibUtil/simpleINI.hpp>

namespace LPR {
    namespace {
        constexpr auto kPath = "Data/SKSE/Plugins/LockPickingRedone.ini";
        constexpr auto kPerkSection = "Perks";
        constexpr auto kPlugin = "LockPickingRedone.esp";
        constexpr RE::FormID kFirstExpertiseList = 0x000800;

        constexpr int kOptimal[5]{ 2, 4, 6, 8, 10 };

        constexpr int kPicksBaseOptimal = 1;
        constexpr int kPicksScaleOptimal = 1;

        struct DefaultPerk {
            const char* key;
            int value;
            const char* comment;
        };

        constexpr DefaultPerk kDefaultPerks[]{
            { "000F392A~Skyrim.esm", 2, "; Novice Locks" },
            { "000BE125~Skyrim.esm", 2, "; Apprentice Locks" },
            { "000C3680~Skyrim.esm", 2, "; Adept Locks" },
            { "000C3681~Skyrim.esm", 2, "; Expert Locks" },
            { "000C3682~Skyrim.esm", 2, "; Master Locks" },
        };

        RE::BGSPerk* LookupPerk(const std::string& a_key) {
            const auto sep = a_key.find('~');
            if (sep == std::string::npos) {
                return nullptr;
            }

            RE::FormID id{ 0 };
            try {
                id = static_cast<RE::FormID>(std::stoul(a_key.substr(0, sep), nullptr, 16));
            } catch (...) {
                return nullptr;
            }

            auto* handler = RE::TESDataHandler::GetSingleton();
            return handler ? handler->LookupForm<RE::BGSPerk>(id, a_key.substr(sep + 1)) : nullptr;
        }
    }

    Settings* Settings::GetSingleton() {
        static Settings singleton;
        return &singleton;
    }

    void Settings::Load() {
        CSimpleIniA ini;
        ini.SetUnicode();
        ini.LoadFile(kPath);

        clib_util::ini::get_value(ini, minimum[0], "Expertise", "iMinimumNovice", ";Expertise needed to attempt a lock of this tier.");
        clib_util::ini::get_value(ini, minimum[1], "Expertise", "iMinimumApprentice", nullptr);
        clib_util::ini::get_value(ini, minimum[2], "Expertise", "iMinimumAdept", nullptr);
        clib_util::ini::get_value(ini, minimum[3], "Expertise", "iMinimumExpert", nullptr);
        clib_util::ini::get_value(ini, minimum[4], "Expertise", "iMinimumMaster", nullptr);

        clib_util::ini::get_value(ini, followerPicksBase, "Follower", "iPicksBase", ";Picks a follower spends: base + scale * lock tier.");
        clib_util::ini::get_value(ini, followerPicksScale, "Follower", "iPicksScale", nullptr);
        clib_util::ini::get_value(ini, followerMaxDistance, "Follower", "fMaxDistance", ";Followers further away than this are ignored.");
        clib_util::ini::get_value(ini, followerSkillPerExpertise, "Follower", "iSkillPerExpertise", ";No vanilla NPC owns a lockpicking perk, so a follower's expertise is their Lockpicking skill divided by this. Their perks win if higher. Set 0 to require perks.");

        _perkKeys.clear();

        if (!ini.GetSection(kPerkSection)) {
            for (const auto& entry : kDefaultPerks) {
                ini.SetLongValue(kPerkSection, entry.key, entry.value, entry.comment);
            }
        }

        ini.SaveFile(kPath);

        CSimpleIniA::TNamesDepend keys;
        ini.GetAllKeys(kPerkSection, keys);
        for (const auto& key : keys) {
            const auto value = static_cast<int>(ini.GetLongValue(kPerkSection, key.pItem, 0));
            if (value != 0) {
                _perkKeys.emplace_back(key.pItem, value);
            }
        }

        logger::info("Loaded {} perk entries", _perkKeys.size());
    }

    void Settings::ResolveForms() {
        _perks.clear();
        _lists.clear();

        for (const auto& [key, value] : _perkKeys) {
            if (auto* perk = LookupPerk(key)) {
                _perks.emplace_back(perk, value);
            } else {
                logger::warn("Could not resolve perk {}", key);
            }
        }

        auto* handler = RE::TESDataHandler::GetSingleton();
        for (int value = 1; value <= 10; ++value) {
            const auto id = static_cast<RE::FormID>(kFirstExpertiseList + value - 1);
            if (auto* list = handler ? handler->LookupForm<RE::BGSListForm>(id, kPlugin) : nullptr) {
                _lists.emplace_back(list, value);
            }
        }

        logger::info("Resolved {} of {} perks, {} expertise lists", _perks.size(), _perkKeys.size(), _lists.size());
    }

    int Settings::Minimum(int a_lockClass) const {
        return (a_lockClass >= 1 && a_lockClass <= 5) ? minimum[a_lockClass - 1] : 0;
    }

    int Settings::Optimal(int a_lockClass) const {
        return (a_lockClass >= 1 && a_lockClass <= 5) ? kOptimal[a_lockClass - 1] : 0;
    }

    int Settings::PerkExpertise(RE::Actor* a_actor) const {
        if (!a_actor) {
            return 0;
        }

        auto* base = a_actor->GetActorBase();

        int total = 0;
        for (const auto& [perk, value] : _perks) {
            bool owned = a_actor->HasPerk(perk);

            if (!owned && base && base->perks) {
                for (std::uint32_t i = 0; i < base->perkCount; ++i) {
                    if (base->perks[i].perk == perk) {
                        owned = true;
                        break;
                    }
                }
            }

            if (owned) {
                total += value;
            }
        }

        return total;
    }

    int Settings::ListExpertise(RE::Actor* a_actor) const {
        if (!a_actor) {
            return -1;
        }

        auto* base = a_actor->GetActorBase();
        int best = -1;

        for (const auto& [list, value] : _lists) {
            if (value > best && (list->HasForm(a_actor) || (base && list->HasForm(base)))) {
                best = value;
            }
        }

        return best;
    }

    int Settings::FollowerPicks(int a_lockClass, bool a_optimal) const {
        if (a_lockClass < 1 || a_lockClass > 5) {
            return 0;
        }

        const int base = a_optimal ? kPicksBaseOptimal : followerPicksBase;
        const int scale = a_optimal ? kPicksScaleOptimal : followerPicksScale;

        return base + scale * a_lockClass;
    }
}
