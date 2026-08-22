#include "Lockpicking.h"
#include "Settings.h"
#include <algorithm>
#include <cmath>
#include <format>

namespace LPR::Lockpicking {
    namespace {
        constexpr RE::FormID kLockpickID = 0x0000000A;
        constexpr RE::FormID kActorTypeNPCID = 0x00013794;
        constexpr RE::FormID kLockpickIdleID = 0x000BB051;

        constexpr auto kPlugin = "LockPickingRedone.esp";
        constexpr RE::FormID kAnimQuestID = 0x00080A;

        RE::TESBoundObject* g_lockpick = nullptr;
        RE::BGSKeyword* g_actorTypeNPC = nullptr;
        constexpr std::uint32_t kAliasLockTarget = 0;
        constexpr std::uint32_t kAliasPicker = 1;

        constexpr RE::FormID kTravelPackageID = 0x00080B;

        RE::TESQuest* g_animQuest = nullptr;
        RE::TESPackage* g_travelPackage = nullptr;
        RE::TESIdleForm* g_lockpickIdle = nullptr;
        bool g_promptOpen = false;
        bool g_promptQueued = false;

        struct Pending {
            RE::ObjectRefHandle target;
            RE::ObjectRefHandle follower;
            int picks{ 0 };
        };

        const char* SafeName(RE::TESForm* a_form) {
            if (!a_form) {
                return "Someone";
            }

            if (auto* actor = a_form->As<RE::Actor>()) {
                if (auto* base = actor->GetActorBase()) {
                    const auto* baseName = base->GetName();
                    if (baseName && *baseName) {
                        return baseName;
                    }
                }
            }

            const auto* name = a_form->GetName();
            return (name && *name) ? name : "Someone";
        }

        bool ShouldBlock(RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_activator);

        template <class T>
        struct ActivateHook {
            static constexpr std::size_t kActivateIndex = 0x37;

            static bool thunk(RE::TESBoundObject* a_this, RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_activator,
                              std::uint8_t a_arg3, RE::TESBoundObject* a_object, std::int32_t a_count) {
                if (ShouldBlock(a_target, a_activator)) {
                    return false;
                }

                return func(a_this, a_target, a_activator, a_arg3, a_object, a_count);
            }

            static inline REL::Relocation<decltype(thunk)> func;

            static void Install() {
                REL::Relocation<std::uintptr_t> vtable{ T::VTABLE[0] };
                func = vtable.write_vfunc(kActivateIndex, thunk);
            }
        };

        int LockClass(RE::TESObjectREFR* a_ref) {
            switch (a_ref->GetLockLevel()) {
                case RE::LOCK_LEVEL::kVeryEasy:
                    return 1;
                case RE::LOCK_LEVEL::kEasy:
                    return 2;
                case RE::LOCK_LEVEL::kAverage:
                    return 3;
                case RE::LOCK_LEVEL::kHard:
                    return 4;
                case RE::LOCK_LEVEL::kVeryHard:
                    return 5;
                case RE::LOCK_LEVEL::kRequiresKey:
                    return 6;
                default:
                    return 0;
            }
        }

        const char* TierName(int a_lockClass) {
            switch (a_lockClass) {
                case 1:
                    return "Novice";
                case 2:
                    return "Apprentice";
                case 3:
                    return "Adept";
                case 4:
                    return "Expert";
                case 5:
                    return "Master";
                default:
                    return "Unpickable";
            }
        }

        int CountItem(RE::TESObjectREFR* a_owner, RE::TESBoundObject* a_item) {
            if (!a_owner || !a_item) {
                return 0;
            }

            auto counts = a_owner->GetInventoryCounts([a_item](RE::TESBoundObject& a_object) { return &a_object == a_item; });

            const auto it = counts.find(a_item);
            return it != counts.end() ? it->second : 0;
        }

