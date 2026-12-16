#include "Flora.h"

#include "Branches.h"
#include "Perf.h"
#include "Snow.h"
#include "Sounds.h"

// How it works
// - Every 0.25 s the references around you are scanned. A base object counts as a plant from its form type (TREE, or
//   STAT/FLOR with a plant word in its model path), the words in its model path (bush, shrub, fern, sapling, ...) and its
//   object bounds (size, origin at the base). The verdict is cached per base object, so modded flora works without lists.
// - Plants within reach of a mover (you or your horse, nearby NPCs and creatures) go on a short "near" list. Only that list
//   is checked every frame: a plant's detection area is a circle from its bounds; whoever stands in it pushes the plant
//   away from their body and along their walking direction, harder the deeper they are in.
// - Each pushed plant has a 2D lean (the sine of its lean angle) driven by a damped spring: critically damped while
//   pushed (no shaking when you stand still in a bush), springy on the way back. The lean goes into the plant's root node
//   as a shear (x += sx * z, y += sy * z: the base stays on the ground, the top leans), collision untouched.
//   Once it stands still again the original rotation is put back exactly and the plant is forgotten.
// - Branch parting (Branches.cpp): up to 3 bodies per plant are its contact points, each with its own spring. The mesh
//   vertices near a body are pushed away from it, so a bush parts around your legs in several directions at once.
// - Gusts: a weapon swing (animation events of you and the actors near you) or a shout (voice power casts) gives every
//   plant it reaches a short, fading sway of its branches away from the one who swung or shouted, and shakes a few bits
//   of leaves off (no sounds, no snow).
// - Sounds: leaves rustle and twigs crack while leaves or branches are really inside a body walking through.
// - Dead bodies push plants like the living, with a footprint measured from where their bones lie (a capsule along the
//   body), so a corpse in a bush keeps the branches under it pressed down.
namespace Flora
{
	namespace
	{
		using Settings::Kind;

		// how far each kind leans (degrees) when someone stands right in it, at strength 1
		constexpr std::array<float, Settings::kKinds> kMaxAngle{ 20.0f, 7.0f, 28.0f, 22.0f, 15.0f, 30.0f, 0.0f };
		// share of a plant's half width that is its detection area (trees: only near the trunk)
		constexpr std::array<float, Settings::kKinds> kReachShare{ 0.8f, 0.45f, 0.85f, 0.8f, 0.7f, 0.9f, 0.9f };

		constexpr float kMaxSin = 0.7f;           // never more than ~44 degrees whatever the settings
		constexpr float kScanInterval = 0.25f;    // seconds between reference scans
		constexpr float kNearMargin = 300.0f;     // plants this far beyond touching distance are checked every frame
		constexpr float kRescanMove = 250.0f;     // or rescan early after you moved this far
		constexpr float kSubstep = 1.0f / 120.0f;  // spring integration step
		constexpr float kLean = 0.75f;             // times every kind's lean
		constexpr float kPushTime = 0.3f;          // seconds to lean into a push
		constexpr float kReturnTime = 1.2f;        // seconds to stand back up
		constexpr float kSpringiness = 0.35f;      // 0: stands up without swinging past, 1: sways a few times
		constexpr float kHangReturnTime = 1.6f;    // hanging vines swing back slower
		constexpr float kHangSpringiness = 0.8f;   // and sway to and fro a few times, like a pendulum

		struct BaseInfo
		{
			bool         plant{ false };
			bool         snowy{ false };  // a snow or winter model: shakes snow off when walked through
			bool         grass{ false };  // a placed grass clump: silent (grass makes no sound)
			bool         row{ false };    // a hedge or a long row of bush: only its leaves part, it never leans whole
			Kind         kind{ Settings::kOther };
			RE::NiPoint3 min;
			RE::NiPoint3 max;
			std::string  why;  // the classification, for the log
		};

		struct Candidate
		{
			RE::ObjectRefHandle handle;
			RE::FormID          id{ 0 };
			RE::NiPoint3        center;  // middle of the plant (x, y) at its base (z)
			float               radius{ 0.0f };      // detection area of the whole-plant lean
			float               fullRadius{ 0.0f };  // half the plant's width: its branches reach this far
			float               height{ 0.0f };
			Kind                kind{ Settings::kOther };
			bool                big{ false };  // a tree over the height limit or a plant over the width limit: branches only, no lean
			bool                snowy{ false };
			bool                grass{ false };
			bool                row{ false };    // hedge: parts, never leans whole
			float               topZ{ 0.0f };    // hanging plants: where they hang from (world z)
			RE::NiPoint3        pivot;           // hanging plants: the top they swing from, in the root's space
		};

		struct Mover
		{
			RE::ActorHandle handle;
			RE::NiPoint3    pos;
			RE::NiPoint3    last;
			RE::NiPoint2    vel;
			float           radius{ 20.0f };
			float           height{ 128.0f };
			float           half{ 0.0f };          // long bodies: a capsule reaching this far along axis either way
			RE::NiPoint2    axis{ 0.0f, 1.0f };    // where it faces (world)
			bool            fresh{ true };
			bool            valid{ false };
			bool            corpse{ false };  // a dead body: its shape comes from its bones
		};

		struct Bent
		{
			RE::ObjectRefHandle           handle;
			RE::NiPointer<RE::NiAVObject> root;
			RE::NiMatrix3                 rest;     // the root's own rotation
			RE::NiMatrix3                 written;  // what we put there last
			RE::NiPoint3                  restTranslate;     // hanging plants swing from their top: the root moves too
			RE::NiPoint3                  writtenTranslate;

			// rocks and ground the plant stands on (part of its model): held where they are while the plant leans
			struct Pin
			{
				RE::NiPointer<RE::NiAVObject> object;
				RE::NiTransform               rest;     // its own local transform
				RE::NiTransform               written;  // what we put there last
			};
			std::vector<Pin>              pins;
			RE::NiPoint3                  pivot;             // the top they hang from, in the root's space
			RE::NiPoint2                  lean;     // sine of the lean angle along x and y (world)
			RE::NiPoint2                  vel;
			RE::NiPoint2                  target;
			RE::NiPoint2                  shown;    // lean the node shows now
			RE::NiPoint2                  lastDir{ 1.0f, 0.0f };
			bool                          pushed{ false };

			// branch parting: who touches the plant, each with a spring of its own
			struct Slot
			{
				RE::ActorHandle   who;
				Branches::Contact contact;
				float             vel{ 0.0f };
				float             snow{ 0.0f };  // flakes due
				float             rustle{ 0.0f };  // leaf sounds due
				float             snap{ 0.0f };    // branch cracks due
				bool              touching{ false };
				bool              inside{ false };  // the body is well inside the plant (sounds of plants that can't be parted)
				bool              used{ false };
			};
			std::array<Slot, 3> slots{};

			// a weapon swing or a shout nearby: a fading sway of the branches away from it. The tilt is a 2D vector
			// (direction x angle in radians) on a soft spring, driven by a push that rises and dies away smoothly, so
			// branches ease out, sway back gently and settle; a new gust from elsewhere bends the sway, never flips it
			struct Gust
			{
				RE::NiPoint2 tilt;   // what the branches show
				RE::NiPoint2 vel;
				RE::NiPoint2 pulse;  // the push of the hits, dying away
				RE::NiPoint2 drive;  // the pulse eased in: what the spring follows
				RE::NiPoint2 dir{ 1.0f, 0.0f };  // of the last hit (bits drift this way)
				float        drift{ 0.0f };  // speed bits shaken loose drift away with
				float        burst{ 0.0f };  // bits to shake loose on the next draw
				float        top{ 0.0f };    // how high above the plant's foot it reaches (world)
				bool         bits{ false };  // one of the nearest plants: leaves fall off it
				bool         used{ false };
			};
			Gust                gust;
			Branches::PlantPtr  branches;
			bool                branchesTried{ false };
			Kind                kind{ Settings::kOther };
			bool                big{ false };
			bool                snowy{ false };
			bool                grass{ false };
			bool                hanging{ false };
			float               height{ 0.0f };
		};

		Settings::Values tuning;
		std::uint32_t    tuningRevision{ 0 };
		bool             wasEnabled{ true };

		std::unordered_map<const RE::TESBoundObject*, BaseInfo> bases;
		std::unordered_map<const RE::TESBoundObject*, bool>     nirnroots;   // per base: a nirnroot (activators are asked every scan)
		std::unordered_set<RE::FormID>                          nearLogged;  // detailed log: references next to you already listed
		std::unordered_map<RE::FormID, bool>                    scripted;    // per reference: a script is placed on it (asked once)
		std::vector<Candidate>                                  nearList;
		std::vector<Mover>                                      movers;
		std::vector<Mover>                                      previous;  // movers before the last gather (kept state)
		std::unordered_map<RE::FormID, Bent>                    bent;

		float        sinceScan{ kScanInterval };
		RE::NiPoint3 scanPos;
		bool         scanned{ false };

		// left alone on the Nearby plants page
		constexpr std::string_view     kIgnoredWhy = "ignored on the Nearby plants page";
		std::unordered_set<RE::FormID> ignoredRefs;
		std::unordered_set<RE::FormID> ignoredBases;

		// for the Nearby plants page
		constexpr std::size_t          kNearbyShown = 40;
		constexpr float                kNearbyRange = 2000.0f;
		std::mutex                     nearbyLock;
		std::vector<NearbyPlant>       nearbyShown;

		RE::BGSKeyword* actorTypeNPC{ nullptr };
		int             classifiedLogged{ 0 };
		int             bentLogged{ 0 };
		std::unordered_set<RE::FormID> bodyLogged;

		std::atomic<int>                                 statusNearby{ 0 };
		std::atomic<int>                                 statusBending{ 0 };
		std::atomic<int>                                 statusMovers{ 0 };
		std::array<std::atomic<int>, Settings::kKinds>   statusKinds{};

		// ---- telling plants apart

		bool HasAny(std::string_view a_text, std::initializer_list<std::string_view> a_words)
		{
			return std::ranges::any_of(a_words, [&](std::string_view a_word) { return a_text.find(a_word) != std::string_view::npos; });
		}

		// things that are no plants or are rigid (stumps, logs, rocks), hang from above, or animate on their own
		constexpr std::initializer_list<std::string_view> kNever{ "stump", "log", "driftwood", "hollow", "hanging", "mosscover", "banner",
			"drip", "cobweb", "spiderweb", "roots", "rock", "cliff", "boulder", "mushroom", "fung", "shroom", "lichen", "creep", "cabbage",
			"gourd", "pumpkin", "glacier", "icicle", "lod\\", "effects\\", "fx", "corpse", "skeleton", "statue", "ruin", "nest", "hive",
			"clam", "salmon", "fish", "egg", "purse", "coin", "cheese", "skewer", "garlic", "barnacle", "tapestry", "flag", "chain",
			"dwemer", "falmer\\", "furniture\\", "architecture\\", "dungeons\\", "weapons\\", "armor\\", "actors\\",
			// fallen branches and branch piles lie on the ground; streams, ponds and terrain pieces aren't plants
			"branch_", "branch0", "branch.", "branches", "branchpile", "fallen", "debris", "stream", "waterfall", "pond", "decal", "rubble", "gravel", "pebble", "stone", "slab", "mound",
			"dirt", "puddle", "snowdrift", "mountains\\", "tombstone",
			// houses and places built in or around trees (Riverside Treehouse: its house is "treehouse\\treeHouse.nif")
			"house", "cabin", "shack", "cottage", "manor", "castle", "tower", "platform", "walkway", "balcony", "scaffold", "stair" };
		// the same, only at the start of a word ("rope" sits in "European spindle", "ladder" in "bladder campion")
		constexpr std::initializer_list<std::string_view> kNeverWords{ "rope", "ladder", "hut" };
		constexpr std::initializer_list<std::string_view> kBushWords{ "shrub", "bush", "thicket", "hedge", "juniper", "briar", "bramble",
			"snowberr", "vinemaple", "heather", "gorse", "scrub" };
		constexpr std::initializer_list<std::string_view> kTreeWords{ "tree", "sapling", "pine", "aspen", "birch", "willow", "spruce",
			"maple", "cypress", "cedar" };
		constexpr std::initializer_list<std::string_view> kPlantWords{ "fern", "flower", "plant", "grass", "weed", "reed", "clover",
			"cattail", "lavender", "thistle", "nettle", "herb", "kelp", "cotton", "wheat", "ivy", "bracken", "sedge", "lily", "vine",
			"bloom", "blossom", "leek", "deathbell" };
		// tree, bush and plant kinds that are short or sit inside other words ("oak" in "cloak", "elm" in "helm"): only
		// counted at the start of a word (Nature of the Wild Lands' oak_, alder_, elm_, beech_, sambucus_...)
		constexpr std::initializer_list<std::string_view> kTreeKinds{ "oak", "elm", "alder", "beech", "conifer", "hornbeam", "ficus",
			"fagus", "larch", "poplar", "linden", "chestnut", "acacia", "palm", "baobab", "sequoia", "redwood" };
		constexpr std::initializer_list<std::string_view> kBushKinds{ "sambucus", "rubus", "elderberr", "raspberr", "blackberr", "hazel",
			"rhododendron", "boxwood", "laurel", "azalea" };
		constexpr std::initializer_list<std::string_view> kPlantKinds{ "typha", "geranium", "tundra", "dandelion", "poppy", "daisy",
			"tulip", "rose", "nightshade" };
		// one-of-a-kind and quest trees: the Gildergreen (and the Eldergleam, the same model), its sapling, the Ancestor
		// Glade trees; they stay as their quests and scenes made them
		constexpr std::initializer_list<std::string_view> kUnique{ "wrtemple", "gildergreen", "eldergleam", "ancestorglade", "ancestorsglade" };
		// folders modded flora tends to live in, for TREE objects no word above names
		constexpr std::initializer_list<std::string_view> kFloraFolders{ "landscape\\", "veget", "flora", "foliage", "plants\\", "trees\\" };

