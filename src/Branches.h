#pragma once

// Branch parting: the vertices of a plant's meshes are pushed away from the bodies in it, so branches part around you
// in several directions at once (a bush splits around your legs) instead of the whole plant leaning one way.
//
// Plant meshes share one vertex buffer between every copy of the model, so a touched plant gets its own: the engine
// keeps a CPU copy of each mesh's vertices (BSGraphics::TriShape::rawVertexData); we move the positions in a private
// copy, upload it as a new vertex buffer (ID3D11Device::CreateBuffer, safe from any thread) and point only this plant's
// geometry at a private TriShape that uses it. When the plant stands still again the geometry gets its shared TriShape
// back. Retired buffers are released a few frames later, after the GPU and render jobs are done with them.
//
// Each branch bends as a whole from where it grows out (a bark branch from the trunk, an arm of a fern from its middle),
// and the leaves on a branch move with it, so nothing looks broken. Animated (skinned) plants are drawn by a copy that
// follows their wind bones on the CPU, so they keep swaying and the swap can't be seen.
namespace Branches
{
	// one body touching the plant, in world space
	struct Contact
	{
		RE::NiPoint3 feet;            // bottom of the body (its middle)
		float        radius{ 20.0f };
		RE::NiPoint2 axis{ 0.0f, 1.0f };  // long bodies (horses, wolves): a capsule along this (unit, world) ...
		float        half{ 0.0f };        // ... reaching this far either way from feet; 0 = round
		float        height{ 128.0f };
		RE::NiPoint2 drag;            // walking direction x how much it drags branches along (0..1)
		RE::NiPoint2 vel;             // world velocity (knocks bits off)
		float        amount{ 0.0f };  // 1 = pushed fully aside, springs back through 0 (negative = swinging past)

		// a gust (a weapon swing or a shout nearby) instead of a body: every branch between feet.z and feet.z + height
		// tilts toward drag (unit) by amount radians, whatever its length (a small, even sway)
		bool  gust{ false };
		float burst{ 0.0f };  // bits to knock off right now (gusts)
	};

	class Plant;
	struct PlantDeleter
	{
		void operator()(Plant* a_plant) const;  // gives the meshes their shared data back first
	};
	using PlantPtr = std::unique_ptr<Plant, PlantDeleter>;

	// the meshes of a plant's 3D that can be deformed (plain triangle shapes, not skinned, with a CPU vertex copy);
	// nullptr if none. a_rootRest = the root's world transform without any lean of ours.
	// a_bits: small pieces may fall off; a_wall: ivy on a wall (each leaf lifts off the wall about its top instead of
	// being pushed aside, which would push it into the wall); a_tree: a tree (its solid meshes are bark: the trunk stays)
	// a_blades: a tuft of grass: if its meshes are cards standing on the ground, each bends over from its own foot
	PlantPtr Attach(RE::NiAVObject* a_root, const RE::NiTransform& a_rootRest, bool a_bits, bool a_wall = false, bool a_tree = false,
		bool a_blades = false);

	// Meadows: many tufts of grass and flowers merged into a few big meshes (Grass Of The Cities' pre-baked sections). They
	// are cut into tiles, each parted like a plant of its own (grass by squares, flowers cluster by cluster)
	struct Tile
	{
		RE::NiPoint3 min;  // its box, in the root's space
		RE::NiPoint3 max;
		bool         grass{ true };  // else a cluster of flowers
	};
	enum class TileState
	{
		kNone,     // not a meadow
		kPending,  // being cut up in the background: ask again
		kReady
	};
	TileState TilesOf(RE::NiAVObject* a_root, std::span<const Tile>& a_out);
	PlantPtr  AttachTile(RE::NiAVObject* a_root, const RE::NiTransform& a_rootRest, std::size_t a_tile);
	// a gust, or flowers leaning away from someone: the tile's copies tilt by a_lean (sine of the angle, world) about its
	// ground; {} = upright
	void Sway(Plant& a_plant, const RE::NiTransform& a_rootRest, RE::NiPoint2 a_lean);

