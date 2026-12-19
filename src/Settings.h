#pragma once

// Data/SKSE/Plugins/ResponsiveFoliage_User.json: the menu's settings. The mod doesn't ship this file (defaults are in
// the code), so under Mod Organizer 2 it lands in overwrite.
namespace Settings
{
	// what kind of plant a base object is, told from its form type, model path words and size (no list of models)
	enum Kind : std::size_t
	{
		kBushes,   // shrubs, bushes, thickets, juniper
		kTrees,    // saplings and small trees
		kPlants,   // ferns, flowers, reeds and other small plants
		kHarvest,  // plants you can pick (alchemy plants, crops)
		kOther,    // other flora the game files call trees
		kHanging,  // hanging moss, vines and roots: swing from their top
		kIvy,      // ivy on walls: its leaves lift off the wall where brushed
		kKinds
	};

	inline constexpr std::array<const char*, kKinds> kKindNames{ "Bushes and shrubs", "Young trees", "Ferns and small plants",
		"Harvestable plants", "Other flora", "Hanging vines and roots", "Ivy on walls" };

	struct KindSettings
	{
		bool  enabled{ true };
		float strength{ 0.5f };  // times the kind's lean

		bool operator==(const KindSettings&) const = default;
	};

	struct Values
	{
		bool enabled{ true };

		std::array<KindSettings, kKinds> kinds{};

		float parting{ 1.0f };        // branch parting: how far branches are pushed aside around a body (0: off)
		float partingWidth{ 1.0f };   // size of the parted area around a body
		int   maxBranchPlants{ 16 };  // plants parted at once (each gets its own vertex buffer while touched)
		float particles{ 1.0f };      // bits of leaves/petals knocked off while walking through (0: off)
		float particleLife{ 3.0f };   // seconds a bit lives
		float particleSize{ 0.7f };   // times the leaf or petal it was copied from
		float snow{ 1.0f };           // snow shaken off snowy branches walking through them (0: off)
		bool  sounds{ true };         // any sound at all
		float leafSounds{ 0.35f };    // leaf rustle walking through any plant (0: off)
		float branchSounds{ 0.7f };   // branch cracks walking through bushes and trees (0: off)
		float reach{ 1.0f };          // detection area around a plant, times its size
		float movement{ 1.0f };       // how much the walking direction turns the lean (0: only away from the body)

		bool  horse{ true };       // the horse you ride
		bool  npcs{ true };        // people
		bool  creatures{ true };   // animals and monsters
		int   maxActors{ 8 };      // nearest NPCs and creatures
		float actorRange{ 2000.0f };
		bool  deadBodies{ true };  // bodies lying in plants keep them pressed down

		bool  swings{ true };        // weapon swings near plants shake their branches a little
		bool  shouts{ true };        // shouts too, farther
		float gustStrength{ 2.0f };  // how much swings and shouts move the branches
		bool  spells{ true };         // spells flying past plants or bursting near them move the branches, bits fly
		float spellStrength{ 1.0f };  // how much
		bool  arrows{ true };         // arrows and bolts flying through plants or landing in them, the same, lighter
		bool  dragons{ true };        // dragons' wing beats, landings, breath and shouts

		// walking through tall bushes and branches (the body in them above the hips): you slow down a little, and with
		// your weapon sheathed you hunch and part them: an arm shields your face under branches, the hands push bushes
		// aside (Meshes\ResponsiveFoliage\Animations\branches.hkx, plants.hkx)
		bool  pushAnimation{ true };
		float slowdown{ 0.15f };        // share of your speed lost, weapon sheathed
		float combatSlowdown{ 0.05f };  // weapon or spell out, or in a fight

		float maxTreeHeight{ 1000.0f };  // taller trees never bend
		bool  bigTrees{ true };          // taller trees still part their low branches (no lean)
		float maxWidth{ 450.0f };        // wider bushes and plants don't lean, only part branches

		bool debugLog{ false };
		bool perfMonitor{ false };  // a small readout on the screen: what the mod costs per frame

		// plants left alone, picked on the Nearby plants page: "<plugin>|<form id in it, hex>"
		std::vector<std::string> ignoredRefs;   // that one plant
		std::vector<std::string> ignoredBases;  // every plant of that object

		std::string language{ "auto" };  // Lang ids, "auto" = the game's

		bool operator==(const Values&) const = default;
	};

	void        Load();
	void        Save();  // only writes when something changed
	Values&     Get();   // lock first
	std::mutex& Lock();
	Values      Copy();
	std::uint32_t Revision();  // changes with every save
	std::filesystem::path Path();
}