		// a_word at the start of a word of a_text (not after a letter)
		bool HasWord(std::string_view a_text, std::initializer_list<std::string_view> a_words)
		{
			for (const auto word : a_words) {
				for (auto at = a_text.find(word); at != std::string_view::npos; at = a_text.find(word, at + 1)) {
					if (at == 0 || !std::isalpha(static_cast<unsigned char>(a_text[at - 1]))) {
						return true;
					}
				}
			}
			return false;
		}

		std::string Lower(std::string_view a_text)
		{
			std::string out(a_text);
			std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(c == '/' ? '\\' : std::tolower(c)); });
			// "street" lamps are no trees
			for (auto at = out.find("street"); at != std::string::npos; at = out.find("street", at)) {
				out.replace(at, 6, "s_____");
			}
			// houseplants are no houses
			for (auto at = out.find("houseplant"); at != std::string::npos; at = out.find("houseplant", at)) {
				out.replace(at, 5, "h____");
			}
			return out;
		}

		const char* ModelOf(RE::TESBoundObject* a_base)
		{
			switch (a_base->GetFormType()) {
			case RE::FormType::Tree:
				return static_cast<RE::TESObjectTREE*>(a_base)->GetModel();
			case RE::FormType::Static:
				return static_cast<RE::TESObjectSTAT*>(a_base)->GetModel();
			case RE::FormType::Flora:
				return static_cast<RE::TESFlora*>(a_base)->GetModel();
			case RE::FormType::Activator:
				return static_cast<RE::TESObjectACTI*>(a_base)->GetModel();
			default:
				return nullptr;
			}
		}

		// nirnroots (the game's and Crimson ones, picked ones, mods' own): activators with a harvest script, their root
		// buried below the ground they stand on. Known by their model, so the glow activator next to them stays out
		bool IsNirnroot(RE::TESBoundObject* a_base)
		{
			if (const auto it = nirnroots.find(a_base); it != nirnroots.end()) {
				return it->second;
			}
			const char* model = ModelOf(a_base);
			const auto  path = Lower(model ? model : "");
			const bool  is = path.find("nirnroot") != std::string::npos && path.find("effects\\") == std::string::npos;
			nirnroots.emplace(a_base, is);
			return is;
		}

		// a_ref: a loaded reference of a_base, measured when the record has no object bounds; a_retry: decide again
		// later (no bounds and nothing loaded to measure yet)
		BaseInfo Classify(RE::TESBoundObject* a_base, RE::TESObjectREFR* a_ref, std::string& a_why, bool& a_retry)
		{
			BaseInfo   info;
			const auto type = a_base->GetFormType();
			const auto model = ModelOf(a_base);
			if (!model || !*model) {
				a_why = "no model";
				return info;
			}
			const auto& bound = a_base->boundData;
			info.min = { static_cast<float>(bound.boundMin.x), static_cast<float>(bound.boundMin.y), static_cast<float>(bound.boundMin.z) };
			info.max = { static_cast<float>(bound.boundMax.x), static_cast<float>(bound.boundMax.y), static_cast<float>(bound.boundMax.z) };
			const bool nirnroot = IsNirnroot(a_base);
			if (nirnroot && info.max.z > 0.0f) {
				info.min.z = std::max(info.min.z, 0.0f);  // the root under the ground doesn't count
			}
			// records made without object bounds (OBND 0 0 0, e.g. Grumbledook's sword fern variants): measure the model
			auto* const loaded = a_ref ? a_ref->Get3D() : nullptr;
			if (info.max.x - info.min.x < 1.0f && info.max.y - info.min.y < 1.0f && info.max.z - info.min.z < 1.0f) {
				if (!loaded || !Branches::ModelBox(loaded, info.min, info.max)) {
					a_why = "no object bounds and no model loaded to measure";
					a_retry = true;
					return info;
				}
			} else if (const float h = info.max.z - info.min.z; info.min.z < -(0.3f * h + 10.0f) || info.max.z <= 0.0f) {
				// the origin isn't at the bottom: something hanging or on a wall, or bounds that don't fit the model at
				// all (Blubbo's Markarth trees say they stand 2600 units below their origin). The model decides
				if (!loaded) {
					a_why = "model not loaded yet";
					a_retry = true;
					return info;
				}
				RE::NiPoint3 lo;
				RE::NiPoint3 hi;
				if (Branches::ModelBox(loaded, lo, hi)) {
					const float mh = hi.z - lo.z;
					const float mw = std::max(hi.x - lo.x, hi.y - lo.y);
					const float ow = std::max(info.max.x - info.min.x, info.max.y - info.min.y);
					const float slack = 0.25f * mh + 20.0f;
					if (mh > 1.0f && mw > 1.0f &&
						(std::abs(info.min.z - lo.z) > slack || std::abs(info.max.z - hi.z) > slack || h > 2.0f * mh || h < 0.5f * mh || ow > 2.0f * mw ||
							ow < 0.5f * mw)) {
						if (tuning.debugLog) {
							logs::debug("{:08X} ({}): object bounds z {:.0f}..{:.0f}, {:.0f} wide don't fit the model (z {:.0f}..{:.0f}, {:.0f} wide): the model counts",
								a_base->GetFormID(), model, info.min.z, info.max.z, ow, lo.z, hi.z, mw);
						}
						info.min = lo;
						info.max = hi;
					}
				}
			}
			const float width = std::max(info.max.x - info.min.x, info.max.y - info.min.y);
			const float height = info.max.z - info.min.z;
			if (height < 15.0f || width < 16.0f) {
				a_why = "too flat or too small";
				return info;
			}
			const auto path = Lower(model);
			const auto file = std::string_view(path).substr(path.find_last_of('\\') == std::string::npos ? 0 : path.find_last_of('\\') + 1);
			// ivy on walls (vanilla Architecture\Farmhouse\Ivy01..03 and their variants): its leaves lift off the wall
			// where someone brushes past. Walls and fences that come with ivy grown on them stay still
			const bool ivy = HasAny(file, { "ivy" }) && !HasAny(file, { "wall", "fence", "house", "bridge", "gate", "door", "tower", "stone", "arch", "ruin" });
			// hanging moss, vines and roots: their origin is not at their base. They swing from their top, unless they lie
			// flat against a wall (then they are wall ivy too); other things like that (cliff ferns, lanterns) stay still
			if (ivy || info.min.z < -(0.3f * height + 10.0f)) {
				const float depth = std::min(info.max.x - info.min.x, info.max.y - info.min.y);
				const bool  named = ivy || (HasAny(path, { "hanging", "vine", "ivy", "moss", "roots", "liana", "creeper" }) &&
				                              !HasAny(path, { "architecture\\", "furniture\\", "clutter\\", "effects\\", "lod\\", "weapons\\", "armor\\",
												  "actors\\", "lantern", "chain", "rope", "bone", "banner", "cobweb", "spiderweb", "mosscover", "brazier",
												  "cage" }));
				if (!named) {
					a_why = "origin not at its base (hangs or grows out of a wall)";
					return info;
				}
				if (!loaded) {
					a_why = "model not loaded yet";
					a_retry = true;
					return info;
				}
				if (Branches::LookOf(loaded).water) {
					a_why = "has a water surface";
					return info;
				}
				info.kind = ivy || (depth < 0.3f * width && depth < 40.0f) ? Settings::kIvy : Settings::kHanging;
				info.plant = true;
				a_why = Settings::kKindNames[info.kind];
				return info;
			}
			// what the plant is called: its file name and Editor ID (every TREE record's starts with "Tree", and
			// "landscape\trees\" holds shrubs and nettles too, so neither says it's a tree). Statics' Editor IDs name
			// the ground they're tinted for (TundraStreamBend01PineForest02, MountainTrim02FieldGrass01), not what they
			// are, so only TREE records' count
			const bool  tree = type == RE::FormType::Tree;
			std::string fullEdid = Lower(a_base->GetFormEditorID() ? a_base->GetFormEditorID() : "");
			std::string edid = tree ? fullEdid : std::string();
			if (edid.starts_with("tree")) {
				edid.erase(0, 4);
			}
			const auto  slash = path.find_last_of('\\');
			const auto  names = (slash == std::string::npos ? path : path.substr(slash + 1)) + " " + edid;
			std::string folders = slash == std::string::npos ? std::string() : path.substr(0, slash + 1);
			for (auto at = folders.find("trees\\"); at != std::string::npos; at = folders.find("trees\\", at)) {
				folders.replace(at, 5, "_____");
			}
			if (HasAny(path, kUnique) || HasAny(fullEdid, kUnique)) {
				a_why = "a unique or quest tree";
				return info;
			}
			// Witcherun's hedges (Elrian's witcher_plants_srt, also used by other mods): left alone
			if (path.find("witcher_plants_srt\\hedge\\") != std::string::npos) {
				a_why = "Witcherun hedge, left alone";
				return info;
			}
			if (!nirnroot && (HasAny(path, kNever) || HasAny(edid, kNever) || HasWord(path, kNeverWords) || HasWord(edid, kNeverWords))) {
				a_why = "model path or Editor ID says it's no bendable plant";
				return info;
			}
			// what the model is made of: rocks, streams and terrain pieces out, unnamed foliage (mods that give
			// plants their own model paths: 3D Trees and Plants, Nature of the Wild Lands) in
			if (!loaded) {
				a_why = "model not loaded yet";
				a_retry = true;
				return info;
			}
			const auto look = Branches::LookOf(loaded);
			if (look.water) {
				a_why = "has a water surface (stream or pond)";
				return info;
			}
			if (look.skipped) {
				a_why = "uses Witcherun's hedge textures, left alone";
				return info;
			}
			if (look.rockShare >= 0.3f) {
				a_why = "made of rock, dirt or cliff textures";
				return info;
			}
			if (look.built) {
				a_why = "has built parts (walls, floors, roofs, pillars, planks): a house or a place built in a tree";
				return info;
			}
			const bool produces = tree && static_cast<RE::TESObjectTREE*>(a_base)->produceItem != nullptr;
			bool       found = nirnroot;
			if (nirnroot) {
				info.kind = Settings::kHarvest;
			}
			for (const std::string* words : std::array<const std::string*, 2>{ &names, &folders }) {
				if (found) {
					break;
				}
				if (HasAny(*words, kBushWords) || HasWord(*words, kBushKinds)) {
					info.kind = produces ? Settings::kHarvest : Settings::kBushes;
				} else if (HasAny(*words, kTreeWords) || HasWord(*words, kTreeKinds)) {
					// (unless it has leaves: Blubbo's leafy Markarth trees reuse a dead pine's name)
					if (words->find("dead") != std::string::npos && !look.leaves) {
						a_why = "a dead tree";
						return info;
					}
					info.kind = Settings::kTrees;
				} else if (HasAny(*words, kPlantWords) || HasWord(*words, kPlantKinds)) {
					info.kind = produces ? Settings::kHarvest : Settings::kPlants;
				} else {
					continue;
				}
				found = true;
				break;
			}
			if (!found) {
				// no name says it: the game's foliage wind (leaf or tree nodes, tree wind shader) does
				// (props in clutter folders and swaying things without cut-out leaves, like cloth, stay out)
				const bool foliage = look.sways && look.leafCards && !HasAny(path, { "clutter\\", "interface\\", "magic\\", "sky\\" });
				if (foliage || (tree && HasAny(path, kFloraFolders))) {
					info.kind = produces ? Settings::kHarvest : Settings::kOther;
				} else {
					a_why = tree ? "a TREE object outside flora folders that doesn't sway (banners, drips)" :
					               "no plant word in its model path and it doesn't sway in the wind like foliage";
					return info;
				}
			}
			// unnamed tall ones are trees: they keep to the tree height limit instead of leaning whole
			if (info.kind == Settings::kOther && height > 600.0f) {
				info.kind = Settings::kTrees;
			}
			if (produces && info.kind == Settings::kPlants) {
				info.kind = Settings::kHarvest;
			}
			// snow variants (vanilla TreePineForestSnow, TreePineShrub02Snow) and winter ones (Nature of the Wild Lands
			// spruce_common_lowest01_winter); snowberries are no snow
			info.snowy = (HasAny(path, { "snow", "winter" }) || HasAny(fullEdid, { "snow", "winter" })) && !HasAny(path, { "snowberr" }) &&
			             !HasAny(fullEdid, { "snowberr" });
			info.grass = info.kind == Settings::kPlants && HasAny(names, { "grass", "sedge", "reed", "cattail", "wheat", "tundra" });
			// hedges and long rows of bush (Witcherun's hedges stand in lines): one tilting whole looks wrong beside the
			// straight ones next to it
			const float sideX = info.max.x - info.min.x;
			const float sideY = info.max.y - info.min.y;
			info.row = (info.kind == Settings::kBushes || info.kind == Settings::kOther) &&
			           (HasAny(names, { "hedge", "boxwood" }) || std::max(sideX, sideY) >= 2.0f * std::max(std::min(sideX, sideY), 1.0f));
			info.plant = true;
			a_why = Settings::kKindNames[info.kind];
			return info;
		}

		const BaseInfo& InfoOf(RE::TESBoundObject* a_base, RE::TESObjectREFR* a_ref)
		{
			if (const auto it = bases.find(a_base); it != bases.end()) {
				return it->second;
			}
			std::string why;
			bool        retry = false;
			auto        made = Classify(a_base, a_ref, why, retry);
			if (retry) {
				static const BaseInfo notYet;
				return notYet;
			}
			made.why = why;
			const auto& info = bases.emplace(a_base, made).first->second;
			if (tuning.debugLog && classifiedLogged < 400) {
				++classifiedLogged;
				logs::debug("{:08X} {} ({}): {}{}", a_base->GetFormID(), a_base->GetFormEditorID(), ModelOf(a_base) ? ModelOf(a_base) : "",
					info.plant ? "plant, " : "not bent: ", why);
			}
			return info;
		}

		// ---- who pushes plants

		// the body's footprint: round (people) or, for long bodies (horses, wolves, deer), a capsule as wide as the
		// body running from chest to rump, so plants beside a horse aren't pushed by its length
		void BodyShape(RE::Actor* a_actor, float& a_radius, float& a_half)
		{
			const auto  min = a_actor->GetBoundMin();
			const auto  max = a_actor->GetBoundMax();
			const float width = std::max(max.x - min.x, 1.0f);   // side to side
			const float length = std::max(max.y - min.y, 1.0f);  // nose to tail
			if (length < width * 1.4f) {
				a_radius = std::clamp(0.25f * (width + length), 12.0f, 90.0f);
				a_half = 0.0f;
				return;
			}
			a_radius = std::clamp(0.5f * width * 0.85f, 12.0f, 60.0f);
			a_half = std::max(0.0f, 0.5f * length - a_radius) * 0.85f;
		}

		RE::NiPoint2 Facing(RE::Actor* a_actor)
		{
			const float angle = a_actor->GetAngleZ();
			return { std::sin(angle), std::cos(angle) };
		}

		// a_point minus the nearest point of the body (x, y)
		RE::NiPoint2 FromBody(const Mover& a_m, const RE::NiPoint3& a_point)
		{
			float       dx = a_point.x - a_m.pos.x;
			float       dy = a_point.y - a_m.pos.y;
			const float along = std::clamp(dx * a_m.axis.x + dy * a_m.axis.y, -a_m.half, a_m.half);
			dx -= a_m.axis.x * along;
			dy -= a_m.axis.y * along;
			return { dx, dy };
		}

		// a dead body's footprint from where its bones lie: the long way they spread is the capsule's axis, how far they
		// spread across it its width, the lowest bone its bottom; false if it has no skeleton to read
		bool CorpseShape(RE::Actor* a_actor, Mover& a_m)
		{
			auto* const root = a_actor->Get3D();
			if (!root) {
				return false;
			}
			std::array<RE::NiPoint3, 256> at;
			std::size_t                   n = 0;
			const auto                    gather = [&](auto&& a_self, RE::NiAVObject* a_object) -> void {
                if (n >= at.size()) {
                    return;
                }
                auto* const node = a_object->AsNode();
                if (!node) {
                    return;  // meshes: only the skeleton's nodes count
                }
                at[n++] = node->world.translate;
                for (auto& child : node->GetChildren()) {
                    if (child) {
                        a_self(a_self, child.get());
                    }
                }
			};
			gather(gather, root);
			if (n < 3) {
				return false;
			}
			RE::NiPoint2 mean{};
			float        zmin = FLT_MAX;
			float        zmax = -FLT_MAX;
			for (std::size_t i = 0; i < n; ++i) {
				mean.x += at[i].x;
				mean.y += at[i].y;
				zmin = std::min(zmin, at[i].z);
				zmax = std::max(zmax, at[i].z);
			}
			mean /= static_cast<float>(n);
			float sxx = 0.0f;
			float syy = 0.0f;
			float sxy = 0.0f;
			for (std::size_t i = 0; i < n; ++i) {
				const float dx = at[i].x - mean.x;
				const float dy = at[i].y - mean.y;
				sxx += dx * dx;
				syy += dy * dy;
				sxy += dx * dy;
			}
			// the main axis of the 2x2 spread
			const float  angle = 0.5f * std::atan2(2.0f * sxy, sxx - syy);
			RE::NiPoint2 axis{ std::cos(angle), std::sin(angle) };
			float        lo = FLT_MAX;
			float        hi = -FLT_MAX;
			float        across = 0.0f;
			for (std::size_t i = 0; i < n; ++i) {
				const float dx = at[i].x - mean.x;
				const float dy = at[i].y - mean.y;
				const float along = dx * axis.x + dy * axis.y;
				const float side = -dx * axis.y + dy * axis.x;
				lo = std::min(lo, along);
				hi = std::max(hi, along);
				across += side * side;
			}
			across = std::sqrt(across / static_cast<float>(n));
			a_m.radius = std::clamp(across * 1.5f + 6.0f, 10.0f, 45.0f);
			a_m.half = std::max(0.0f, 0.5f * (hi - lo) - a_m.radius) * 0.9f;
			a_m.axis = axis;
			const float middle = 0.5f * (lo + hi);
			a_m.pos = { mean.x + axis.x * middle, mean.y + axis.y * middle, zmin - 5.0f };
			a_m.height = std::clamp(zmax - zmin + 15.0f, 20.0f, 120.0f);
			return std::isfinite(a_m.pos.x) && std::isfinite(a_m.pos.y) && std::isfinite(a_m.pos.z);
		}

		int corpsesLogged{ 0 };

		// the nearest dead bodies (found by the scan) push plants too
		void AddCorpses(std::vector<std::pair<float, RE::Actor*>>& a_found)
		{
			const auto keep = std::min<std::size_t>(a_found.size(), 8);
			std::ranges::partial_sort(a_found, a_found.begin() + keep, {}, &std::pair<float, RE::Actor*>::first);
			for (std::size_t i = 0; i < keep; ++i) {
				auto* const actor = a_found[i].second;
				Mover       m;
				m.handle = actor->GetHandle();
				m.corpse = true;
				if (!CorpseShape(actor, m)) {
					continue;
				}
				if (const auto old = std::ranges::find(previous, m.handle, &Mover::handle); old != previous.end() && old->corpse) {
					m.last = old->last;
					m.vel = old->vel;
				} else {
					m.last = m.pos;
					if (corpsesLogged < 20) {
						++corpsesLogged;
						logs::debug("dead body of {} pushes plants: {}", actor->GetName(),
							m.half > 0.0f ? std::format("capsule, radius {:.0f}, {:.0f} each way from the middle", m.radius, m.half) :
											std::format("round, radius {:.0f}", m.radius));
					}
				}
				m.fresh = false;
				m.valid = true;
				movers.push_back(m);
			}
		}

		void GatherMovers()
		{
			auto* const player = RE::PlayerCharacter::GetSingleton();
			std::vector<Mover> next;
			previous = movers;
			auto add = [&](RE::Actor* a_actor) {
				Mover m;
				m.handle = a_actor->GetHandle();
				BodyShape(a_actor, m.radius, m.half);
				m.axis = Facing(a_actor);
				m.height = std::clamp(a_actor->GetHeight(), 40.0f, 600.0f);
				if (const auto old = std::ranges::find(previous, m.handle, &Mover::handle); old != previous.end() && !old->corpse) {
					m.last = old->last;
					m.vel = old->vel;
					m.fresh = old->fresh;
				}
				m.pos = a_actor->GetPosition();
				m.valid = true;
				if (m.fresh) {
					m.last = m.pos;
					m.fresh = false;
					// each race's footprint once, to check the body sizes
					if (const auto* race = a_actor->GetRace(); race && bodyLogged.insert(race->GetFormID()).second && bodyLogged.size() <= 40) {
						const auto min = a_actor->GetBoundMin();
						const auto max = a_actor->GetBoundMax();
						logs::debug("body of {} ({}): bounds {:.0f} wide, {:.0f} long -> {}", race->GetFormEditorID(), a_actor->GetName(), max.x - min.x, max.y - min.y,
							m.half > 0.0f ? std::format("capsule, radius {:.0f}, {:.0f} each way from the middle", m.radius, m.half) :
											std::format("round, radius {:.0f}", m.radius));
					}
				}
				next.push_back(m);
			};

			RE::NiPointer<RE::Actor> mount;
			const bool riding = player->IsOnMount() && player->GetMount(mount) && mount;
			if (riding) {
				if (tuning.horse) {
					add(mount.get());
				}
			} else {
				add(player);
			}

			if ((tuning.npcs || tuning.creatures) && tuning.maxActors > 0) {
				const auto here = player->GetPosition();
				const float range2 = tuning.actorRange * tuning.actorRange;
				std::vector<std::pair<float, RE::Actor*>> found;
				if (auto* const lists = RE::ProcessLists::GetSingleton()) {
					for (const auto& handle : lists->highActorHandles) {
						const auto ptr = handle.get();
						auto* const actor = ptr.get();
						if (!actor || actor == player || actor == mount.get() || actor->IsDead() || actor->IsDisabled() || !actor->Get3D() ||
							actor->IsOnMount()) {
							continue;
						}
						const auto* race = actor->GetRace();
						const bool  person = race && actorTypeNPC && race->HasKeyword(actorTypeNPC);
						if (person ? !tuning.npcs : !tuning.creatures) {
							continue;
						}
						const float d2 = actor->GetPosition().GetSquaredDistance(here);
						if (d2 <= range2) {
							found.emplace_back(d2, actor);
						}
					}
				}
				const auto keep = std::min<std::size_t>(found.size(), static_cast<std::size_t>(tuning.maxActors));
				std::ranges::partial_sort(found, found.begin() + keep, {}, &std::pair<float, RE::Actor*>::first);
				for (std::size_t i = 0; i < keep; ++i) {
					add(found[i].second);
				}
			}
			movers = std::move(next);
		}

		void MoveMovers(float a_dt)
		{
			const float blend = 1.0f - std::exp(-a_dt / 0.12f);
			for (auto& m : movers) {
				const auto ptr = m.handle.get();
				m.valid = ptr && ptr->Get3D() && !ptr->IsDisabled();
				if (!m.valid) {
					continue;
				}
				if (m.corpse) {
					m.valid = ptr->IsDead() && CorpseShape(ptr.get(), m);
					if (!m.valid) {
						continue;
					}
				} else {
					m.pos = ptr->GetPosition();
					m.axis = Facing(ptr.get());
				}
				if (a_dt <= 0.0f) {
					continue;
				}
				RE::NiPoint2 raw{ (m.pos.x - m.last.x) / a_dt, (m.pos.y - m.last.y) / a_dt };
				if (raw.x * raw.x + raw.y * raw.y > 2500.0f * 2500.0f) {
					raw = {};  // teleported
				}
				m.vel.x += (raw.x - m.vel.x) * blend;
				m.vel.y += (raw.y - m.vel.y) * blend;
				m.last = m.pos;
			}
		}

		// ---- finding plants near movers

		// a script placed on a persistent reference (quest and scene trees: the Gildergreen, mod quest trees). TREE and
		// STAT records can't carry scripts, so any script bound to their reference was put there in the Creation Kit;
		// flora records can (harvest scripts), so those aren't asked
		bool HasScripts(RE::TESObjectREFR* a_ref)
		{
			const auto* base = a_ref->GetBaseObject();
			if (!base || base->Is(RE::FormType::Flora) || base->Is(RE::FormType::Activator)) {
				return false;  // harvest scripts (nirnroots are activators with one)
			}
			// plants you can pick: harvest and respawn scripts (Dawnguard's mountain flowers carry some), never a quest tree
			if (base->Is(RE::FormType::Tree) && static_cast<const RE::TESObjectTREE*>(base)->produceItem) {
				return false;
			}
			// scripts placed in the Creation Kit don't come and go while you play: asked once per reference (every scan
			// would take the script engine's lock for each plant around)
			if (const auto known = scripted.find(a_ref->GetFormID()); known != scripted.end()) {
				return known->second;
			}
			auto* const vm = RE::BSScript::Internal::VirtualMachine::GetSingleton();
			auto* const policy = vm ? vm->GetObjectHandlePolicy() : nullptr;
			if (!policy) {
				return false;
			}
			bool       has = false;
			const auto handle = policy->GetHandleForObject(a_ref->GetFormType(), a_ref);
			if (handle != policy->EmptyHandle()) {
				RE::BSSpinLockGuard guard(vm->attachedScriptsLock);
				const auto          it = vm->attachedScripts.find(handle);
				has = it != vm->attachedScripts.end() && !it->second.empty();
				if (has && tuning.debugLog) {
					std::string names;
					for (const auto& script : it->second) {
						const auto* type = script ? script->GetTypeInfo() : nullptr;
						names += names.empty() ? "" : ", ";
						names += type && type->GetName() ? type->GetName() : "?";
					}
					logs::debug("ref {:08X} has scripts attached: {}{}", a_ref->GetFormID(), names,
						a_ref->IsPersistent() ? "" : " (not persistent: put on by a mod while playing, ignored)");
				}
			}
			// quest and scene trees are persistent (their quests point at them). Other mods bind scripts to ordinary
			// plants while you play (vanilla snowy pine shrubs in Riverwood had some): those don't count
			has = has && a_ref->IsPersistent();
			if (scripted.size() > 8192) {
				scripted.clear();
			}
			scripted.emplace(a_ref->GetFormID(), has);
			return has;
		}

		// a reference that is a plant the settings let move; false otherwise
		// a_why: why not (for the detailed log), empty if it isn't a TREE, STAT or FLOR at all
		bool MakeCandidate(RE::TESObjectREFR* a_ref, Candidate& a_c, std::string_view& a_why)
		{
			a_why = {};
			auto* const base = a_ref->GetBaseObject();
			if (!base || !(base->Is(RE::FormType::Tree) || base->Is(RE::FormType::Static) || base->Is(RE::FormType::Flora) ||
								(base->Is(RE::FormType::Activator) && IsNirnroot(base)))) {
				return false;
			}
			const auto& info = InfoOf(base, a_ref);
			if (!info.plant) {
				a_why = info.why.empty() ? std::string_view("not measured yet") : std::string_view(info.why);
				return false;
			}
			if (ignoredRefs.contains(a_ref->GetFormID()) || ignoredBases.contains(base->GetFormID())) {
				a_why = kIgnoredWhy;
				return false;
			}
			if (!tuning.kinds[info.kind].enabled || tuning.kinds[info.kind].strength <= 0.0f) {
				a_why = "its kind is off in the menu";
				return false;
			}
			if (a_ref->IsDisabled() || a_ref->IsDeleted()) {
				a_why = "disabled";
				return false;
			}
			// quest and scene trees held by a quest alias (persistent references are no sign: city and worldspace mods
			// such as Witcherun place all their plants persistent; the Ancestor Glade trees go by name)
			if (a_ref->extraList.HasType(RE::ExtraDataType::kAliasInstanceArray)) {
				a_why = "held by a quest alias";
				return false;
			}
			auto* const root = a_ref->Get3D();
			if (!root) {
				a_why = "no 3D loaded";
				return false;
			}
			if (HasScripts(a_ref)) {
				a_why = "has a script attached (quest or scene object)";
				return false;
			}
			const float scale = a_ref->GetScale();
			const float width = std::max(info.max.x - info.min.x, info.max.y - info.min.y) * scale;
			const float height = (info.max.z - info.min.z) * scale;
			// trees over the height limit and bushes or plants over the width limit (vanilla TreePineShrub02 is 606
			// wide) don't lean: they only part the branches walked through
			const bool  tall = info.kind == Settings::kTrees && height > tuning.maxTreeHeight;
			const bool  wide = info.kind != Settings::kTrees && info.kind != Settings::kIvy && width > tuning.maxWidth;
			const bool  big = tall || wide;
			if ((tall && !tuning.bigTrees) || (big && tuning.parting <= 0.0f)) {
				a_why = tall && !tuning.bigTrees ? "a tall tree (Big trees is off)" : "too big to lean and Branch parting is off";
				return false;
			}
			a_c.handle = a_ref->GetHandle();
			a_c.id = a_ref->GetFormID();
			a_c.kind = info.kind;
			a_c.height = height;
			a_c.big = big;
			a_c.snowy = info.snowy;
			a_c.grass = info.grass;
			a_c.radius = big ? 0.5f * width : 0.5f * width * kReachShare[info.kind] * tuning.reach;
			a_c.fullRadius = 0.5f * width * tuning.reach;
			a_c.row = info.row;
			const RE::NiPoint3 middle{ 0.5f * (info.min.x + info.max.x), 0.5f * (info.min.y + info.max.y), 0.0f };
			a_c.center = root->world.translate + root->world.rotate * middle * root->world.scale;
			a_c.center.z = root->world.translate.z;
			if (info.kind == Settings::kIvy) {
				a_c.row = true;  // never leans whole (it would lean into the wall): only its leaves move
			}
			if (info.kind == Settings::kHanging || info.kind == Settings::kIvy) {
				// from its lowest tip (center.z) up to where it hangs from
				a_c.center.z = root->world.translate.z + info.min.z * root->world.scale;
				a_c.topZ = root->world.translate.z + info.max.z * root->world.scale;
				a_c.pivot = { middle.x, middle.y, info.max.z };
			}
			return true;
		}

		void Scan()
		{
			auto* const player = RE::PlayerCharacter::GetSingleton();
			auto* const tes = RE::TES::GetSingleton();
			nearList.clear();
			std::array<int, Settings::kKinds> kinds{};
			if (!tes) {
				return;
			}
			const bool  others = tuning.npcs || tuning.creatures || tuning.deadBodies;
			const float radius = 800.0f + (others ? tuning.actorRange : 0.0f);
			const auto  here = player->GetPosition();
			const float range2 = tuning.actorRange * tuning.actorRange;
			std::vector<Candidate>                    found;
			std::vector<std::pair<float, RE::Actor*>> corpses;
			std::vector<NearbyPlant>                  listed;
			const float                               listRange2 = kNearbyRange * kNearbyRange;
			tes->ForEachReferenceInRange(player, radius, [&](RE::TESObjectREFR* a_ref) {
				if (!a_ref) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				if (tuning.deadBodies && a_ref->GetFormType() == RE::FormType::ActorCharacter && a_ref != player) {
					auto* const actor = static_cast<RE::Actor*>(a_ref);
					if (actor->IsDead() && !actor->IsDisabled() && actor->Get3D()) {
						if (const float d2 = actor->GetPosition().GetSquaredDistance(here); d2 <= range2) {
							corpses.emplace_back(d2, actor);
						}
					}
					return RE::BSContainer::ForEachResult::kContinue;
				}
				Candidate        c;
				std::string_view why;
				const bool       ok = MakeCandidate(a_ref, c, why);
				if (ok) {
					found.push_back(c);
				}
				if (!ok && why.empty()) {
					return RE::BSContainer::ForEachResult::kContinue;  // no plant-like object at all
				}
				const float d2 = a_ref->GetPosition().GetSquaredDistance(here);
				// for the Nearby plants page: what moves, and what was ignored there (to bring it back); the distance
				// stays squared until the nearest are picked
				if (const bool ignored = !ok && why == kIgnoredWhy; (ok || ignored) && d2 < listRange2) {
					const auto* const base = a_ref->GetBaseObject();
					const auto        known = bases.find(base);
					const auto        kind = ok ? c.kind : known != bases.end() ? known->second.kind : Settings::kOther;
					listed.push_back({ a_ref->GetFormID(), base->GetFormID(), kind, d2, ignored });
				}
				// detailed log: every plant-like object right next to you once, moving or not and why
				if (tuning.debugLog && d2 < 300.0f * 300.0f && nearLogged.size() < 300 &&
					nearLogged.insert(a_ref->GetFormID()).second) {
					auto* const base = a_ref->GetBaseObject();
					const auto  model = base ? ModelOf(base) : nullptr;
					if (ok) {
						logs::debug("near you: ref {:08X} {} ({}): moves as {}, detection radius {:.0f}, height {:.0f}, base {:.0f} below you",
							a_ref->GetFormID(), base->GetFormEditorID(), model ? model : "", Settings::kKindNames[c.kind], c.radius, c.height, here.z - c.center.z);
					} else {
						logs::debug("near you: ref {:08X} {} ({}): not moved: {}", a_ref->GetFormID(), base ? base->GetFormEditorID() : "", model ? model : "", why);
					}
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			AddCorpses(corpses);
			{
				const auto shown = std::min(listed.size(), kNearbyShown);
				std::ranges::partial_sort(listed, listed.begin() + static_cast<std::ptrdiff_t>(shown), {}, &NearbyPlant::distance);
				listed.resize(shown);
				for (auto& plant : listed) {
					plant.distance = std::sqrt(plant.distance);
				}
				std::scoped_lock guard(nearbyLock);
				nearbyShown = std::move(listed);
			}
			if (movers.empty()) {
				return;
			}
			for (const auto& c : found) {
				for (const auto& m : movers) {
					const float reach = c.radius + m.radius + m.half + kNearMargin;
					const float dx = c.center.x - m.pos.x;
					const float dy = c.center.y - m.pos.y;
					if (dx * dx + dy * dy < reach * reach) {
						nearList.push_back(c);
						++kinds[c.kind];
						break;
					}
				}
			}
			for (std::size_t i = 0; i < Settings::kKinds; ++i) {
				statusKinds[i] = kinds[i];
			}
		}

		// ---- the lean

		// shear: points keep their height share, the top moves sideways, z shrinks so stems keep their length
		RE::NiMatrix3 LeanMatrix(RE::NiPoint2 a_lean)
		{
			RE::NiMatrix3 m;
			float         k2 = a_lean.x * a_lean.x + a_lean.y * a_lean.y;
			if (k2 > kMaxSin * kMaxSin) {
				const float f = kMaxSin / std::sqrt(k2);
				a_lean.x *= f;
				a_lean.y *= f;
				k2 = kMaxSin * kMaxSin;
			}
			if (k2 < 1e-12f) {
				return m;
			}
			m.entry[0][2] = a_lean.x;
			m.entry[1][2] = a_lean.y;
			m.entry[2][2] = std::sqrt(1.0f - k2);
			return m;
		}

		// world transforms and bounds only, parents first: NiAVObject::Update would also run the plant's animation
		// controllers at time 0 (its leaves' wind animation stood still while the plant leaned)
		void UpdateTransforms(RE::NiAVObject* a_object, RE::NiUpdateData& a_data)
		{
			a_object->UpdateWorldData(&a_data);
			if (auto* const node = a_object->AsNode()) {
				for (auto& child : node->GetChildren()) {
					if (child) {
						UpdateTransforms(child.get(), a_data);
					}
				}
			}
			a_object->UpdateWorldBound();
		}

		void UpdateNode(RE::NiAVObject* a_root, float a_inflate)
		{
			RE::NiUpdateData data;
			data.time = 0.0f;
			data.flags = RE::NiUpdateData::Flag::kDisableCollision;
			UpdateTransforms(a_root, data);
			if (a_inflate > 1.0f) {
				// culling spheres don't know about the shear: grow them so leaning tops aren't cut at the screen edge
				RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
					a_geometry->worldBound.radius *= a_inflate;
					return RE::BSVisit::BSVisitControl::kContinue;
				});
				a_root->worldBound.radius *= a_inflate;
			}
		}

		// a_node and every node above it up to a_top hold the sphere (culling is done from the top down)
		void Contain(RE::NiAVObject* a_node, RE::NiAVObject* a_top, RE::NiBound a_sphere)
		{
			for (auto* node = a_node; node; node = node->parent) {
				auto&       b = node->worldBound;
				const float d = b.center.GetDistance(a_sphere.center);
				if (b.radius >= d + a_sphere.radius) {
					return;  // already holds it, and so does every node above
				}
				if (b.radius <= 0.0f || a_sphere.radius >= d + b.radius) {
					b = a_sphere;
				} else {
					const float r = (d + b.radius + a_sphere.radius) * 0.5f;
					b.center = b.center + (a_sphere.center - b.center) * ((r - b.radius) / d);
					b.radius = r;
				}
				a_sphere = b;
				if (node == a_top) {
					return;
				}
			}
		}

		// the lean drawn: the push of bodies plus the sway of a gust. A gust sways the plant through its root node's
		// transform (top moves, base stays), never through its vertices: the game knows a node's previous transform,
		// so TAA and upscalers see the motion (rewriting vertices every frame made the leaves shimmer and trail)
		RE::NiPoint2 Shown(const Bent& a_b)
		{
			if (!a_b.gust.used) {
				return a_b.lean;
			}
			// tall trees sway less at the root: their top would travel far
			const float factor = a_b.height > 350.0f ? std::clamp(350.0f / a_b.height, 0.2f, 1.0f) : 1.0f;
			return a_b.lean + a_b.gust.tilt * factor;
		}

		// every frame: the game may have recomputed the bounds since our lean, without room for the leaning top
		void KeepBounds(Bent& a_b)
		{
			auto* const root = a_b.root.get();
			const auto  shown = Shown(a_b);
			const float k = std::min(std::sqrt(shown.x * shown.x + shown.y * shown.y), kMaxSin);
			const float inflate = 1.0f + 0.5f * k;
			RE::BSVisit::TraverseScenegraphGeometries(root, [&](RE::BSGeometry* a_geometry) {
				const auto& model = a_geometry->GetModelData().modelBound;
				const auto& w = a_geometry->world;
				RE::NiBound sphere;
				sphere.center = w.translate + w.rotate * (model.center * w.scale);
				sphere.radius = model.radius * w.scale * inflate;
				if (std::isfinite(sphere.radius) && sphere.radius > 0.0f) {
					Contain(a_geometry, root, sphere);
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		RE::NiTransform RootRest(const Bent& a_b)
		{
			auto* const     root = a_b.root.get();
			RE::NiTransform rest = root->local;
			rest.rotate = a_b.rest;
			if (a_b.hanging) {
				rest.translate = a_b.restTranslate;
			}
			if (const auto* parent = root->parent) {
				RE::NiTransform out;
				out.rotate = parent->world.rotate * rest.rotate;
				out.scale = parent->world.scale * rest.scale;
				out.translate = parent->world.translate + parent->world.rotate * (rest.translate * parent->world.scale);
				return out;
			}
			return rest;
		}

		// a_outer after a_inner (both may hold a sheared, non-orthonormal rotate)
		RE::NiTransform Combine(const RE::NiTransform& a_outer, const RE::NiTransform& a_inner)
		{
			RE::NiTransform out;
			out.rotate = a_outer.rotate * a_inner.rotate;
			out.scale = a_outer.scale * a_inner.scale;
			out.translate = a_outer.translate + a_outer.rotate * (a_inner.translate * a_outer.scale);
			return out;
		}

		// full inverse (the lean shears, so the transpose won't do)
		bool Invert(const RE::NiTransform& a_t, RE::NiTransform& a_out)
		{
			const auto& m = a_t.rotate.entry;
			const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
			const float c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
			const float c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
			const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
			if (std::abs(det) < 1e-8f || std::abs(a_t.scale) < 1e-6f) {
				return false;
			}
			const float inv = 1.0f / det;
			auto&       r = a_out.rotate.entry;
			r[0][0] = c00 * inv;
			r[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inv;
			r[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inv;
			r[1][0] = c01 * inv;
			r[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inv;
			r[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inv;
			r[2][0] = c02 * inv;
			r[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inv;
			r[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inv;
			a_out.scale = 1.0f / a_t.scale;
			a_out.translate = (a_out.rotate * a_t.translate) * -a_out.scale;
			return true;
		}

		bool Same(const RE::NiTransform& a_a, const RE::NiTransform& a_b)
		{
			return a_a.rotate == a_b.rotate && a_a.translate == a_b.translate && a_a.scale == a_b.scale;
		}

		// rocks in the plant's model: the parts the plant grows out of, found once when it starts to move
		void FindPins(Bent& a_b)
		{
			if (a_b.hanging) {
				return;  // hangs from above: whatever is up there swings with it
			}
			RE::BSVisit::TraverseScenegraphGeometries(a_b.root.get(), [&](RE::BSGeometry* a_geometry) {
				if (a_geometry->parent && Branches::Ground(a_geometry)) {
					a_b.pins.push_back({ RE::NiPointer<RE::NiAVObject>(a_geometry), a_geometry->local, a_geometry->local });
				}
				return RE::BSVisit::BSVisitControl::kContinue;
			});
		}

		// after the root has moved: each rock gets the local transform that puts it back where it rests
		void HoldPins(Bent& a_b)
		{
			if (a_b.pins.empty()) {
				return;
			}
			auto* const      root = a_b.root.get();
			RE::NiUpdateData data;
			data.time = 0.0f;
			data.flags = RE::NiUpdateData::Flag::kDisableCollision;
			const auto rootRest = RootRest(a_b);
			for (auto& pin : a_b.pins) {
				auto* const object = pin.object.get();
				auto* const parent = object ? object->parent : nullptr;
				if (!parent) {
					continue;
				}
				if (!Same(object->local, pin.written)) {
					pin.rest = object->local;  // the game set it anew: that's its rest now
				}
				// where it rests in the world: the root at rest, then the (still) nodes down to it
				RE::NiTransform chain = pin.rest;
				auto*           node = parent;
				for (; node && node != root; node = node->parent) {
					chain = Combine(node->local, chain);
				}
				RE::NiTransform toParent;
				if (node != root || !Invert(parent->world, toParent)) {
					continue;
				}
				object->local = Combine(toParent, Combine(rootRest, chain));
				pin.written = object->local;
				object->UpdateWorldData(&data);
				object->UpdateWorldBound();
			}
		}

		void ReleasePins(Bent& a_b)
		{
			for (auto& pin : a_b.pins) {
				if (auto* const object = pin.object.get(); object && Same(object->local, pin.written)) {
					object->local = pin.rest;
				}
			}
		}

		void Apply(Bent& a_b)
		{
			auto* const root = a_b.root.get();
			const auto  drawn = Shown(a_b);
			const auto  lean = LeanMatrix(drawn);
			RE::NiMatrix3 parent;
			if (root->parent) {
				parent = root->parent->world.rotate;
			}
			if (a_b.hanging) {
				// swings from its top: the tips go the way the lean points (away from the body), the top stays put
				const auto     swing = LeanMatrix({ -drawn.x, -drawn.y });
				const auto     restWorld = RootRest(a_b);
				const auto     pivot = restWorld.translate + restWorld.rotate * (a_b.pivot * restWorld.scale);
				const auto     moved = pivot + swing * (restWorld.translate - pivot);
				RE::NiPoint3   offset = moved - restWorld.translate;
				float          parentScale = 1.0f;
				if (root->parent) {
					parentScale = std::max(root->parent->world.scale, 1e-4f);
				}
				offset = parent.Transpose() * offset * (1.0f / parentScale);
				root->local.rotate = parent.Transpose() * swing * parent * a_b.rest;
				root->local.translate = a_b.restTranslate + offset;
				a_b.writtenTranslate = root->local.translate;
			} else {
				// the lean is in world space: carry it into the parent's frame, then put it before the plant's own rotation
				root->local.rotate = parent.Transpose() * lean * parent * a_b.rest;
			}
			a_b.written = root->local.rotate;
			a_b.shown = drawn;
			const float k = std::sqrt(drawn.x * drawn.x + drawn.y * drawn.y);
			UpdateNode(root, 1.0f + 0.5f * k);
			HoldPins(a_b);
		}

		void Restore(Bent& a_b)
		{
			a_b.branches.reset();  // the meshes get their shared vertex buffers back
			auto* const root = a_b.root.get();
			if (!root) {
				return;
			}
			const auto ref = a_b.handle.get();
			if (ref && ref->Get3D() == root) {
				if (root->local.rotate == a_b.written) {
					root->local.rotate = a_b.rest;
					if (a_b.hanging && root->local.translate == a_b.writtenTranslate) {
						root->local.translate = a_b.restTranslate;
					}
				}
				ReleasePins(a_b);
				UpdateNode(root, 1.0f);
			}
		}

		void RestoreAll()
		{
			for (auto& [id, b] : bent) {
				Restore(b);
			}
			bent.clear();
			statusBending = 0;
		}

		// spring toward the target: critically damped while pushed, springy while standing back up
		void Spring(Bent& a_b, float a_dt)
		{
			const float back = a_b.hanging ? kHangReturnTime : kReturnTime;
			const float omega = 4.0f / (a_b.pushed ? kPushTime : back);
			const float zeta = a_b.pushed ? 1.0f : 1.0f - 0.8f * (a_b.hanging ? kHangSpringiness : kSpringiness);
			const int   steps = std::clamp(static_cast<int>(std::ceil(a_dt / kSubstep)), 1, 12);
			const float h = a_dt / static_cast<float>(steps);
			for (int i = 0; i < steps; ++i) {
				const float ax = omega * omega * (a_b.target.x - a_b.lean.x) - 2.0f * zeta * omega * a_b.vel.x;
				const float ay = omega * omega * (a_b.target.y - a_b.lean.y) - 2.0f * zeta * omega * a_b.vel.y;
				a_b.vel.x += ax * h;
				a_b.vel.y += ay * h;
				a_b.lean.x += a_b.vel.x * h;
				a_b.lean.y += a_b.vel.y * h;
			}
		}

		// the body reaches the plant's height: plants on the ground from below their foot up to most of their height;
		// hanging ones where the body (feet to head) meets them, from their lowest tip to where they hang from
		bool HeightMeets(const Candidate& a_c, const Mover& a_m)
		{
			if (a_c.kind == Settings::kHanging || a_c.kind == Settings::kIvy) {
				return a_m.pos.z + a_m.height > a_c.center.z + 10.0f && a_m.pos.z < a_c.topZ;
			}
			const float dz = a_m.pos.z - a_c.center.z;
			return dz >= -100.0f && dz <= std::max(a_c.height * 0.85f, 50.0f);  // not on a bridge above it, or below a cliff plant
		}

		// how a plant is pushed by everyone in its detection area (sine of the lean, world x/y); zero if nobody
		RE::NiPoint2 Push(const Candidate& a_c, RE::NiPoint2& a_lastDir)
		{
			RE::NiPoint2 push{};
			for (const auto& m : movers) {
				if (!m.valid || !HeightMeets(a_c, m)) {
					continue;
				}
				const float reach = a_c.radius + m.radius;
				const auto  from = FromBody(m, a_c.center);
				const float dx = from.x;
				const float dy = from.y;
				const float d2 = dx * dx + dy * dy;
				if (d2 >= reach * reach) {
					continue;
				}
				const float dist = std::sqrt(d2);
				const float o = 1.0f - dist / reach;
				const float w = o * o * (3.0f - 2.0f * o);  // eases in at the edge of the area
				const float speed = std::sqrt(m.vel.x * m.vel.x + m.vel.y * m.vel.y);

				RE::NiPoint2 dir = dist > 0.5f ? RE::NiPoint2{ dx / dist, dy / dist } : a_lastDir;
				if (speed > 5.0f) {
					// walking through drags the plant along: lean toward the walking direction too
					const float along = tuning.movement * std::min(speed / 250.0f, 1.0f) * 0.9f;
					dir.x += m.vel.x / speed * along;
					dir.y += m.vel.y / speed * along;
				}
				const float len = std::sqrt(dir.x * dir.x + dir.y * dir.y);
				if (len < 1e-3f) {
					continue;  // pulled both ways evenly: let the plant's own spring decide
				}
				dir.x /= len;
				dir.y /= len;
				a_lastDir = dir;
				const float gain = w * (0.85f + 0.15f * std::min(speed / 300.0f, 1.0f));
				push.x += dir.x * gain;
				push.y += dir.y * gain;
			}
			const float len = std::sqrt(push.x * push.x + push.y * push.y);
			if (len > 1.0f) {
				push.x /= len;
				push.y /= len;
			}
			return push;
		}

		float MaxSin(Kind a_kind)
		{
			const float degrees = kMaxAngle[a_kind] * tuning.kinds[a_kind].strength * kLean;
			return std::min(std::sin(degrees * std::numbers::pi_v<float> / 180.0f), kMaxSin);
		}

		// bodies close enough to touch the plant's branches (mover indexes)
		int Touching(const Candidate& a_c, std::array<std::size_t, 3>& a_out)
		{
			int n = 0;
			for (std::size_t i = 0; i < movers.size() && n < 3; ++i) {
				const auto& m = movers[i];
				if (!m.valid || !HeightMeets(a_c, m)) {
					continue;
				}
				const float reach = a_c.fullRadius + m.radius * 2.4f * tuning.partingWidth;
				const auto  from = FromBody(m, a_c.center);
				if (from.x * from.x + from.y * from.y < reach * reach) {
					a_out[n++] = i;
				}
			}
			return n;
		}

		void Touch(Bent& a_b, const Mover& a_m, const Candidate& a_c)
		{
			auto& slots = a_b.slots;
			auto  slot = std::ranges::find(slots, a_m.handle, &Bent::Slot::who);
			if (slot == slots.end() || !slot->used) {
				slot = std::ranges::find(slots, false, &Bent::Slot::used);
			}
			if (slot == slots.end()) {
				// all three taken: the one springing back the least
				slot = std::ranges::min_element(slots, {}, [](const Bent::Slot& a_s) {
					return a_s.touching ? FLT_MAX : std::abs(a_s.contact.amount);
				});
				if (slot->touching) {
					return;
				}
			}
			if (!slot->used || slot->who != a_m.handle) {
				slot->contact.amount = 0.0f;
				slot->vel = 0.0f;
				slot->rustle = 0.85f;  // walking in rustles soon
				slot->snap = 0.45f;
			}
			slot->who = a_m.handle;
			slot->used = true;
			slot->touching = true;
			// the plant's own size (without the detection area), its inner part: not just near its outermost twigs
			const auto  from = FromBody(a_m, a_c.center);
			const float core = a_c.fullRadius / std::max(tuning.reach, 0.05f) * 0.6f + a_m.radius * 0.5f;
			slot->inside = !a_c.big && from.x * from.x + from.y * from.y < core * core;
			auto& c = slot->contact;
			c.feet = a_m.pos;
			c.radius = a_m.radius;
			c.axis = a_m.axis;
			c.half = a_m.half;
			c.height = a_m.height;
			const float speed = std::sqrt(a_m.vel.x * a_m.vel.x + a_m.vel.y * a_m.vel.y);
			const float drag = speed > 5.0f ? tuning.movement * std::min(speed / 250.0f, 1.0f) / speed : 0.0f;
			c.drag = { a_m.vel.x * drag, a_m.vel.y * drag };
			c.vel = a_m.vel;
		}

		// contact springs: in while touched, back (with springiness) after; true while any is in use
		bool SpringSlots(Bent& a_b, float a_dt)
		{
			bool any = false;
			for (auto& slot : a_b.slots) {
				if (!slot.used) {
					continue;
				}
				const float omega = 4.0f / (slot.touching ? kPushTime : kReturnTime);
				const float zeta = slot.touching ? 1.0f : 1.0f - 0.8f * kSpringiness;
				const float target = slot.touching ? 1.0f : 0.0f;
				const int   steps = std::clamp(static_cast<int>(std::ceil(a_dt / kSubstep)), 1, 12);
				const float h = a_dt / static_cast<float>(steps);
				for (int i = 0; i < steps; ++i) {
					slot.vel += (omega * omega * (target - slot.contact.amount) - 2.0f * zeta * omega * slot.vel) * h;
					slot.contact.amount += slot.vel * h;
				}
				if (!slot.touching && std::abs(slot.contact.amount) < 1e-3f && std::abs(slot.vel) < 1e-2f) {
					slot = {};
					continue;
				}
				any = true;
			}
			return any;
		}

		bool GustActive(const Bent& a_b) { return a_b.gust.used; }

		int attachBudget{ 0 };  // plants only a gust touches get their branch copies a few per frame (no hitch)

		// the gust as a contact for the branches: everything from the plant's foot to its top, pushed along the gust
		Branches::Contact GustContact(const Bent& a_b)
		{
			Branches::Contact c;
			const auto&       base = a_b.root->world.translate;
			const auto&       g = a_b.gust;
			const float       angle = std::sqrt(g.tilt.x * g.tilt.x + g.tilt.y * g.tilt.y);
			c.feet = { base.x, base.y, base.z - 20.0f };
			c.radius = 1.0f;
			c.height = std::min(a_b.height + 60.0f, g.top + 20.0f);
			c.drag = angle > 1e-7f ? g.tilt / angle : g.dir;
			c.vel = g.dir * g.drift;
			c.amount = 0.0f;  // the branches don't bend (see Shown): this contact only shakes bits loose
			c.gust = true;
			c.burst = a_b.gust.burst;
			return c;
		}

		void Parting(Bent& a_b, bool a_slotsInUse, bool a_gustOnly, float a_dt)
		{
			if (tuning.parting <= 0.0f || a_b.hanging) {
				if (a_b.branches) {
					a_b.branches.reset();
					a_b.shown = { 1e3f, 1e3f };  // bounds back
				}
				return;
			}
			const bool busy = a_b.branches && Branches::Busy(*a_b.branches);
			if (!a_slotsInUse && !busy) {
				if (a_b.branches) {
					// the branches stand as they grew again: the game's own mesh (and its wind) takes over right away,
					// even if the whole plant still leans back; a later touch parts it again
					a_b.branches.reset();
					a_b.branchesTried = false;
					a_b.shown = { 1e3f, 1e3f };
				}
				return;
			}
			// big trees are heavy (thousands of vertices each): two at a time
			const bool bigRoom = !a_b.big || std::ranges::count_if(bent, [](const auto& a_e) { return a_e.second.big && a_e.second.branches; }) < 2;
			if (!a_b.branches && !a_b.branchesTried && bigRoom && Branches::Attached() < tuning.maxBranchPlants &&
				(!a_gustOnly || attachBudget > 0)) {
				if (a_gustOnly) {
					--attachBudget;
				}
				a_b.branchesTried = true;
				a_b.branches = Branches::Attach(a_b.root.get(), RootRest(a_b), tuning.particles > 0.0f, a_b.kind == Settings::kIvy);
				if (!a_b.branches && Branches::Waiting()) {
					a_b.branchesTried = false;  // its model is still worked out in the background: again next frame
				}
				if (a_b.branches) {
					a_b.shown = { 1e3f, 1e3f };  // update the node: its culling bounds grew
				}
			}
			if (a_b.branches) {
				std::array<Branches::Contact, 4> contacts{};
				std::size_t                      n = 0;
				for (const auto& slot : a_b.slots) {
					if (slot.used) {
						contacts[n++] = slot.contact;
					}
				}
				if (GustActive(a_b) && a_b.gust.burst > 0.0f) {
					contacts[n++] = GustContact(a_b);
					a_b.gust.burst = 0.0f;  // shaken loose once
				}
				const Branches::BitTuning bits{ tuning.particles, tuning.particleLife, tuning.particleSize };
				// bushes and young trees: stiffer, longer branches, pushed further so it shows
				// (ivy: its kind's strength, 0.5 by default = as far as other leaves)
				const float kindScale = a_b.kind == Settings::kBushes ? 1.35f :
				                        a_b.kind == Settings::kTrees  ? 1.6f :
				                        a_b.kind == Settings::kIvy    ? 2.0f * tuning.kinds[Settings::kIvy].strength :
				                                                        1.0f;
				Branches::Deform(*a_b.branches, std::span(contacts.data(), n), tuning.parting * kindScale, tuning.partingWidth, bits, a_dt);
			}
		}

		std::minstd_rand rng{ 0x5170 };

		float Random(float a_min, float a_max)
		{
			return std::uniform_real_distribution<float>(a_min, a_max)(rng);
		}

		float Gauss(float a_sigma)
		{
			return std::normal_distribution<float>(0.0f, a_sigma)(rng);
		}

		constexpr float kSnowRate = 4.0f;  // snow shakes per second per body walking through, at walking speed (1-2 flakes each)

		// walking through a snowy plant shakes a little powder off the branches touched
		void ShakeSnow(Bent& a_b, float a_dt)
		{
			if (!a_b.snowy || tuning.snow <= 0.0f) {
				return;
			}
			auto* const tes = RE::TES::GetSingleton();
			const float base = a_b.root->world.translate.z;
			for (auto& slot : a_b.slots) {
				const auto& c = slot.contact;
				const float speed = std::sqrt(c.vel.x * c.vel.x + c.vel.y * c.vel.y);
				if (!slot.used || !slot.touching || c.amount < 0.2f || speed < 25.0f) {
					slot.snow = 0.0f;
					continue;
				}
				slot.snow += a_dt * kSnowRate * tuning.snow * std::min(speed / 200.0f, 1.5f);
				for (; slot.snow >= 1.0f; slot.snow -= 1.0f) {
					RE::NiPoint3 at;
					if (!a_b.branches || !Branches::BranchPoint(*a_b.branches, c, tuning.partingWidth, at)) {
						// no parted mesh to pick from: somewhere in the plant beside the body
						const float angle = Random(0.0f, 6.2832f);
						const float out = c.radius * Random(1.0f, 2.2f);
						const float top = std::max(std::min(a_b.height, c.height + 20.0f), 30.0f);
						const float along = c.half * Random(-1.0f, 1.0f);
						at = c.feet + RE::NiPoint3{ std::cos(angle) * out + c.axis.x * along, std::sin(angle) * out + c.axis.y * along, top * Random(0.35f, 0.9f) };
					}
					float ground = base;
					if (float land = 0.0f; tes && tes->GetLandHeight(at, land) && land < at.z && std::abs(land - base) < 150.0f) {
						ground = land;
					}
					const int count = Random(0.0f, 1.0f) < 0.4f ? 2 : 1;
					for (int i = 0; i < count; ++i) {
						const RE::NiPoint3 vel{ c.vel.x * 0.15f + Gauss(15.0f), c.vel.y * 0.15f + Gauss(15.0f), Random(-35.0f, 15.0f) };
						Snow::Spawn(at + RE::NiPoint3{ Gauss(3.0f), Gauss(3.0f), Gauss(2.0f) }, vel, ground);
					}
				}
			}
		}

		float gameClock{ 0.0f };  // seconds the game ran (paused menus don't count)

		constexpr float kRustleRate = 0.75f;  // leaf rustles per second per plant at a run (fewer walking)
		constexpr float kSnapRate = 0.8f;     // twig cracks per second per bush or tree
		constexpr float kRustleGap = 1.1f;    // seconds between two rustles of the same person, whatever plants they're in

		std::unordered_map<std::uint32_t, float> lastRustle;  // per person: game clock of their last rustle

		// leaves rustle as someone walks through, twigs crack now and then in bushes and trees; only while leaves or
		// branches are really in the body (the parted area around it reaches farther, and big trees are wide)
		void MakeSounds(Bent& a_b, float a_dt)
		{
			const bool woody = a_b.kind == Settings::kBushes || a_b.kind == Settings::kTrees || a_b.kind == Settings::kOther;
			const bool leaves = tuning.sounds && tuning.leafSounds > 0.0f;
			const bool snaps = tuning.sounds && woody && tuning.branchSounds > 0.0f;
			if (a_b.grass || (!leaves && !snaps)) {
				return;
			}
			const auto center = a_b.root->world.translate;
			for (auto& slot : a_b.slots) {
				const auto& c = slot.contact;
				const float speed = std::sqrt(c.vel.x * c.vel.x + c.vel.y * c.vel.y);
				if (!slot.used || !slot.touching || c.amount < 0.2f || speed < 25.0f) {
					continue;
				}
				const float pace = std::clamp(speed / 160.0f, 0.4f, 1.3f);
				slot.rustle += a_dt * kRustleRate * pace;
				if (snaps) {
					slot.snap += a_dt * kSnapRate * pace;
				}
				const bool rustleDue = leaves && slot.rustle >= 1.0f;
				const bool snapDue = snaps && slot.snap >= 1.0f;
				if (!rustleDue && !snapDue) {
					continue;
				}
				RE::NiPoint3 at;
				bool         contact;
				if (a_b.branches) {
					contact = Branches::Touches(*a_b.branches, c, at);
				} else {
					// no mesh copy to look at: well inside the plant, sounding at about hip height
					contact = slot.inside;
					at = c.feet + (center - c.feet) * 0.35f;
					at.z = c.feet.z + std::clamp(std::min(a_b.height, c.height) * 0.45f, 10.0f, 70.0f);
				}
				if (!contact) {
					// try again a moment later
					slot.rustle = std::min(slot.rustle, 0.85f);
					slot.snap = std::min(slot.snap, 0.85f);
					continue;
				}
				if (rustleDue) {
					slot.rustle = -Random(0.0f, 0.6f);
					auto& last = lastRustle[slot.who.native_handle()];
					if (gameClock - last >= kRustleGap || gameClock < last) {
						last = gameClock;
						const float size = a_b.kind == Settings::kPlants || a_b.kind == Settings::kHarvest ? 0.85f : 1.0f;
						Sounds::Play(Sounds::Sound::kLeaves, at, tuning.leafSounds * size * std::clamp(0.7f + speed / 500.0f, 0.7f, 1.0f) * Random(0.7f, 1.0f));
					}
				}
				if (snapDue) {
					slot.snap = -Random(0.0f, 0.8f);
					Sounds::Play(Sounds::Sound::kBranch, at, tuning.branchSounds * std::clamp(0.75f + speed / 500.0f, 0.75f, 1.0f) * Random(0.75f, 1.0f));
				}
			}
			if (lastRustle.size() > 64) {
				std::erase_if(lastRustle, [](const auto& a_entry) { return gameClock - a_entry.second > kRustleGap; });
			}
		}

		// ---- gusts: weapon swings and shouts

		constexpr float kGustOmega = 2.0f * std::numbers::pi_v<float> * 0.85f;  // the branches sway a bit under once a second
		constexpr float kGustDamping = 0.35f;                                   // and calm down over 2-3 s
		constexpr float kGustPulse = 0.22f;   // seconds the push of a hit takes to die away
		constexpr float kGustEaseIn = 0.09f;  // and to build up (no sudden start)
		constexpr float kSwingTilt = 0.042f;  // ~2.4 deg: how far branches lean out from a swing (full strength)
		constexpr float kShoutTilt = 0.10f;   // ~6 deg from a shout
		constexpr float kPulseGain = 1.7f;    // the spring reaches about 1/1.7 of a short push
		constexpr std::size_t kMaxGustPlants = 40;   // nearest plants a swing or shout sways
		constexpr std::size_t kSwingBitPlants = 3;   // of those, leaves fall from this many
		constexpr std::size_t kShoutBitPlants = 5;
		constexpr float kSwingCooldown = 0.35f;  // one gust per attack (weaponSwing, preHitFrame, HitFrame come together)
		constexpr float kShoutCooldown = 1.0f;
		constexpr float kShoutRange = 1400.0f;
		constexpr float kShoutCone = 0.766f;     // cos 40 deg: the shout's cone, full strength
		constexpr float kShoutAround = 300.0f;   // and everything this close, a little
		constexpr std::size_t kMaxWatched = 12;  // nearest actors whose attacks are watched (and you)

		struct Signal
		{
			RE::FormID who{ 0 };
			bool       shout{ false };
		};
		std::mutex          signalLock;
		std::vector<Signal> signals;  // from the event sinks (any thread), handled in Update

		std::unordered_map<RE::FormID, const void*> watched;   // actor -> the 3D its animation sink was added for
		std::unordered_map<RE::FormID, float>       lastGust;  // actor -> game time of its last swing or shout
		int                                         gustsLogged{ 0 };

		bool SameText(std::string_view a_a, std::string_view a_b)
		{
			return a_a.size() == a_b.size() && std::ranges::equal(a_a, a_b, [](char a, char b) {
				return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
			});
		}

		std::atomic<bool> listening{ false };  // swings or shouts on, mod enabled

		void Queue(Signal a_signal)
		{
			if (!listening) {
				return;
			}
			std::scoped_lock guard(signalLock);
			if (signals.size() < 64) {
				signals.push_back(a_signal);
			}
		}

		class EventSink :
			public RE::BSTEventSink<RE::BSAnimationGraphEvent>,
			public RE::BSTEventSink<RE::TESSpellCastEvent>
		{
		public:
			static EventSink* GetSingleton()
			{
				static EventSink sink;
				return &sink;
			}

			// attacks: vanilla "weaponSwing" / "weaponLeftSwing", and "preHitFrame" / "HitFrame", which MCO / SCAR
			// attacks send even when they leave weaponSwing out; some shout behaviors announce the shout here
			RE::BSEventNotifyControl ProcessEvent(const RE::BSAnimationGraphEvent* a_event, RE::BSTEventSource<RE::BSAnimationGraphEvent>*) override
			{
				if (!a_event || !a_event->tag.c_str() || !a_event->holder) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const std::string_view tag(a_event->tag.c_str());
				if (SameText(tag, "weaponSwing") || SameText(tag, "weaponLeftSwing") || SameText(tag, "preHitFrame") || SameText(tag, "HitFrame")) {
					Queue({ a_event->holder->GetFormID(), false });
				} else if (SameText(tag, "Voice_SpellFire_Event") || SameText(tag, "ShoutRelease")) {
					Queue({ a_event->holder->GetFormID(), true });
				}
				return RE::BSEventNotifyControl::kContinue;
			}

			// shouts: any voice power cast (yours, NPCs', dragons')
			RE::BSEventNotifyControl ProcessEvent(const RE::TESSpellCastEvent* a_event, RE::BSTEventSource<RE::TESSpellCastEvent>*) override
			{
				if (!a_event || !a_event->object) {
					return RE::BSEventNotifyControl::kContinue;
				}
				const auto* spell = RE::TESForm::LookupByID<RE::SpellItem>(a_event->spell);
				if (spell && spell->GetSpellType() == RE::MagicSystem::SpellType::kVoicePower) {
					Queue({ a_event->object->GetFormID(), true });
				}
				return RE::BSEventNotifyControl::kContinue;
			}
		};

		void Unwatch(RE::FormID a_id)
		{
			if (auto* const actor = RE::TESForm::LookupByID<RE::Actor>(a_id)) {
				actor->RemoveAnimationGraphEventSink(EventSink::GetSingleton());
			}
		}

		void UnwatchAll()
		{
			for (const auto& [id, root] : watched) {
				Unwatch(id);
			}
			watched.clear();
			std::scoped_lock guard(signalLock);
			signals.clear();
		}

		// you and the nearest living actors get the animation event sink; a new 3D brings new graphs, so it's added again
		void UpdateWatched()
		{
			if (!tuning.swings && !tuning.shouts) {
				UnwatchAll();
				return;
			}
			auto* const player = RE::PlayerCharacter::GetSingleton();
			const auto  here = player->GetPosition();
			const float range2 = tuning.actorRange * tuning.actorRange;
			std::vector<std::pair<float, RE::Actor*>> found{ { -1.0f, player } };
			if (auto* const lists = RE::ProcessLists::GetSingleton()) {
				for (const auto& handle : lists->highActorHandles) {
					const auto ptr = handle.get();
					auto* const actor = ptr.get();
					if (!actor || actor == player || actor->IsDead() || actor->IsDisabled() || !actor->Get3D()) {
						continue;
					}
					if (const float d2 = actor->GetPosition().GetSquaredDistance(here); d2 <= range2) {
						found.emplace_back(d2, actor);
					}
				}
			}
			const auto keep = std::min(found.size(), kMaxWatched + 1);
			std::ranges::partial_sort(found, found.begin() + keep, {}, &std::pair<float, RE::Actor*>::first);
			std::unordered_map<RE::FormID, const void*> next;
			for (std::size_t i = 0; i < keep; ++i) {
				auto* const actor = found[i].second;
				const void* root = actor->Get3D(false);
				const auto  id = actor->GetFormID();
				const auto  old = watched.find(id);
				if (old != watched.end() && old->second == root) {
					next.emplace(id, root);
					continue;
				}
				actor->RemoveAnimationGraphEventSink(EventSink::GetSingleton());
				if (root && actor->AddAnimationGraphEventSink(EventSink::GetSingleton())) {
					next.emplace(id, root);
				}
			}
			for (const auto& [id, root] : watched) {
				if (!next.contains(id)) {
					Unwatch(id);
				}
			}
			watched = std::move(next);
		}

		Bent* BentFor(const Candidate& a_c)
		{
			if (const auto it = bent.find(a_c.id); it != bent.end()) {
				return &it->second;
			}
			const auto  ref = a_c.handle.get();
			auto* const root = ref ? ref->Get3D() : nullptr;
			if (!root) {
				return nullptr;
			}
			Bent b;
			b.handle = a_c.handle;
			b.kind = a_c.kind;
			b.big = a_c.big;
			b.snowy = a_c.snowy;
			b.grass = a_c.grass;
			b.height = a_c.height;
			b.hanging = a_c.kind == Settings::kHanging;
			b.pivot = a_c.pivot;
			b.root = RE::NiPointer<RE::NiAVObject>(root);
			b.rest = root->local.rotate;
			b.written = root->local.rotate;
			b.restTranslate = root->local.translate;
			b.writtenTranslate = root->local.translate;
			FindPins(b);
			if (tuning.debugLog && bentLogged < 60) {
				++bentLogged;
				const auto* base = ref->GetBaseObject();
				logs::debug("bending {:08X} {} ({}){}", a_c.id, base ? base->GetFormEditorID() : "", Settings::kKindNames[a_c.kind], b.pins.empty() ? std::string() : std::format(", {} rock part(s) held still", b.pins.size()));
			}
			return &bent.emplace(a_c.id, std::move(b)).first->second;
		}

		// a gust reaches a plant: its branches sway away along a_dir, a few bits come loose, the plant sways a little
		void Hit(const Candidate& a_c, RE::NiPoint2 a_dir, float a_power, bool a_shout, float a_height, bool a_bits)
		{
			auto* const b = BentFor(a_c);
			if (!b) {
				return;
			}
			auto&       g = b->gust;
			const float power = std::clamp(a_power, 0.0f, 1.0f) * tuning.gustStrength;
			// the push adds to what is left of earlier ones (a combo keeps it swaying, never jerks it), up to a limit
			const float tilt = (a_shout ? kShoutTilt : kSwingTilt) * kPulseGain;
			g.pulse += a_dir * (tilt * power);
			const float limit = kShoutTilt * kPulseGain * std::max(tuning.gustStrength, 0.1f);
			if (const float len = std::sqrt(g.pulse.x * g.pulse.x + g.pulse.y * g.pulse.y); len > limit) {
				g.pulse *= limit / len;
			}
			g.dir = a_dir;
			g.drift = std::max(g.used ? g.drift : 0.0f, a_shout ? 90.0f : 30.0f);
			// a swing reaches about as high as the one swinging, a shout the whole plant
			g.top = std::max(g.used ? g.top : 0.0f, a_shout ? 1e5f : a_height * 1.5f);
			if (a_bits && tuning.particles > 0.0f && tuning.parting > 0.0f && !a_c.grass && !a_c.big) {
				g.burst += power * (a_shout ? Random(1.0f, 2.5f) : Random(0.3f, 1.0f));
				g.bits = true;
			}
			g.used = true;
		}

		float WeaponReach(RE::Actor* a_actor)
		{
			float reach = 0.7f;  // fists
			for (const bool left : { false, true }) {
				if (const auto* form = a_actor->GetEquippedObject(left); form && form->IsWeapon()) {
					reach = std::max(reach, static_cast<const RE::TESObjectWEAP*>(form)->weaponData.reach);
				}
			}
			return std::clamp(reach, 0.5f, 2.0f);
		}

		void Blow(RE::Actor* a_actor, bool a_shout)
		{
			auto* const tes = RE::TES::GetSingleton();
			if (!tes || !a_actor->Get3D()) {
				return;
			}
			const auto  origin = a_actor->GetPosition();
			const auto  facing = Facing(a_actor);
			const float size = std::clamp(a_actor->GetHeight() / 128.0f, 0.7f, 4.0f);
			const float height = std::clamp(a_actor->GetHeight(), 60.0f, 600.0f);
			const float reach = a_shout ? kShoutRange : (90.0f + 70.0f * WeaponReach(a_actor)) * size;
			struct Reached
			{
				Candidate    c;
				RE::NiPoint2 dir;
				float        power;
				float        edge;
			};
			std::vector<Reached> reached;
			tes->ForEachReferenceInRange(a_actor, reach + 260.0f, [&](RE::TESObjectREFR* a_ref) {
				Candidate        c;
				std::string_view why;
				if (!a_ref || !MakeCandidate(a_ref, c, why) || (!a_shout && c.big) || c.kind == Settings::kIvy) {
					return RE::BSContainer::ForEachResult::kContinue;  // a blade doesn't move a big tree
				}
				const float dz = c.center.z - origin.z;
				if (a_shout ? std::abs(dz) > 600.0f : (dz < -120.0f || dz > height)) {
					return RE::BSContainer::ForEachResult::kContinue;
				}
				RE::NiPoint2 from{ c.center.x - origin.x, c.center.y - origin.y };
				const float  dist = std::sqrt(from.x * from.x + from.y * from.y);
				const float  edge = std::max(dist - c.fullRadius, 0.0f);  // to the plant's nearest branches
				const auto   dir = dist > 1.0f ? from / dist : facing;
				const float  front = dir.x * facing.x + dir.y * facing.y;
				float        power = 0.0f;
				if (a_shout) {
					if (front >= kShoutCone && edge < kShoutRange) {
						power = std::pow(1.0f - edge / kShoutRange, 0.7f);
					} else if (edge < kShoutAround) {
						power = 0.5f * (1.0f - edge / kShoutAround);
					}
				} else if (edge < reach && (dist <= c.fullRadius || front > -0.1f)) {
					// in front (a plant you stand in counts from any side)
					power = 0.4f + 0.6f * (1.0f - edge / reach);
				}
				if (power > 0.02f) {
					reached.push_back({ c, dir, power, edge });
				}
				return RE::BSContainer::ForEachResult::kContinue;
			});
			// the nearest ones: a shout in a forest reaches hundreds of plants. Leaves fall only from the few closest
			// (each needs a copy of its mesh, too heavy for many at once)
			std::ranges::sort(reached, {}, &Reached::edge);
			const auto hits = std::min<std::size_t>(reached.size(), kMaxGustPlants);
			const auto withBits = a_shout ? kShoutBitPlants : kSwingBitPlants;
			for (std::size_t i = 0; i < hits; ++i) {
				Hit(reached[i].c, reached[i].dir, reached[i].power, a_shout, height, i < withBits);
			}
			if (hits > 0 && gustsLogged < 30) {
				++gustsLogged;
				logs::debug("{} of {}: {} plant{} sway", a_shout ? "shout" : "swing", a_actor->GetName(), hits, hits == 1 ? "" : "s");
			}
		}

		void HandleSignals()
		{
			std::vector<Signal> todo;
			{
				std::scoped_lock guard(signalLock);
				todo.swap(signals);
			}
			for (const auto& signal : todo) {
				if (signal.shout ? !tuning.shouts : !tuning.swings) {
					continue;
				}
				auto* const actor = RE::TESForm::LookupByID<RE::Actor>(signal.who);
				if (!actor || actor->IsDead() || actor->IsDisabled()) {
					continue;
				}
				// one gust per attack or shout (several events announce each)
				const auto key = signal.who ^ (signal.shout ? 0x80000000u : 0u);
				if (const auto it = lastGust.find(key); it != lastGust.end() && gameClock - it->second < (signal.shout ? kShoutCooldown : kSwingCooldown)) {
					continue;
				}
				lastGust[key] = gameClock;
				Blow(actor, signal.shout);
			}
			if (lastGust.size() > 256) {
				std::erase_if(lastGust, [](const auto& a_e) { return gameClock - a_e.second > 5.0f; });
			}
		}

		// the gust's own spring: pushed by the hit, sways back and forth around 0 and calms down
		void SpringGust(Bent& a_b, float a_dt)
		{
			auto& g = a_b.gust;
			if (!g.used) {
				return;
			}
			const int   steps = std::clamp(static_cast<int>(std::ceil(a_dt / kSubstep)), 1, 12);
			const float h = a_dt / static_cast<float>(steps);
			const float fade = std::exp(-h / kGustPulse);
			const float ease = 1.0f - std::exp(-h / kGustEaseIn);
			for (int i = 0; i < steps; ++i) {
				g.pulse *= fade;
				g.drive += (g.pulse - g.drive) * ease;
				g.vel += ((g.drive - g.tilt) * (kGustOmega * kGustOmega) - g.vel * (2.0f * kGustDamping * kGustOmega)) * h;
				g.tilt += g.vel * h;
			}
			const auto still = [](const RE::NiPoint2& a_v, float a_limit) { return a_v.x * a_v.x + a_v.y * a_v.y < a_limit * a_limit; };
			// let go only once it's still for real (2e-4 rad: a 100-unit branch 0.02 units off): no jump back
			if (still(g.tilt, 2e-4f) && still(g.vel, 2e-3f) && still(g.pulse, 1e-4f) && still(g.drive, 1e-4f) && g.burst <= 0.0f) {
				g = {};
			}
		}

		// the plants ignored on the Nearby plants page, as forms of this load order
		void ReadIgnored()
		{
			ignoredRefs.clear();
			ignoredBases.clear();
			for (const auto& key : tuning.ignoredRefs) {
				if (const auto* form = FormOf(key)) {
					ignoredRefs.insert(form->GetFormID());
				}
			}
			for (const auto& key : tuning.ignoredBases) {
				if (const auto* form = FormOf(key)) {
					ignoredBases.insert(form->GetFormID());
				}
			}
		}

		void ReadTuning()
		{
			if (const auto revision = Settings::Revision(); revision != tuningRevision) {
				tuning = Settings::Copy();
				tuningRevision = revision;
				sinceScan = kScanInterval;  // kinds or sizes may have changed
				ReadIgnored();
				Perf::SetOn(tuning.perfMonitor);
			}
		}
	}

	void Init()
	{
		tuning = Settings::Copy();
		tuningRevision = Settings::Revision();
		ReadIgnored();
		Perf::SetOn(tuning.perfMonitor);
		actorTypeNPC = RE::TESForm::LookupByEditorID<RE::BGSKeyword>("ActorTypeNPC");
		if (auto* const events = RE::ScriptEventSourceHolder::GetSingleton()) {
			events->AddEventSink<RE::TESSpellCastEvent>(EventSink::GetSingleton());
		}
		logs::info("ready: {} (people told from creatures by {})", tuning.enabled ? "on" : "off in the settings",
			actorTypeNPC ? "the ActorTypeNPC keyword" : "nothing, the keyword is missing: all actors count as creatures");
	}

	void Clear()
	{
		UnwatchAll();
		lastGust.clear();
		scripted.clear();  // another save: its references may differ
		RestoreAll();
		nearList.clear();
		movers.clear();
		scanned = false;
		sinceScan = kScanInterval;
		statusNearby = 0;
		statusMovers = 0;
		for (auto& k : statusKinds) {
			k = 0;
		}
	}

	void Update(float a_dt)
	{
		ReadTuning();
		Branches::Tick();  // retired buffers go even while the mod is off
		listening = tuning.enabled && (tuning.swings || tuning.shouts);
		if (!tuning.enabled) {
			if (wasEnabled) {
				Clear();
				wasEnabled = false;
				logs::info("turned off: every plant stands as before");
			}
			return;
		}
		wasEnabled = true;

		auto* const player = RE::PlayerCharacter::GetSingleton();
		if (!player || !player->Get3D() || !player->GetParentCell()) {
			return;
		}
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		gameClock += dt;

		sinceScan += dt;
		const auto here = player->GetPosition();
		if (sinceScan >= kScanInterval || !scanned || here.GetSquaredDistance(scanPos) > kRescanMove * kRescanMove) {
			sinceScan = 0.0f;
			scanPos = here;
			Perf::Timer timer(Perf::kScan);
			GatherMovers();
			Scan();
			UpdateWatched();
			scanned = true;
			statusNearby = static_cast<int>(nearList.size());
			statusMovers = static_cast<int>(movers.size());
		}
		MoveMovers(dt);
		HandleSignals();
		attachBudget = 2;
		if (nearList.empty() && bent.empty()) {
			return;  // nothing to touch, nothing springing back
		}

		for (auto& [id, b] : bent) {
			b.pushed = false;
			b.target = {};
			for (auto& slot : b.slots) {
				slot.touching = false;
			}
		}

		// who pushes what
		for (const auto& c : nearList) {
			auto it = bent.find(c.id);
			RE::NiPoint2 lastDir = it != bent.end() ? it->second.lastDir : RE::NiPoint2{ 1.0f, 0.0f };
			const auto   push = c.big || c.row ? RE::NiPoint2{} : Push(c, lastDir);
			std::array<std::size_t, 3> touching{};
			const int  touches = tuning.parting > 0.0f && c.kind != Settings::kHanging ? Touching(c, touching) : 0;
			if (push.x == 0.0f && push.y == 0.0f && touches == 0) {
				continue;
			}
			if (it == bent.end()) {
				if (!BentFor(c)) {
					continue;
				}
				it = bent.find(c.id);
			}
			for (int i = 0; i < touches; ++i) {
				Touch(it->second, movers[touching[i]], c);
			}
			if (push.x == 0.0f && push.y == 0.0f) {
				continue;
			}
			// plants that can't be parted (animated, skinned meshes) lean more instead
			const bool  unparted = it->second.branchesTried && !it->second.branches && tuning.parting > 0.0f;
			const float max = std::min(MaxSin(c.kind) * (unparted ? 1.4f : 1.0f), kMaxSin);
			it->second.lastDir = lastDir;
			it->second.pushed = true;
			it->second.target = { push.x * max, push.y * max };
		}

		// spring, draw, forget the ones standing still again
		for (auto it = bent.begin(); it != bent.end();) {
			auto&      b = it->second;
			const auto ref = b.handle.get();
			auto* const root = b.root.get();
			if (!ref || !root || ref->Get3D() != root || ref->IsDisabled()) {
				it = bent.erase(it);  // unloaded or replaced: the new 3D stands as loaded
				continue;
			}
			if (root->local.rotate != b.written || (b.hanging && root->local.translate != b.writtenTranslate)) {
				b.rest = root->local.rotate;  // the game turned it (moved by a script): that's its new rest
				b.written = b.rest;
				if (b.hanging) {
					b.restTranslate = root->local.translate;
					b.writtenTranslate = b.restTranslate;
				}
				b.shown = { 1e3f, 1e3f };
			}
			SpringGust(b, dt);
			Spring(b, dt);
			const bool  bodies = SpringSlots(b, dt);
			// branch copies: for bodies, and for a gust only while it has leaves to shake loose
			const bool  slotsInUse = bodies || (GustActive(b) && b.gust.burst > 0.0f);
			const float lean2 = b.lean.x * b.lean.x + b.lean.y * b.lean.y;
			const float vel2 = b.vel.x * b.vel.x + b.vel.y * b.vel.y;
			const bool  bitsFlying = b.branches && Branches::Busy(*b.branches);
			if (!b.pushed && !slotsInUse && !bitsFlying && !GustActive(b) && lean2 < 1e-7f && vel2 < 1e-6f) {
				Restore(b);
				it = bent.erase(it);
				continue;
			}
			const auto  drawn = Shown(b);
			const float dx = drawn.x - b.shown.x;
			const float dy = drawn.y - b.shown.y;
			{
				Perf::Timer timer(Perf::kBranches);
				Parting(b, slotsInUse, !bodies && !b.pushed, dt);
			}
			ShakeSnow(b, dt);
			MakeSounds(b, dt);
			if (dx * dx + dy * dy > 1e-10f || b.shown.x > 100.0f) {
				Apply(b);  // standing still in a bush: the lean settles and nothing is redrawn
			}
			KeepBounds(b);
			++it;
		}
		statusBending = static_cast<int>(bent.size());
	}

	std::vector<NearbyPlant> Nearby()
	{
		std::scoped_lock guard(nearbyLock);
		return nearbyShown;
	}

	std::string KeyOf(const RE::TESForm* a_form)
	{
		const auto* file = a_form ? a_form->GetFile(0) : nullptr;
		if (!file || a_form->IsDynamicForm() || (a_form->GetFormID() >> 24) == 0xFF) {
			return {};
		}
		const auto local = a_form->GetFormID() & (file->IsLight() ? 0xFFFu : 0xFFFFFFu);
		return std::format("{}|{:X}", file->GetFilename(), local);
	}

	RE::TESForm* FormOf(std::string_view a_key)
	{
		const auto bar = a_key.find('|');
		auto* const data = RE::TESDataHandler::GetSingleton();
		if (bar == std::string_view::npos || !data) {
			return nullptr;
		}
		RE::FormID local = 0;
		const auto id = a_key.substr(bar + 1);
		if (std::from_chars(id.data(), id.data() + id.size(), local, 16).ec != std::errc{}) {
			return nullptr;
		}
		const auto formID = data->LookupFormID(local, a_key.substr(0, bar));
		return formID ? RE::TESForm::LookupByID(formID) : nullptr;
	}

	Status GetStatus()
	{
		Status s;
		s.nearby = statusNearby;
		s.bending = statusBending;
		s.movers = statusMovers;
		s.branches = Branches::Attached();
		s.noCpuCopies = Branches::CpuCopiesMissing();
		for (std::size_t i = 0; i < Settings::kKinds; ++i) {
			s.kinds[i] = statusKinds[i];
		}
		return s;
	}
}
