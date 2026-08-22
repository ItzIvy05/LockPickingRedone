#pragma once

#include <string>
#include <utility>
#include <vector>

namespace LPR {
    class Settings {
    public:
        static Settings* GetSingleton();

        void Load();
        void ResolveForms();

        [[nodiscard]] int Minimum(int a_lockClass) const;
        [[nodiscard]] int Optimal(int a_lockClass) const;
        [[nodiscard]] int PerkExpertise(RE::Actor* a_actor) const;
        [[nodiscard]] int ListExpertise(RE::Actor* a_actor) const;
        [[nodiscard]] int FollowerPicks(int a_lockClass, bool a_optimal) const;

        int minimum[5]{ 1, 3, 5, 7, 9 };

        int followerPicksBase{ 2 };
        int followerPicksScale{ 2 };
        float followerMaxDistance{ 1024.0f };
        int followerSkillPerExpertise{ 10 };

    private:
        std::vector<std::pair<std::string, int>> _perkKeys;
        std::vector<std::pair<RE::BGSPerk*, int>> _perks;
        std::vector<std::pair<RE::BGSListForm*, int>> _lists;
    };
}