	// falling bits: the plant's own small pieces (leaves, petals) knocked off by someone walking through: they fly,
	// drift on the wind, land and shrink away after a few seconds, then grow back in their place on the plant
	struct BitTuning
	{
		float amount{ 1.0f };  // 0: none
		float life{ 3.0f };    // seconds
		float size{ 0.7f };    // times the piece
	};

	// pushes the vertices away from the contacts and moves the bits; a_width = size of the parted area around a body
	void Deform(Plant& a_plant, std::span<const Contact> a_contacts, float a_strength, float a_width, const BitTuning& a_bits, float a_dt);

	bool Busy(const Plant& a_plant);  // bits still in the air or branches still swinging back: keep the plant's copy

	// a random point (world) on the plant's foliage (bark left out) close to a_contact's body, between its knees and the
	// top of its head, where it is drawn now; false if none was found
	bool BranchPoint(const Plant& a_plant, const Contact& a_contact, float a_width, RE::NiPoint3& a_out);

	// true if a leaf or branch of the plant (its unbent shape) is inside a_contact's body itself, between its knees and
	// its head, not just in the parted area around it; a_out = one such point where it is drawn now (world)
	bool Touches(const Plant& a_plant, const Contact& a_contact, RE::NiPoint3& a_out);

	// the leaves and branches of the plant (its unbent shape) around a_contact's body, within a_contact.radius, and how
	// high they reach: counts of its vertices between the ground and above the head
	struct AroundLevels  // units above the feet
	{
		float floor{ 5.0f };  // lower than this is the ground
		float hips{ 60.0f };
		float face{ 100.0f };
		float head{ 140.0f };
	};
	struct Around
	{
		int all{ 0 };   // between floor and head
		int hips{ 0 };  // of these, above the hips level
		int face{ 0 };  // and above the face level
		int need{ 2 };  // fewer than this is a stray twig
		// the foliage as a whole reaches a level, not just a few flower tips sticking out of it: a tenth of it is above
		bool Reaches(int a_above) const { return a_above >= need && a_above * 10 >= all; }
	};
	Around FoliageAround(const Plant& a_plant, const Contact& a_contact, const AroundLevels& a_levels);

	void Tick();  // once per frame: frees retired buffers

	// the box around a plant's loaded 3D, in its root's space (unscaled), from the real vertices where possible; for
	// records saved without object bounds (OBND 0 0 0). false if it has nothing to measure
	bool ModelBox(RE::NiAVObject* a_root, RE::NiPoint3& a_min, RE::NiPoint3& a_max);

	// what a loaded model is made of, to tell foliage from rocks without knowing its name
	struct Look
	{
		float rockShare{ 0.0f };  // share of its vertices drawn with rock, dirt, cliff or riverbed textures (0..1)
		bool  water{ false };     // has a water surface (streams, ponds)
		bool  sways{ false };     // swings in the wind like the game's plants (leaf or tree node, tree wind shader)
		bool  leafCards{ false }; // a swaying part is drawn with cut-out (alpha tested) leaves or blades, like real foliage
		bool  skipped{ false };   // drawn with the textures of a model the mod leaves alone (Witcherun's hedges)
		bool  leaves{ false };    // a texture named for leaves or foliage
		bool  built{ false };     // a solid part named like a building's (wall, floor, roof, pillar, plank...): a house in a tree
	};
	Look LookOf(RE::NiAVObject* a_root);

	// a solid part drawn with a rock, cliff, dirt or stone texture (the boulder some trees grow out of): it never
	// bends and stays where it is while the plant leans
	bool Ground(RE::BSGeometry* a_geometry);

	// the last Attach returned nothing because its model is still worked out in the background (split into pieces,
	// leaves linked to branches): try it again next frame
	bool Waiting();
	int  Attached();          // plants with their own vertex buffers now
	bool CpuCopiesMissing();  // a mesh had no CPU vertex copy (parting can't work on it)
}