        int Expertise(RE::Actor* a_actor) {
            if (!a_actor) {
                return 0;
            }

            const auto modifier = a_actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kLockpickingModifier);
            return static_cast<int>(std::lround(modifier)) + Settings::GetSingleton()->PerkExpertise(a_actor);
        }

        int FollowerExpertise(RE::Actor* a_actor) {
            if (!a_actor) {
                return 0;
            }

            const auto* settings = Settings::GetSingleton();

            const int assigned = settings->ListExpertise(a_actor);
            if (assigned >= 0) {
                return assigned;
            }

            int expertise = Expertise(a_actor);

            if (settings->followerSkillPerExpertise > 0) {
                const auto skill = a_actor->AsActorValueOwner()->GetActorValue(RE::ActorValue::kLockpicking);
                expertise = std::max(expertise, static_cast<int>(skill) / settings->followerSkillPerExpertise);
            }

            return expertise;
        }

        struct FollowerChoice {
            RE::Actor* actor{ nullptr };
            int expertise{ 0 };
            int cost{ 0 };
            int available{ 0 };
            bool viable{ false };
        };

        FollowerChoice ChooseFollower(RE::Actor* a_player, int a_lockClass, int a_required, int a_optimal) {
            FollowerChoice best{};

            auto* lists = RE::ProcessLists::GetSingleton();
            if (!lists || !a_player) {
                return best;
            }

            const auto* settings = Settings::GetSingleton();
            const auto origin = a_player->GetPosition();

            for (auto& handle : lists->highActorHandles) {
                const auto pointer = handle.get();
                auto* actor = pointer.get();

                if (!actor || actor == a_player || actor->IsDead() || !actor->IsPlayerTeammate()) {
                    continue;
                }

                if (g_actorTypeNPC && !actor->HasKeyword(g_actorTypeNPC)) {
                    continue;
                }

                if (actor->GetPosition().GetDistance(origin) > settings->followerMaxDistance) {
                    continue;
                }

                FollowerChoice candidate{};
                candidate.actor = actor;
                candidate.expertise = FollowerExpertise(actor);
                candidate.cost = settings->FollowerPicks(a_lockClass, candidate.expertise >= a_optimal);
                candidate.available = CountItem(actor, g_lockpick);
                candidate.viable = candidate.expertise >= a_required && candidate.available >= candidate.cost;

                logger::info("  teammate {} expertise {} picks {}/{} viable {}", SafeName(actor), candidate.expertise,
                             candidate.available, candidate.cost, candidate.viable);

                if (!best.actor) {
                    best = candidate;
                } else if (candidate.viable != best.viable) {
                    if (candidate.viable) {
                        best = candidate;
                    }
                } else if (candidate.expertise > best.expertise) {
                    best = candidate;
                }
            }

            return best;
        }

        void SetGameSetting(RE::GameSettingCollection* a_collection, const char* a_name, float a_value) {
            if (auto* setting = a_collection->GetSetting(a_name)) {
                setting->data.f = a_value;
            }
        }

        void ApplyDifficulty(int a_lockClass, int a_expertise, RE::Actor* a_player) {
            auto* collection = RE::GameSettingCollection::GetSingleton();
            if (!collection) {
                return;
            }

            const auto* settings = Settings::GetSingleton();

            constexpr float kSweetSpotAngle = 0.75f;
            constexpr float kSweetSpotMinimum = 1.0f;
            constexpr float kSweetSpotPerTier = 7.0f;

            float multiplier = kSweetSpotMinimum;
            for (int tier = a_lockClass; tier <= 5; ++tier) {
                if (a_expertise >= settings->Optimal(tier)) {
                    multiplier += kSweetSpotPerTier;
                }
            }

            constexpr float kDurability[5]{ 1.0f, 0.8f, 0.6f, 0.4f, 0.3f };

            const auto power = a_player->AsActorValueOwner()->GetActorValue(RE::ActorValue::kLockpickingPowerModifier);
            const float durability = kDurability[a_lockClass - 1] * (1.0f + power / 100.0f);

            SetGameSetting(collection, "fLockpickSkillSweetSpotBase", kSweetSpotAngle * multiplier);
            SetGameSetting(collection, "fLockpickBreakSkillBase", durability);
        }

