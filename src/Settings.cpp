#include "Settings.h"

#include <ClibUtil/simpleINI.hpp>
#include <charconv>
#include <format>

namespace LPR {
    namespace {
        constexpr auto kPath = "Data/SKSE/Plugins/LockPickingRedone.ini";
        constexpr auto kPerkSection = "Perks";
        constexpr auto kPlugin = "LockPickingRedone.esp";
        constexpr RE::FormID kFirstExpertiseList = 0x000800;

        constexpr int kOptimal[5]{ 2, 4, 6, 8, 10 };

        constexpr int kPicksBaseOptimal = 1;
        constexpr int kPicksScaleOptimal = 1;

        template <class T>
        bool Parse(std::string_view a_text, T& a_out, int a_base = 10) {
            const auto* end = a_text.data() + a_text.size();
            std::from_chars_result result{};
            if constexpr (std::is_floating_point_v<T>) {
                result = std::from_chars(a_text.data(), end, a_out);
            } else {
                result = std::from_chars(a_text.data(), end, a_out, a_base);
            }
            return result.ec == std::errc{} && result.ptr == end;
        }

        template <class T>
        void Require(const CSimpleIniA& a_ini, T& a_out, const char* a_section, const char* a_key) {
            const auto* text = a_ini.GetValue(a_section, a_key, nullptr);
            if (!text) {
                SKSE::stl::report_and_fail(std::format("Lock Picking Redone: [{}] {} is missing from {}.", a_section, a_key, kPath));
            }

            if (!Parse(clib_util::string::trim_copy(text), a_out)) {
                SKSE::stl::report_and_fail(std::format("Lock Picking Redone: [{}] {} = {} in {} is not a number.", a_section, a_key, text, kPath));
            }
        }

        RE::BGSPerk* LookupPerk(std::string_view a_key) {
            const auto sep = a_key.find('~');
            if (sep == std::string_view::npos) {
                return nullptr;
            }

            RE::FormID id{ 0 };
            if (!Parse(a_key.substr(0, sep), id, 16)) {
                return nullptr;
            }

            return RE::TESDataHandler::GetSingleton()->LookupForm<RE::BGSPerk>(id, a_key.substr(sep + 1));
        }
    }

    Settings* Settings::GetSingleton() {
        static Settings singleton;
        return &singleton;
    }

    void Settings::Load() {
        CSimpleIniA ini;
        ini.SetUnicode();
        if (ini.LoadFile(kPath) < 0) {
            SKSE::stl::report_and_fail(std::format("Lock Picking Redone: {} could not be read. Reinstall the mod.", kPath));
        }

        Require(ini, minimum[0], "Expertise", "iMinimumNovice");
        Require(ini, minimum[1], "Expertise", "iMinimumApprentice");
        Require(ini, minimum[2], "Expertise", "iMinimumAdept");
        Require(ini, minimum[3], "Expertise", "iMinimumExpert");
        Require(ini, minimum[4], "Expertise", "iMinimumMaster");

        Require(ini, followerPicksBase, "Follower", "iPicksBase");
        Require(ini, followerPicksScale, "Follower", "iPicksScale");
        Require(ini, followerMaxDistance, "Follower", "fMaxDistance");
        Require(ini, followerSkillPerExpertise, "Follower", "iSkillPerExpertise");

        if (!ini.GetSection(kPerkSection)) {
            SKSE::stl::report_and_fail(std::format("Lock Picking Redone: [{}] is missing from {}.", kPerkSection, kPath));
        }

        _perkKeys.clear();

        CSimpleIniA::TNamesDepend keys;
        ini.GetAllKeys(kPerkSection, keys);
        for (const auto& key : keys) {
            const auto* text = ini.GetValue(kPerkSection, key.pItem, nullptr);

            int value{ 0 };
            if (!Parse(clib_util::string::trim_copy(text), value)) {
                logger::warn("Skipped perk {}: {} is not a number", key.pItem, text);
                continue;
            }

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
                logger::warn("Skipped perk {}: not found in the load order", key);
            }
        }

        auto* handler = RE::TESDataHandler::GetSingleton();
        for (int value = 1; value <= 10; ++value) {
            const auto id = static_cast<RE::FormID>(kFirstExpertiseList + value - 1);
            auto* list = handler->LookupForm<RE::BGSListForm>(id, kPlugin);
            if (!list) {
                SKSE::stl::report_and_fail(std::format("Lock Picking Redone: expertise list {:03X} is missing from {}. Reinstall the mod.", id, kPlugin));
            }
            _lists.emplace_back(list, value);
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
