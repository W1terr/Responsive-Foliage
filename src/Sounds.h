#pragma once

// Sounds of walking through plants: a leaf rustle (the files from Responsive Grounds) for every plant, and a branch
// crack now and then in bushes and trees. No plugin: the sound descriptors are made at runtime, copies of a vanilla
// physics sound (its category, so the game's effects volume applies, and its 3D falloff) playing the mod's own files
// (Sound\fx\ResponsiveFoliage).
namespace Sounds
{
	enum class Sound
	{
		kLeaves,
		kBranch
	};

	void Init();  // after the data loaded
	void Play(Sound a_sound, const RE::NiPoint3& a_position, float a_volume);  // main thread
	void Update(float a_delta);                                                 // main thread, every frame
}