        bool FillAlias(RE::TESQuest* a_quest, std::uint32_t a_aliasID, RE::TESObjectREFR* a_ref) {
            if (!a_quest || !a_ref) {
                return false;
            }

            RE::BGSRefAlias* alias = nullptr;
            for (auto* entry : a_quest->aliases) {
                if (entry && entry->aliasID == a_aliasID) {
                    alias = static_cast<RE::BGSRefAlias*>(entry);
                    break;
                }
            }

            if (!alias) {
                logger::warn("alias {} not found on quest", a_aliasID);
                return false;
            }

            auto* vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
            if (!vm) {
                return false;
            }

            auto* policy = vm->GetObjectHandlePolicy();
            if (!policy) {
                return false;
            }

            const auto handle = policy->GetHandleForObject(RE::BGSRefAlias::VMTYPEID, alias);

            auto* args = RE::MakeFunctionArguments(static_cast<RE::TESObjectREFR*>(a_ref));
            RE::BSTSmartPointer<RE::BSScript::IStackCallbackFunctor> callback;

            const bool sent = vm->DispatchMethodCall(handle, "ReferenceAlias", "ForceRefTo", args, callback);
            logger::info("ForceRefTo alias {} -> {}", a_aliasID, sent ? "sent" : "FAILED");

            return sent;
        }

        void SendLockpickAlarm(RE::TESObjectREFR* a_target, RE::Actor* a_thief) {
            auto* collection = RE::GameSettingCollection::GetSingleton();
            if (!collection || !a_target || !a_thief) {
                return;
            }

            RE::TESForm* owner = a_target->GetActorOwner();
            if (!owner) {
                owner = a_target->GetFactionOwner();
            }

            if (!owner) {
                if (auto* cell = a_target->GetParentCell()) {
                    owner = cell->GetActorOwner();
                    if (!owner) {
                        owner = cell->GetFactionOwner();
                    }
                }
            }

            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!owner || (player && owner == player->GetActorBase())) {
                return;
            }

            auto* trespass = collection->GetSetting("iCrimeGoldTrespass");
            auto* stealMult = collection->GetSetting("fCrimeGoldSteal");
            if (!trespass || !stealMult || stealMult->GetFloat() <= 0.0f) {
                return;
            }

            const auto gold =
                static_cast<std::int32_t>(std::ceil(static_cast<float>(trespass->GetSInt()) / stealMult->GetFloat()));
            if (gold <= 0) {
                return;
            }

