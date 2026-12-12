#include "Flora.h"
#include "Hooks.h"
#include "Menu.h"
#include "Settings.h"
#include "Snow.h"
#include "Sounds.h"

namespace
{
	void OnMessage(SKSE::MessagingInterface::Message* a_msg)
	{
		switch (a_msg->type) {
		case SKSE::MessagingInterface::kDataLoaded:
			Flora::Init();
			Snow::Init();
			Sounds::Init();
			Menu::Register();
			break;
		case SKSE::MessagingInterface::kPreLoadGame:
		case SKSE::MessagingInterface::kNewGame:
			Flora::Clear();
			Snow::Clear();
			break;
		default:
			break;
		}
	}
}

SKSE_PLUGIN_LOAD(const SKSE::LoadInterface* a_skse)
{
	SKSE::Init(a_skse);
	logs::info("Responsive Foliage {} loading, game {}", SKSE::PluginDeclaration::GetSingleton()->GetVersion().string(),
		REL::Module::get().version().string());
	Settings::Load();
	Hooks::Install();
	SKSE::GetMessagingInterface()->RegisterListener(OnMessage);
	return true;
}
