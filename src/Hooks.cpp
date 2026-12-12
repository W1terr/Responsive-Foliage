#include "Hooks.h"

#include "Flora.h"
#include "Sounds.h"
#include "Snow.h"

namespace Hooks
{
	namespace
	{
		// once per frame on the main thread, while the game runs (not in paused menus); Actor::Update, VR has two more
		// virtual functions before it
		struct PlayerUpdate
		{
			static void thunk(RE::PlayerCharacter* a_this, float a_delta)
			{
				func(a_this, a_delta);
				Flora::Update(a_delta);
				Snow::Update(a_delta);
				Sounds::Update(a_delta);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdate::func = player.write_vfunc(REL::Module::IsVR() ? 0xAF : 0xAD, PlayerUpdate::thunk);
		logs::info("hooked the player update ({})", REL::Module::IsVR() ? "Skyrim VR" : REL::Module::IsSE() ? "Skyrim SE" : "Skyrim AE");
	}
}
