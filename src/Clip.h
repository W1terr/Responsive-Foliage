#pragma once

// The walk-through animations, read and played by the plugin itself (Skyrim SE Havok packfiles, made on the vanilla
// skeleton or XPMSE: bones past the vanilla 99 are ignored), so no behavior patch is needed:
//   Data\Meshes\ResponsiveFoliage\Animations\branches.hkx  tree branches and hanging vines: an arm shields the face. It
//       is made with the left arm up; the plugin mirrors it (left and right swapped) for branches on your right.
//   Data\Meshes\ResponsiveFoliage\Animations\plants.hkx    tall bushes and other plants: the hands push them aside low
// Each is a walk cycle: its upper body (spine, neck, head, arms, hands, fingers) is put on the player over the game's
// own pose; the legs stay the game's (your walk or run, from any animation mod). They are kept in step with your legs:
// where a clip's left foot passes the right one is matched to where yours does, and it plays at the pace of your steps.
// Markers "LoopStart" / "LoopEnd": the part played over and over (none: the whole clip). One file missing: the other
// plays for everything.
namespace Clip
{
	enum Kind : std::uint8_t
	{
		kBranches,
		kPlants,
		kKinds
	};
	inline constexpr std::array<const char*, kKinds> kPaths{
		"Data/Meshes/ResponsiveFoliage/Animations/branches.hkx",
		"Data/Meshes/ResponsiveFoliage/Animations/plants.hkx"
	};

	// how much of each is on: shares, adding up to 1 (moved over smoothly when you go from one kind of foliage to another)
	struct Mix
	{
		float branches{ 0.0f };  // as made: the left arm up
		float mirrored{ 0.0f };  // mirrored: the right arm up
		float plants{ 1.0f };
	};

	void  Load();        // once, after the data loaded
	bool  Ready();       // a file loaded
	float LoopLength();  // seconds

	// every frame while you may walk through bushes (before Apply), on the 3rd person skeleton the game just animated:
	// reads where your feet are in your step and moves the clips on; a_paceFallback = clip speed to play at while your
	// steps can't be read (just started, standing, strafing); a_shown = how much of the clips is on the body now (when
	// nothing is shown they jump straight into step instead of catching up)
	void Step(RE::NiAVObject* a_root, float a_dt, float a_paceFallback, float a_shown);
	void ResetSteps();  // you stopped walking through: the next time starts unlocked

	// the clips' upper body at their current time, mixed as a_mix, a_weight (0..1) of it over the game's pose; a_leftArm
	// false leaves the left arm to the game (a torch in that hand)
	void Apply(RE::NiAVObject* a_root, float a_weight, bool a_leftArm, const Mix& a_mix);
	void Release();  // every bone back the way the game left it

	std::string StepInfo();  // for the debug log
}