            a_thief->StealAlarm(a_target, a_target->GetBaseObject(), 1, gold, owner, true);
        }

        void FollowerPicksLock(const Pending& a_pending) {
            const auto target = a_pending.target.get();
            const auto followerRef = a_pending.follower.get();
            auto* player = RE::PlayerCharacter::GetSingleton();

            if (!target || !followerRef || !player) {
                return;
            }

            auto* follower = followerRef->As<RE::Actor>();
            if (!follower || follower->IsDead() || !follower->IsPlayerTeammate()) {
                RE::DebugNotification("There is no one here to work the lock.");
                return;
            }

            auto* lock = target->GetLock();
            if (!lock || !lock->IsLocked()) {
                return;
            }

            if (a_pending.picks > 0) {
                if (CountItem(follower, g_lockpick) < a_pending.picks) {
                    RE::DebugNotification(std::format("{} has run out of lockpicks.", SafeName(follower)).c_str());
                    return;
                }

                follower->RemoveItem(g_lockpick, a_pending.picks, RE::ITEM_REMOVE_REASON::kRemove, nullptr, nullptr);
            }

            SendLockpickAlarm(target.get(), follower);

            if (g_animQuest) {
                if (!g_animQuest->IsRunning()) {
                    logger::info("quest not running, starting it: {}", g_animQuest->Start());
                }

                const bool filled = FillAlias(g_animQuest, kAliasLockTarget, target.get()) &&
                                    FillAlias(g_animQuest, kAliasPicker, follower);

                if (filled && g_travelPackage) {
                    const auto followerHandle = follower->CreateRefHandle();

                    if (auto* tasks = SKSE::GetTaskInterface()) {
                        tasks->AddTask([followerHandle]() {
                            const auto pointer = followerHandle.get();
                            auto* actor = pointer.get();
                            if (!actor) {
                                return;
                            }

                            actor->EvaluatePackage(true, false);
                            logger::info("evaluated packages for {}", SafeName(actor));
                        });
                    }

                    logger::info("{} sent to work the lock", SafeName(follower));
                    return;
                }

                logger::warn("alias fill failed, unlocking directly");
            }

            const auto from = follower->GetPosition();
            const auto to = target->GetPosition();
            follower->SetHeading(std::atan2(to.x - from.x, to.y - from.y));

            if (g_lockpickIdle) {
                if (auto* process = follower->GetActorRuntimeData().currentProcess) {
                    process->PlayIdle(follower, g_lockpickIdle, target.get());
                }
            }

            lock->SetLocked(false);
            lock->numTries = 0;

            RE::DebugNotification(std::format("{} works the lock open.", SafeName(follower)).c_str());
        }

        Pending g_pendingPrompt{};

        void PromptCallback(std::uintptr_t a_userData, std::uintptr_t a_button) {
            logger::info("Prompt answered: arg0 {} arg1 {}", a_userData, a_button);

            g_promptOpen = false;

            const auto pending = g_pendingPrompt;
            g_pendingPrompt = {};

            if (a_userData != 0 || a_button != 0) {
                return;
            }

            if (auto* tasks = SKSE::GetTaskInterface()) {
                tasks->AddTask([pending]() { FollowerPicksLock(pending); });
            }
        }

        void Prompt(const Pending& a_pending, std::string a_text) {
            auto* tasks = SKSE::GetTaskInterface();
            if (!tasks) {
                return;
            }

            g_promptQueued = true;
            g_pendingPrompt = a_pending;

            tasks->AddTask([text = std::move(a_text)]() {
                using CreateMessage_t = void (*)(const char*, void*, std::uint32_t, std::uint32_t, std::uint32_t,
                                                 const char*, const char*, const char*);
                static REL::Relocation<CreateMessage_t> createMessage{ RELOCATION_ID(51420, 52269) };

                g_promptOpen = true;
                g_promptQueued = false;

                createMessage(text.c_str(), reinterpret_cast<void*>(&PromptCallback), 0, 4, 10, "Yes", "No", nullptr);
            });
        }

        bool ShouldBlock(RE::TESObjectREFR* a_target, RE::TESObjectREFR* a_activator) {
            auto* player = RE::PlayerCharacter::GetSingleton();
            if (!player || !a_target || a_activator != player) {
                return false;
            }

            auto* base = a_target->GetBaseObject();
            if (!base || (!base->Is(RE::FormType::Door) && !base->Is(RE::FormType::Container))) {
                return false;
            }

            auto* lock = a_target->GetLock();
            if (!lock || !lock->IsLocked()) {
                return false;
            }

            if (lock->key && CountItem(player, lock->key) > 0) {
                return false;
            }

            const auto* settings = Settings::GetSingleton();
            const int lockClass = LockClass(a_target);

            logger::info("Player activated locked {} (class {})", SafeName(base), lockClass);

            if (lockClass < 1 || lockClass > 5) {
                return false;
            }

            if (g_promptQueued) {
                return true;
            }

            if (g_promptOpen) {
                auto* ui = RE::UI::GetSingleton();
                if (ui && ui->IsMenuOpen("MessageBoxMenu")) {
                    return true;
                }
                g_promptOpen = false;
            }

            const int required = settings->Minimum(lockClass);
            const int optimal = settings->Optimal(lockClass);
            const int expertise = Expertise(player);
            const int playerPicks = CountItem(player, g_lockpick);
            const bool playerCanPick = expertise >= required;

            if (playerCanPick) {
                ApplyDifficulty(lockClass, expertise, player);

                if (playerPicks > 0) {
                    return false;
                }
            }

            const auto choice = ChooseFollower(player, lockClass, required, optimal);
            const bool followerCanPick = choice.actor && choice.expertise >= required;

            if (choice.viable) {
                Pending pending{};
                pending.target = a_target->CreateRefHandle();
                pending.follower = choice.actor->CreateRefHandle();
                pending.picks = choice.cost;

                if (playerCanPick) {
                    Prompt(pending, std::format("You have nothing left to pick with.\n\n{} can open this {} lock for "
                                                "{} lockpicks. Let them?",
                                                SafeName(choice.actor), TierName(lockClass), choice.cost));
                } else {
                    Prompt(pending,
                           std::format("A {} lock needs {} lockpicking expertise to make sense of, and yours is "
                                       "{}.\n\n{} reckons they can work it open for {} lockpicks. Let them?",
                                       TierName(lockClass), required, expertise, SafeName(choice.actor), choice.cost));
                }

                return true;
            }

            if (playerCanPick) {
                return false;
            }

            if (followerCanPick) {
                const auto* name = SafeName(choice.actor);

                RE::DebugMessageBox(
                    std::format("A {} lock needs {} lockpicking expertise to make sense of, and yours is {}.\n\n{} "
                                "could open it, but that would take {} lockpicks and {} is carrying {}. Trade some "
                                "across and ask again.",
                                TierName(lockClass), required, expertise, name, choice.cost, name, choice.available)
                        .c_str());
                return true;
            }

            RE::DebugMessageBox(std::format("You turn the pick over in the mechanism and get nowhere. A {} lock needs "
                                            "{} lockpicking expertise, and yours is {}.",
                                            TierName(lockClass), required, expertise)
                                    .c_str());
            return true;
        }

    }

    void Install() {
        ActivateHook<RE::TESObjectDOOR>::Install();
        ActivateHook<RE::TESObjectCONT>::Install();

        logger::info("Installed Activate vfunc hooks for doors and containers");
    }

    void OnDataLoaded() {
        Settings::GetSingleton()->ResolveForms();

        g_lockpick = RE::TESForm::LookupByID<RE::TESBoundObject>(kLockpickID);
        g_actorTypeNPC = RE::TESForm::LookupByID<RE::BGSKeyword>(kActorTypeNPCID);
        g_lockpickIdle = RE::TESForm::LookupByID<RE::TESIdleForm>(kLockpickIdleID);

        if (auto* handler = RE::TESDataHandler::GetSingleton()) {
            g_animQuest = handler->LookupForm<RE::TESQuest>(kAnimQuestID, kPlugin);
            g_travelPackage = handler->LookupForm<RE::TESPackage>(kTravelPackageID, kPlugin);
        }

        logger::info("quest {} travel package {}", g_animQuest ? "ok" : "MISSING",
                     g_travelPackage ? "ok" : "MISSING");

        if (auto* collection = RE::GameSettingCollection::GetSingleton()) {
            SetGameSetting(collection, "fLockpickSkillSweetSpotMult", 0.0f);
            SetGameSetting(collection, "fLockpickBreakSkillMult", 0.0f);
            SetGameSetting(collection, "fLockpickBreakNovice", 1.0f);
            SetGameSetting(collection, "fLockpickBreakApprentice", 1.0f);
            SetGameSetting(collection, "fLockpickBreakAdept", 1.0f);
            SetGameSetting(collection, "fLockpickBreakExpert", 1.0f);
            SetGameSetting(collection, "fLockpickBreakMaster", 1.0f);
        }

        logger::info("Data loaded, lockpick form {}", g_lockpick ? "resolved" : "missing");
    }
}
