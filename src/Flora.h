#pragma once

#include "Settings.h"

// Plants near you and NPCs lean away from whoever walks through them and spring back after. No mesh changes: the
// plant's root node gets a lean (a shear that keeps the base on the ground, or a tilt) in memory, collision untouched.
namespace Flora
{
	void Init();               // after the data loaded
	void Update(float a_dt);   // every frame, main thread
	void Clear();              // before a load: every plant back to how it stood

	struct Status
	{
		int nearby{ 0 };   // plants someone could touch now
		int bending{ 0 };  // plants leaning or springing back
		int movers{ 0 };   // you, your horse, NPCs that push plants
		int branches{ 0 };  // plants with parted branches (own vertex buffers)
		bool noCpuCopies{ false };  // some mesh couldn't be parted
		std::array<int, Settings::kKinds> kinds{};  // nearby plants per kind
	};
	Status GetStatus();  // any thread
}
