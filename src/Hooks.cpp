#include "Hooks.h"

#include "Flora.h"
#include "Perf.h"
#include "Sounds.h"
#include "Snow.h"
#include "Thicket.h"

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
				{
					Perf::Timer timer(Perf::kPlants);
					Flora::Update(a_delta);
				}
				{
					Perf::Timer timer(Perf::kEffects);
					Snow::Update(a_delta);
					Sounds::Update(a_delta);
					Thicket::Update(a_delta);
				}
				Perf::EndFrame();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// the player's movement for this frame (a_displacement: where the walk or run takes you, world units); walking
		// through tall bushes takes a little of it away (only across the ground: falling and jumping stay as they are)
		struct PlayerMove
		{
			static RE::bhkCharacterController* thunk(RE::PlayerCharacter* a_this, float a_delta, const RE::NiPoint3& a_displacement)
			{
				const float keep = Thicket::SpeedFactor();
				if (keep >= 0.9995f) {
					return func(a_this, a_delta, a_displacement);
				}
				RE::NiPoint3 slowed = a_displacement;
				slowed.x *= keep;
				slowed.y *= keep;
				const float asked = std::sqrt(a_displacement.x * a_displacement.x + a_displacement.y * a_displacement.y);
				Thicket::Moved(asked, asked * keep);
				return func(a_this, a_delta, slowed);
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};

		// The player's 3D update (SE 39446 / AE 40522) animates and updates the 3rd person body, then calls
		// NiAVObject::Update on the 1st person skeleton (+0xD7, this call). The walk-through layer goes on right after
		// it. Other mods (Improved Camera, Item Inspection, Cat Carry) hook the same call; the hooks chain.
		struct PlayerSkeletonsUpdate
		{
			static void thunk(RE::NiAVObject* a_object, RE::NiUpdateData* a_data)
			{
				func(a_object, a_data);
				Thicket::Pose();
			}
			static inline REL::Relocation<decltype(thunk)> func;
		};
	}

	void Install()
	{
		REL::Relocation<std::uintptr_t> player{ RE::VTABLE_PlayerCharacter[0] };
		PlayerUpdate::func = player.write_vfunc(REL::Module::IsVR() ? 0xAF : 0xAD, PlayerUpdate::thunk);
		PlayerMove::func = player.write_vfunc(REL::Module::IsVR() ? 0xCA : 0xC8, PlayerMove::thunk);
		if (REL::Module::IsVR()) {
			logs::info("Skyrim VR: no walk-through animation (the slowdown works)");
		} else if (const auto address = REL::RelocationID(39446, 40522).address() + 0xD7; *reinterpret_cast<const std::uint8_t*>(address) == 0xE8) {
			PlayerSkeletonsUpdate::func = SKSE::GetTrampoline().write_call<5>(address, PlayerSkeletonsUpdate::thunk);
		} else {
			logs::error("the player's skeleton update call wasn't found: walking through bushes plays no animation");
		}
		logs::info("hooked the player update ({})", REL::Module::IsVR() ? "Skyrim VR" : REL::Module::IsSE() ? "Skyrim SE" : "Skyrim AE");
	}
}
