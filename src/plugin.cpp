#include "logger.h"

#include "Lockpicking.h"
#include "Settings.h"

void OnMessage(SKSE::MessagingInterface::Message* a_message) {
    if (!a_message) {
        return;
    }

    if (a_message->type == SKSE::MessagingInterface::kDataLoaded) {
        LPR::Lockpicking::OnDataLoaded();
    }
}

SKSEPluginLoad(const SKSE::LoadInterface* a_skse) {
    SetupLog();
    SKSE::Init(a_skse);

    LPR::Settings::GetSingleton()->Load();

    LPR::Lockpicking::Install();

    SKSE::GetMessagingInterface()->RegisterListener(OnMessage);

    return true;
}
