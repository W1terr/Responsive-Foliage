#include "Branches.h"

#include <DirectXPackedVector.h>
#include <bit>
#include <d3d11.h>
#include <deque>
#include <functional>

namespace Branches
{
	namespace
	{
		using RE::BSGraphics::TriShape;
		using RE::BSGraphics::Vertex;

		constexpr int           kRetireFrames = 8;       // frames a replaced buffer lives on (render work may still use it)
		constexpr float         kBendEase = 0.06f;   // seconds the point where a body pushes a branch takes to follow it
		// a branch is a spring with some weight: held by a body it eases into the push and lags a little; let go, it
		// swings back past where it grew, a few times less each, and settles (longer branches swing slower)
		constexpr float         kHeldSpeed = 11.0f;     // rad/s while held
		constexpr float         kHeldDamping = 0.85f;   // (a touch under critical: no bounce while held)
		constexpr float         kFreeHertz = 1.6f;      // let go: swings per second of a branch kFreeLength long
		constexpr float         kFreeLength = 100.0f;   // (root units)
		constexpr float         kFreeDamping = 0.2f;    // (0.2: swings back about half way past)
		// small pieces that turn on their own (blades, loose leaves): lighter, the same kind of spring
		constexpr float         kPieceHeldSpeed = 13.0f;
		constexpr float         kPieceFreeHertz = 2.2f;
		constexpr float         kPieceFreeDamping = 0.25f;
		constexpr float         kSpringStep = 1.0f / 120.0f;  // seconds per spring step (stable at any frame rate)
		constexpr float         kMinStep = 0.08f;       // world units: smaller changes of the shape aren't uploaded (TAA)
		constexpr float         kDrag = 0.65f;          // how much a branch is carried along the way the body walks
		constexpr float         kKeepSide = 0.35f;   // how much the side a branch bent to last time counts
		constexpr std::uint32_t kMaxVertices = 0xFFFF;    // every 16-bit indexed mesh (berry meshes can be 46k)
		constexpr std::size_t   kMaxMeshes = 16;         // per plant
		constexpr std::uint32_t kNone = 0xFFFFFFFF;
		constexpr float         kRigidSize = 40.0f;  // pieces up to this radius (model units) move as one
		constexpr float         kMaxBend = 1.13f;    // ~65 degrees: the most a stem bends over
		constexpr float         kHubShare = 0.1f;    // big pieces: the part this close to their root (share of length) stays
		constexpr std::size_t   kMassVerts = 300;     // a tree's crown in one piece: at least this many vertices,
		constexpr float         kMassTall = 250.0f;   // this tall (and half the mesh's height),
		constexpr float         kMassSpread = 80.0f;  // reaching this far out from its middle
		constexpr int           kMassSectors = 8;     // cut into this many sectors around the trunk
		constexpr float         kMassBand = 90.0f;    // and height bands at least this tall
		constexpr float         kTrunkTall = 250.0f;   // bark this tall and upright is a piece of the trunk (big trees cut it in two or more)
		constexpr float         kTrunkUpright = 2.5f;  // ...upright: this many times taller than wide
		constexpr float         kStiffLength = 250.0f;  // bark this long and this thick where it grows out (radius) is a bough no body bends
		constexpr float         kStiffRadius = 4.5f;
		constexpr float         kWallLift = 0.7f;    // ~40 degrees: the most an ivy leaf lifts off its wall
		constexpr float         kWallSwing = 0.35f;  // ~20 degrees: and swings along it
		// their sines, worked out once (they were library calls for every vertex the bodies push)
		const float kSinMaxBend = std::sin(kMaxBend);
		const float kSinWallLift = std::sin(kWallLift);
		const float kSinWallSwing = std::sin(kWallSwing);
		constexpr float         kBarkReach = 14.0f;  // leaves this close to a bark branch's surface move with it (root units)
		constexpr float         kStemReach = 12.0f;  // pieces this close to a stem's surface move with it
		constexpr float         kFarReach = 40.0f;   // then: pieces hanging in the air this close to a branch move with it

		// falling bits: copies of small pieces (a leaf, a petal), drawn by a copy of the plant's mesh (the plant keeps them)
		constexpr std::uint32_t kSlots = 6;        // bits in the air per mesh
		constexpr std::uint32_t kChipVerts = 48;   // biggest piece that can become a bit
		constexpr std::uint32_t kChipTris = 64;
		constexpr float         kChipSize = 20.0f; // and its radius (model units)
		constexpr std::size_t   kBladeVerts = 8;   // grass: a card has at most this many vertices
		constexpr std::size_t   kCacheKeep = 96;   // decoded models kept after their last plant is gone

		// a mesh taken for bark: by its name or texture (kYes), or a solid mesh of a tree that is bark if it holds a trunk
		enum class Bark : std::uint8_t
		{
			kNo,
			kYes,
			kIfTrunk
		};

		// decoded once per model and shared by every plant that uses it
		struct MeshData
		{
			std::uint32_t             count{ 0 };
			std::uint32_t             stride{ 0 };
			std::uint32_t             posOffset{ 0 };
			bool                      full{ false };  // float positions, else half floats
			Bark                      bark{ Bark::kNo };  // what the mesh was taken for (kIfTrunk: decided by its pieces)
			bool                      woody{ false };  // a bark mesh: trunks stay, branches swing at the trunk
			std::uint32_t             upperTrunks{ 0 };  // bark: trunk pieces above the ground (they stay too)
			bool                      askBlades{ false };  // asked to look for grass blades (part of the cache key)
			// grass made of cards standing on the ground: each bends over from its own foot (its bottom edge stays where
			// it is), whatever height the ground has there
			bool                      blades{ false };
			std::uint64_t             check{ 0 };     // the first bytes, to notice a different model at the same address
			std::vector<RE::NiPoint3> pos;
			float                     zmin{ 0.0f };
			float                     span{ 0.0f };
			// the plant's ground (where its root has z 0) in these positions' z, when the mesh stands upright under the root:
			// tree crowns kept as their own mesh start high above it, trunks with roots reach below it
			float                     ground{ 0.0f };
			bool                      groundKnown{ false };
			bool                      placed{ false };  // measured against the plant's ground (trees): part of the cache key
			RE::NiBound               bound{};  // of the positions
			float                     unit{ 1.0f };  // model units per unit of this mesh (scaled shapes: Blubbo's trees are 65)
			RE::NiPoint2              wallNormal{ 1.0f, 0.0f };  // the flattest horizontal direction (ivy: across its wall)
			// shapes stored lying down or Y-up and stood up by their node (Blubbo's and Lux Via's Reach trees): the
			// positions here are turned upright (z up, as in the plant), everything is measured and bent that way, and
			// turned back only where the game's own mesh space is needed (vertex buffers, culling bounds)
			bool                      turned{ false };
			RE::NiMatrix3             turn;  // mesh -> upright
			RE::NiMatrix3             back;  // upright -> mesh
			RE::NiPoint3 Raw(const RE::NiPoint3& a_p) const { return turned ? back * a_p : a_p; }
			RE::NiBound  RawBound() const { return { Raw(bound.center), bound.radius }; }
			// connected pieces (a leaf card, a petal, a stem, a branch with its twigs)
			struct Piece
			{
				RE::NiPoint3               centroid;
				RE::NiPoint3               anchor;  // lowest vertex: where a small piece hangs on its stem
				RE::NiPoint3               top;     // highest vertex: where an ivy leaf hangs on the wall
				float                      weight{ 0.0f };
				float                      radius{ 0.0f };
				float                      foot{ 0.0f };    // height it bends from (blades: its lowest point, else the plant's foot)
				bool                       fixed{ false };  // a trunk standing on the ground: never moves
				bool                       big{ false };    // made of limbs (below), else turns as one
				bool                       mass{ false };   // a tree's crown in one piece, cut into limbs by place: hangs on nothing
				std::vector<std::uint32_t> verts;
			};
			std::vector<Piece>         pieces;
			std::vector<std::uint32_t> piece;  // per vertex: index into pieces
			// limbs: a branch (bark) or an arm of a big piece; bends as a whole from the pivot where it grows out, so
			// a branch is never broken where the body touches it
			struct Limb
			{
				RE::NiPoint3               pivot;
				RE::NiPoint3               center;  // of its bounds, for a quick distance test
				float                      radius{ 0.0f };
				float                      length{ 0.0f };  // farthest vertex from the pivot
				bool                       bark{ false };
				bool                       whole{ false };  // a whole crown piece as one limb (see wholeLimb)
				std::vector<std::uint32_t> verts;
			};
			std::vector<Limb>          limbs;
			std::vector<std::uint32_t> limbOf;  // per vertex: its limb, kNone = turns with its piece or stays (hub, trunk)
			// per piece, kNone or a limb holding the whole piece (in no vertex's limbOf): a big piece up in a tree's crown
			// may grow out of the trunk somewhere else than its root here says; the plant's links decide (LinkFresh)
			std::vector<std::uint32_t> wholeLimb;
			std::vector<std::uint16_t> indices;
			// pieces small enough to fly off as a bit
			struct Chip
			{
				std::vector<std::uint16_t> verts;  // mesh vertex indices
				std::uint32_t              piece{ 0 };
			};
			std::vector<Chip> chips;
		};

		struct Bit
		{
			bool          flying{ false };
			bool          landed{ false };
			bool          shown{ false };  // its vertices in the bits copy are where it flies (else folded away)
			std::uint32_t chip{ 0 };
			RE::NiPoint3  pos;  // world
			RE::NiPoint3  vel;
			RE::NiMatrix3 rot;  // model directions -> world
			RE::NiPoint3  spinAxis{ 0.0f, 0.0f, 1.0f };
			float         spin{ 0.0f };
			float         scale{ 1.0f };  // world units per model unit
			float         size{ 1.0f };
			float         age{ 0.0f };
			float         life{ 3.0f };
			float         ground{ 0.0f };
			float         phase{ 0.0f };
		};

		// a geometry of ours under the plant's root: an engine clone of one of its meshes, drawn from our own buffers
		struct Layer
		{
			RE::NiPointer<RE::BSGeometry> node;
			TriShape*                     tri{ nullptr };        // ours
			TriShape*                     engineTri{ nullptr };  // what the clone came with: given back before it goes
			bool                          engineCounted{ false };
			D3D11_BUFFER_DESC             desc{};
			// CPU copies the game reads when it puts a decal (footprint, blood) on the copy: with none it crashes
			std::vector<std::uint8_t>  cpuVertices;
			std::vector<std::uint16_t> cpuIndices;
		};

		// p -> m * p + t (m carries rotation and scale, and the shear of a lean)
		struct Affine
		{
			RE::NiMatrix3 m;
			RE::NiPoint3  t;

			RE::NiPoint3 operator()(const RE::NiPoint3& a_p) const { return m * a_p + t; }
			Affine       operator*(const Affine& a_rhs) const { return { m * a_rhs.m, m * a_rhs.t + t }; }
		};

		// a skinned vertex: up to 4 bones (skin bone indices) and their weights
		struct Influence
		{
			std::array<std::uint16_t, 4> bone{};
			std::array<float, 4>         w{};
		};

		struct TilePart;

		struct Mesh
		{
			RE::NiPointer<RE::BSGeometry>   geometry;  // what we deform: the plant's mesh, or our still copy of a skinned one
			TriShape*                       shared{ nullptr };
			TriShape*                       own{ nullptr };
			std::shared_ptr<const MeshData> data;
			std::vector<std::uint8_t>       bytes;  // our copy of the whole vertex buffer
			D3D11_BUFFER_DESC               desc{};
			RE::NiMatrix3                   toModel;  // world -> model rotation
			RE::NiPoint3                    origin;   // rest world position of the model
			float                           invScale{ 1.0f };
			RE::NiTransform                 local;    // the mesh's transform under the plant root
			RE::NiTransform                 frame;    // the same for its (upright) positions in MeshData
			RE::NiBound                     oldBound{};
			bool                            installed{ false };
			bool                            displaced{ false };
			bool                            active{ true };  // shown (not an unused level of detail)

			RE::NiTransform                 fromRoot;  // inverse of local
			std::vector<std::int32_t>       follow;    // per piece: the plant limb it moves with, -1 = its own way
			std::uint32_t                   limbBase{ 0 };  // its limbs' first index in the plant's list
			std::vector<RE::NiPoint3>       shape;     // the bent positions (before the wind bones move them)
			std::vector<RE::NiPoint2>       tilt;      // per piece turning on its own: drawn tilt (direction * angle)
			std::vector<RE::NiPoint2>       tiltSpin;  // and how fast it changes (per second)
			float                           wallSide{ 0.0f };  // ivy: which side of it the open air is (+-1 along wallNormal)
			bool                            tilting{ false };  // some piece still tilted or swinging
			std::vector<RE::NiPoint3>       drawnShape;  // the shape in the buffer now

			// skinned (animated) plants: the game's mesh is hidden, a copy of it is shown and deformed instead; the
			// copy follows the plant's own bones (wind sway, Dynamic Wind) on the CPU, so it never stops swaying
			RE::NiPointer<RE::BSGeometry> hidden;
			Layer                         still;  // (or the copy of a meadow's tile)
			const TilePart*               part{ nullptr };  // a piece of a meadow: what our copy draws in the big mesh's place
			bool                          cut{ false };     // left out of the big mesh now
			std::vector<Influence>        influences;  // empty: the copy stands still in the rest pose
			std::vector<Affine>           bones;       // skin -> copy model space per bone, this frame
			std::vector<Affine>           bonesShown;  // what the uploaded vertices used
			// a copy skinned by us is costly (every vertex, every frame the wind moves): it is shown only while some
			// branch of the plant is bent; at rest the game's own mesh (the same shape) is shown and sways for free
			bool                          copyShown{ true };
			bool                          bentNow{ false };  // its shape isn't the rest shape
			// the copy skinned by the game itself (its own bones, motion vectors for TAA / upscalers kept): our skin
			// partition object (the game's lists, our vertex buffer); we only bend its rest shape
			bool                                gpu{ false };
			RE::NiPointer<RE::NiSkinPartition>  partition;
			RE::NiPointer<RE::NiSkinPartition>  enginePartition;
			void*                               partitionBlock{ nullptr };
			std::vector<TriShape*>              parts;      // our TriShapes in the partitions (one vertex buffer)
			ID3D11Buffer*                       flatIndex{ nullptr };  // every triangle, for the falling bits
			RE::BSGraphics::VertexDesc          flatDesc{};            // the layout without skinning, for the bits

			bool                      bits{ false };  // has pieces that can fall off
			Layer                     bitsLayer;
			std::vector<std::uint8_t> bitsBytes;
			bool                      bitsFailed{ false };
			std::array<Bit, kSlots>   slots{};
			float                     spawn{ 0.0f };
		};

		struct Retired
		{
			ID3D11Buffer* buffer{ nullptr };
			TriShape*     tri{ nullptr };
			int           frames{ kRetireFrames };
		};

		struct CacheEntry
		{
			std::shared_ptr<const MeshData> data;
			std::uint64_t                   lastUse{ 0 };
		};

		std::unordered_map<const std::uint8_t*, CacheEntry> cache;
		std::vector<Retired>                                retired;
		std::atomic<int>                                    attached{ 0 };
		std::atomic<bool>                                   cpuMissing{ false };
		int                                                 failures{ 0 };
		std::uint64_t                                       frame{ 0 };
		std::minstd_rand                                    rng{ 0x5EED };
		int                                                 spawned{ 0 };
		int                                                 layerLogs{ 0 };
		int                                                 shareLogs{ 0 };
		int                                                 skinLogs{ 0 };
		std::unordered_set<std::string>                     skipReports;
		int                                                 switchLogs{ 0 };
		int                                                 linkReports{ 0 };
		std::unordered_set<std::string>                     linkedModels;
		int                                                 readyLogs{ 0 };

		// One background thread for the slow work done once per model: splitting a mesh into its pieces and finding
		// which leaf hangs on which branch (tens of ms for a big tree). It is plain math on copies, so the game's frame
		// never waits for it: the plant is tried again every frame and parts as soon as the work is done.
		class Worker
		{
		public:
			void Post(std::function<void()> a_job)
			{
				{
					std::scoped_lock guard(lock);
					jobs.push_back(std::move(a_job));
					if (!started) {
						started = true;
						std::thread([this] { Run(); }).detach();
					}
				}
				wake.notify_one();
			}

		private:
			void Run()
			{
				for (;;) {
					std::function<void()> job;
					{
						std::unique_lock guard(lock);
						wake.wait(guard, [this] { return !jobs.empty(); });
						job = std::move(jobs.front());
						jobs.pop_front();
					}
					job();
				}
			}

			std::mutex                        lock;
			std::condition_variable           wake;
			std::deque<std::function<void()>> jobs;
			bool                              started{ false };
		};

		Worker& Background()
		{
			static auto* const worker = new Worker;  // never destroyed: its thread lives until the game closes
			return *worker;
		}

		bool attachWaiting{ false };  // the last Attach found its model still being worked out

		float Random(float a_min, float a_max)
		{
			return std::uniform_real_distribution<float>(a_min, a_max)(rng);
		}

		ID3D11Device* Device()
		{
			return reinterpret_cast<ID3D11Device*>(RE::BSGraphics::Renderer::GetDevice());
		}

		ID3D11Buffer* D3D(REX::W32::ID3D11Buffer* a_buffer)
		{
			return reinterpret_cast<ID3D11Buffer*>(a_buffer);
		}

		std::uint64_t RawDesc(const RE::BSGraphics::VertexDesc& a_desc)
		{
			std::uint64_t raw = 0;
			std::memcpy(&raw, &a_desc, sizeof(raw));
			return raw;
		}

		RE::NiTransform Compose(const RE::NiTransform& a_parent, const RE::NiTransform& a_child)
		{
			RE::NiTransform out;
			out.rotate = a_parent.rotate * a_child.rotate;
			out.scale = a_parent.scale * a_child.scale;
			out.translate = a_parent.translate + a_parent.rotate * (a_child.translate * a_parent.scale);
			return out;
		}

		// the transform of a_object under a_root (the nodes between, a_root excluded); false if it isn't under a_root
		bool UnderRoot(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root, RE::NiTransform& a_out)
		{
			a_out = a_object->local;
			for (auto* node = a_object->parent; node; node = node->parent) {
				if (node == a_root) {
					return true;
				}
				a_out = Compose(node->local, a_out);
			}
			return false;
		}

		// bark: the diffuse texture or the mesh name says so (tree trunks and their branches). In a tree (a_tree) a solid
		// mesh may be bark too, whatever it is called (needles and leaves are cut-out cards, trunks never are): it is when
		// it holds a trunk (FindPieces). WardenWood's trunks are 'cedartree1:0': taken for a bending stem, the whole tree
		// bent from its foot. Small solid bits up a trunk (Nature of the Wild Lands' knots) hold none and stay as they were
		Bark Woody(RE::BSGeometry* a_geometry, bool a_tree = false)
		{
			auto lower = [](std::string_view a_text) {
				std::string out(a_text);
				std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				return out;
			};
			const auto name = lower(a_geometry->name.c_str());
			if (name.find("trunk") != std::string::npos || name.find("bark") != std::string::npos) {
				return Bark::kYes;
			}
			auto* const property = a_geometry->GetGeometryRuntimeData().shaderProperty.get();
			auto* const lighting = property ? netimmerse_cast<RE::BSLightingShaderProperty*>(property) : nullptr;
			auto* const material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
			const char* path = material && material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
			if (path) {
				const auto file = lower(path);
				const auto slash = file.find_last_of("\\/");
				const auto leaf = slash == std::string::npos ? file : file.substr(slash + 1);
				if (leaf.find("bark") != std::string::npos || leaf.find("trunk") != std::string::npos) {
					return Bark::kYes;
				}
			}
			if (!a_tree) {
				return Bark::kNo;
			}
			const auto* alpha = a_geometry->GetGeometryRuntimeData().alphaProperty.get();
			return !alpha || (!alpha->GetAlphaTesting() && !alpha->GetAlphaBlending()) ? Bark::kIfTrunk : Bark::kNo;
		}

		bool IsSwitch(const RE::NiAVObject* a_node)
		{
			const auto* rtti = a_node ? a_node->GetRTTI() : nullptr;
			return rtti && rtti->GetName() && std::string_view(rtti->GetName()) == "NiSwitchNode";
		}

		// under "LOD1", "LOD2"... of a switch that also has "LOD0": only seen from afar, never when touched
		bool FarLevel(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root)
		{
			for (auto* node = a_object; node && node != a_root && node->parent; node = node->parent) {
				const std::string_view name = node->name.c_str();
				if (!IsSwitch(node->parent) || name.size() < 4 || !name.starts_with("LOD") || name == "LOD0") {
					continue;
				}
				for (const auto& child : node->parent->GetChildren()) {
					if (child && std::string_view(child->name.c_str()) == "LOD0") {
						return true;
					}
				}
			}
			return false;
		}

		// shown: no unused level of detail (a switch node shows one child) on the way up to the root
		bool Shown(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root)
		{
			for (auto* node = a_object; node && node != a_root; node = node->parent) {
				auto* const parent = node->parent;
				if (!parent) {
					break;
				}
				if (const auto* rtti = parent->GetRTTI(); rtti && rtti->GetName() && std::string_view(rtti->GetName()) == "NiSwitchNode") {
					const auto  index = static_cast<const RE::NiSwitchNode*>(static_cast<const RE::NiNode*>(parent))->index;
					const auto& children = parent->GetChildren();
					if (index >= 0 && static_cast<std::size_t>(index) < children.size() && children[static_cast<std::uint16_t>(index)].get() != node) {
						return false;  // (an index out of range isn't read right: not trusted)
					}
				}
			}
			return true;
		}

		// the switch nodes above a_object: which child each shows (for the log)
		std::string SwitchState(const RE::NiAVObject* a_object, const RE::NiAVObject* a_root)
		{
			std::string out;
			for (auto* node = a_object; node && node != a_root && node->parent; node = node->parent) {
				auto* const parent = node->parent;
				if (const auto* rtti = parent->GetRTTI(); rtti && rtti->GetName() && std::string_view(rtti->GetName()) == "NiSwitchNode") {
					const auto  index = static_cast<const RE::NiSwitchNode*>(static_cast<const RE::NiNode*>(parent))->index;
					const auto& children = parent->GetChildren();
					std::size_t mine = children.size();
					for (std::size_t i = 0; i < children.size(); ++i) {
						if (children[static_cast<std::uint16_t>(i)].get() == node) {
							mine = i;
						}
					}
					out += std::format("{}switch '{}' shows {} of {}, this is {}", out.empty() ? "" : ", ", parent->name.c_str(), index, children.size(), mine);
				}
			}
			return out;
		}

		// general 3x3 inverse (the plant's rotation carries our lean, a shear)
		bool Invert(const RE::NiMatrix3& a_m, RE::NiMatrix3& a_out)
		{
			const auto& m = a_m.entry;
			const float c00 = m[1][1] * m[2][2] - m[1][2] * m[2][1];
			const float c01 = m[1][2] * m[2][0] - m[1][0] * m[2][2];
			const float c02 = m[1][0] * m[2][1] - m[1][1] * m[2][0];
			const float det = m[0][0] * c00 + m[0][1] * c01 + m[0][2] * c02;
			if (std::abs(det) < 1e-8f) {
				return false;
			}
			const float inv = 1.0f / det;
			auto&       o = a_out.entry;
			o[0][0] = c00 * inv;
			o[0][1] = (m[0][2] * m[2][1] - m[0][1] * m[2][2]) * inv;
			o[0][2] = (m[0][1] * m[1][2] - m[0][2] * m[1][1]) * inv;
			o[1][0] = c01 * inv;
			o[1][1] = (m[0][0] * m[2][2] - m[0][2] * m[2][0]) * inv;
			o[1][2] = (m[0][2] * m[1][0] - m[0][0] * m[1][2]) * inv;
			o[2][0] = c02 * inv;
			o[2][1] = (m[0][1] * m[2][0] - m[0][0] * m[2][1]) * inv;
			o[2][2] = (m[0][0] * m[1][1] - m[0][1] * m[1][0]) * inv;
			return true;
		}

		// sin and cos of a bend angle (|x| <= ~1.6: bends stay under 65 degrees), as polynomials: thousands of vertices
		// a frame turn, and the library calls were a good part of the cost (error under 5e-6)
		void SinCos(float a_x, float& a_sin, float& a_cos)
		{
			if (std::abs(a_x) > 1.6f) {
				a_sin = std::sin(a_x);
				a_cos = std::cos(a_x);
				return;
			}
			const float x2 = a_x * a_x;
			a_sin = a_x * (1.0f + x2 * (-1.0f / 6.0f + x2 * (1.0f / 120.0f + x2 * (-1.0f / 5040.0f + x2 * (1.0f / 362880.0f)))));
			a_cos = 1.0f + x2 * (-0.5f + x2 * (1.0f / 24.0f + x2 * (-1.0f / 720.0f + x2 * (1.0f / 40320.0f + x2 * (-1.0f / 3628800.0f)))));
		}

		// rotation by a_angle about the unit axis a_axis
		RE::NiMatrix3 AxisAngle(const RE::NiPoint3& a_axis, float a_angle)
		{
			float s;
			float c;
			SinCos(a_angle, s, c);
			const float   t = 1.0f - c;
			const float   x = a_axis.x;
			const float   y = a_axis.y;
			const float   z = a_axis.z;
			RE::NiMatrix3 m;
			m.entry[0][0] = c + x * x * t;
			m.entry[0][1] = x * y * t - z * s;
			m.entry[0][2] = x * z * t + y * s;
			m.entry[1][0] = y * x * t + z * s;
			m.entry[1][1] = c + y * y * t;
			m.entry[1][2] = y * z * t - x * s;
			m.entry[2][0] = z * x * t - y * s;
			m.entry[2][1] = z * y * t + x * s;
			m.entry[2][2] = c + z * z * t;
			return m;
		}

		float Smooth(float a_edge0, float a_edge1, float a_x)
		{
			const float t = std::clamp((a_x - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		std::uint32_t Find(std::vector<std::uint32_t>& a_parent, std::uint32_t a_i)
		{
			while (a_parent[a_i] != a_i) {
				a_parent[a_i] = a_parent[a_parent[a_i]];
				a_i = a_parent[a_i];
			}
			return a_i;
		}

		void Unite(std::vector<std::uint32_t>& a_parent, std::uint32_t a_a, std::uint32_t a_b)
		{
			a_a = Find(a_parent, a_a);
			a_b = Find(a_parent, a_b);
			if (a_a != a_b) {
				a_parent[std::max(a_a, a_b)] = std::min(a_a, a_b);
			}
		}

		// height over which the planted base turns free: 45% of the plant, at most 120 (tall trees' low branches move fully)
		float Ramp(float a_span, float a_u)
		{
			return std::max(std::min(a_span * 0.45f, 120.0f * a_u), a_u);
		}

		// the connected pieces of a mesh (MeshData::piece and the pieces' vertices); gives the first vertex at the position
		// of each one
		std::vector<std::uint32_t> Connect(MeshData& a_data)
		{
			a_data.piece.assign(a_data.count, kNone);
			// connected: sharing a triangle, or the same position (so UV seams don't split a leaf)
			const std::uint32_t        n = a_data.count;
			const auto&                idx = a_data.indices;
			const auto&                pos = a_data.pos;
			std::vector<std::uint32_t> parent(n);
			std::iota(parent.begin(), parent.end(), 0u);
			for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
				Unite(parent, idx[i], idx[i + 1]);
				Unite(parent, idx[i], idx[i + 2]);
			}
			std::vector<std::uint32_t> twin(n);  // the first vertex at the same position
			{
				std::unordered_map<std::uint64_t, std::uint32_t> byPosition;
				byPosition.reserve(n);
				for (std::uint32_t i = 0; i < n; ++i) {
					const auto&         p = pos[i];
					const auto          q = [](float v) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::lround(v * 20.0f)) & 0x1FFFFF); };
					const std::uint64_t key = q(p.x) | (q(p.y) << 21) | (q(p.z) << 42);
					const auto [it, added] = byPosition.try_emplace(key, i);
					twin[i] = it->second;
					if (!added) {
						Unite(parent, it->second, i);
					}
				}
			}
			{
				std::unordered_map<std::uint32_t, std::uint32_t> index;
				for (std::uint32_t i = 0; i < n; ++i) {
					const auto [it, added] = index.try_emplace(Find(parent, i), static_cast<std::uint32_t>(a_data.pieces.size()));
					if (added) {
						a_data.pieces.emplace_back();
					}
					a_data.piece[i] = it->second;
					a_data.pieces[it->second].verts.push_back(i);
				}
			}
			return twin;
		}

		// grass: small cards standing on the ground. True if the mesh is that; its pieces then bend over one by one
		bool FindBlades(MeshData& a_data, const std::vector<float>& a_lowZ)
		{
			if (!a_data.blades) {
				if (!a_data.askBlades) {
					return false;
				}
				const float ground = a_data.zmin + std::max(0.35f * a_data.span, 6.0f / a_data.unit);
				for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
					if (a_data.pieces[j].verts.size() > kBladeVerts || a_lowZ[j] > ground) {
						return false;
					}
				}
				a_data.blades = true;
			}
			for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
				a_data.pieces[j].foot = a_lowZ[j];
				a_data.pieces[j].weight = 1.0f;
			}
			a_data.wholeLimb.assign(a_data.pieces.size(), kNone);
			return true;
		}

		// splits the mesh into connected pieces (shared indices or the same position, so UV seams don't split a leaf),
		// then into limbs (branches, arms of big pieces) and the small pieces that can fall off as bits
		void FindPieces(MeshData& a_data)
		{
			const std::uint32_t n = a_data.count;
			const float         u = 1.0f / a_data.unit;  // sizes below are model units: in this mesh's own units
			const auto&         idx = a_data.indices;
			const auto&         pos = a_data.pos;
			a_data.piece.assign(n, kNone);
			a_data.limbOf.assign(n, kNone);
			if (n == 0) {
				return;
			}
			const auto         twin = Connect(a_data);
			std::vector<float> lowZ(a_data.pieces.size());
			for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
				auto&         piece = a_data.pieces[j];
				RE::NiPoint3  sum;
				RE::NiPoint3  lo{ FLT_MAX, FLT_MAX, FLT_MAX };
				RE::NiPoint3  hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
				std::uint32_t lowest = piece.verts.front();
				std::uint32_t highest = piece.verts.front();
				for (const auto v : piece.verts) {
					const auto& p = pos[v];
					sum += p;
					if (p.z > pos[highest].z) {
						highest = v;
					}
					lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
					hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					if (p.z < pos[lowest].z) {
						lowest = v;
					}
				}
				piece.centroid = sum / static_cast<float>(piece.verts.size());
				piece.anchor = pos[lowest];
				piece.top = pos[highest];
				piece.radius = (hi - lo).Length() * 0.5f;
				piece.weight = a_data.span > 1.0f ? Smooth(0.0f, 1.0f, (piece.centroid.z - a_data.zmin) / Ramp(a_data.span, u)) : 1.0f;
				piece.foot = a_data.zmin;
				lowZ[j] = lo.z;
			}
			if (FindBlades(a_data, lowZ)) {
				return;
			}

			// the ground band: pieces starting in it stand on the ground
			const float band = std::max(8.0f * u, a_data.span * 0.06f);

			// a solid mesh of a tree is bark when it holds a trunk: a piece standing at its bottom, tall and upright; or
			// a tall upright piece starting at the plant's foot while roots reach far below it (WardenWood's pines: their
			// roots go 300 under the trunk's foot, the trunk wasn't found and the whole tree bent over from its foot)
			if (a_data.bark == Bark::kIfTrunk) {
				const float ground = a_data.zmin + band;
				a_data.woody = false;
				for (std::size_t j = 0; j < a_data.pieces.size() && !a_data.woody; ++j) {
					RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
					RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
					for (const auto v : a_data.pieces[j].verts) {
						const auto& p = pos[v];
						lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
						hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					}
					const float tall = hi.z - lo.z;
					const float wide = std::max(hi.x - lo.x, hi.y - lo.y);
					const float across = std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y));
					const bool  standing = lowZ[j] <= ground && tall >= 0.5f * wide;
					const bool  atFoot = a_data.groundKnown && lowZ[j] <= a_data.ground + band && tall >= kTrunkUpright * across;
					a_data.woody = tall >= kTrunkTall * u && (standing || atFoot);
				}
			}

			auto addLimb = [&](std::vector<std::uint32_t>&& a_verts, const RE::NiPoint3& a_pivot, bool a_bark) {
				MeshData::Limb limb;
				limb.pivot = a_pivot;
				limb.bark = a_bark;
				RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
				RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
				for (const auto v : a_verts) {
					const auto& p = pos[v];
					lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
					hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					limb.length = std::max(limb.length, p.GetDistance(a_pivot));
					a_data.limbOf[v] = static_cast<std::uint32_t>(a_data.limbs.size());
				}
				limb.center = (lo + hi) * 0.5f;
				limb.radius = (hi - lo).Length() * 0.5f;
				limb.verts = std::move(a_verts);
				a_data.limbs.push_back(std::move(limb));
			};

			if (a_data.woody) {
				// bark: pieces standing on the ground are trunks and stay; every other piece is a branch, bending from
				// its vertex nearest a trunk (where it grows out of it)
				const float               ground = a_data.zmin + band;
				std::vector<std::uint32_t> trunkVerts;
				for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
					auto& piece = a_data.pieces[j];
					piece.fixed = lowZ[j] <= ground;
					piece.big = !piece.fixed;
					if (piece.fixed) {
						trunkVerts.insert(trunkVerts.end(), piece.verts.begin(), piece.verts.end());
					}
				}
				// where a piece grows out of the trunk: its vertex nearest a trunk vertex
				auto pivotOf = [&](const MeshData::Piece& a_piece) {
					RE::NiPoint3 pivot = a_piece.anchor;
					float        best = FLT_MAX;
					for (const auto v : a_piece.verts) {
						for (const auto t : trunkVerts) {
							if (const float d = (pos[t] - pos[v]).SqrLength(); d < best) {
								best = d;
								pivot = pos[v];
							}
						}
					}
					return pivot;
				};
				// Trunk above the ground: big trees often cut their trunk in two or more pieces, and the upper one would
				// be a "branch" carrying the whole crown (the tree bent over from its foot when touched). Tall upright
				// pieces and long thick boughs stay like the trunk; only thinner branches bend.
				auto stiff = [&](const MeshData::Piece& a_piece) {
					if (a_piece.radius * 2.0f < std::min(kTrunkTall, kStiffLength) * u) {
						return false;  // too small to be either
					}
					RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
					RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
					for (const auto v : a_piece.verts) {
						const auto& p = pos[v];
						lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
						hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					}
					const float tall = hi.z - lo.z;
					const float wide = std::sqrt((hi.x - lo.x) * (hi.x - lo.x) + (hi.y - lo.y) * (hi.y - lo.y));
					if (tall >= kTrunkTall * u && tall >= kTrunkUpright * wide) {
						return true;
					}
					// thickness where it grows out: the median distance from its axis over the first part of its length
					const auto   pivot = pivotOf(a_piece);
					RE::NiPoint3 tip = pivot;
					for (const auto v : a_piece.verts) {
						if ((pos[v] - pivot).SqrLength() > (tip - pivot).SqrLength()) {
							tip = pos[v];
						}
					}
					const float length = tip.GetDistance(pivot);
					if (length < kStiffLength * u) {
						return false;
					}
					const auto                axis = (tip - pivot) / length;
					const float               band = std::max(15.0f * u, length * 0.12f);
					std::vector<RE::NiPoint3> base;
					RE::NiPoint3              center;
					for (const auto v : a_piece.verts) {
						if (const float a = (pos[v] - pivot).Dot(axis); a >= 0.0f && a <= band) {
							base.push_back(pos[v]);
							center += pos[v];
						}
					}
					if (base.size() < 3) {
						return false;
					}
					center /= static_cast<float>(base.size());
					std::vector<float> radii;
					radii.reserve(base.size());
					for (const auto& p : base) {
						const auto  r = p - center;
						const float a = r.Dot(axis);
						radii.push_back(std::sqrt(std::max(0.0f, r.SqrLength() - a * a)));
					}
					const auto mid = radii.begin() + static_cast<std::ptrdiff_t>(radii.size() / 2);
					std::nth_element(radii.begin(), mid, radii.end());
					return *mid >= kStiffRadius * u;
				};
				std::vector<std::size_t> upper;
				for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
					if (!a_data.pieces[j].fixed && stiff(a_data.pieces[j])) {
						upper.push_back(j);
					}
				}
				for (const auto j : upper) {
					auto& piece = a_data.pieces[j];
					piece.fixed = true;
					piece.big = false;
					trunkVerts.insert(trunkVerts.end(), piece.verts.begin(), piece.verts.end());
				}
				a_data.upperTrunks = static_cast<std::uint32_t>(upper.size());
				for (auto& piece : a_data.pieces) {
					if (piece.fixed) {
						continue;
					}
					addLimb(std::vector<std::uint32_t>(piece.verts), pivotOf(piece), true);
				}
				return;  // no bark bits
			}

			// big pieces (a fern, a stem with its leaves, a bush grown as one): cut a small hub around their root (the
			// vertex nearest the plant's foot); each arm left over bends on its own from where it meets the hub
			const RE::NiPoint3 foot{ a_data.bound.center.x, a_data.bound.center.y, a_data.zmin };
			// pieces up in a tree's crown, starting above the plant's ground (trees only: their ground is known): they
			// also get a limb of their whole selves, used when the plant's links find them growing out of the trunk
			const float                airborne = a_data.groundKnown ? a_data.ground + band : FLT_MAX;
			std::vector<std::uint32_t> crown;
			a_data.wholeLimb.assign(a_data.pieces.size(), kNone);
			std::vector<float> reach(n, 0.0f);  // distance from the piece's root
			std::vector<char>  hub(n, 0);
			bool               anyBig = false;
			// A tree's crown built as one piece wrapped around the trunk (Skyrim Flora Overhaul's small pines: every needle
			// card of the tree joined in one piece from near the ground to the top): its one arm was the whole crown,
			// bending from its foot, and the whole tree turned when its branches were pushed. It is cut by place instead,
			// height bands times sectors around its middle, each bending out from the trunk at its height; the needles
			// close around the trunk stay.
			auto sliceMass = [&](std::size_t a_j) {
				auto& piece = a_data.pieces[a_j];
				const float tall = piece.top.z - lowZ[a_j];
				if (!a_data.groundKnown || piece.verts.size() < kMassVerts || tall < kMassTall * u || tall < 0.5f * a_data.span) {
					return false;
				}
				float cx = 0.0f, cy = 0.0f;
				for (const auto v : piece.verts) {
					cx += pos[v].x;
					cy += pos[v].y;
				}
				cx /= static_cast<float>(piece.verts.size());
				cy /= static_cast<float>(piece.verts.size());
				const auto away = [&](std::uint32_t a_v) { return std::hypot(pos[a_v].x - cx, pos[a_v].y - cy); };
				float      spread = 0.0f;
				for (const auto v : piece.verts) {
					spread = std::max(spread, away(v));
				}
				if (spread < kMassSpread * u) {
					return false;
				}
				const float core = std::max(10.0f * u, spread * 0.12f);
				const auto  sector = [&](std::uint32_t a_v) {
					const float a = std::atan2(pos[a_v].y - cy, pos[a_v].x - cx) + std::numbers::pi_v<float>;
					return std::min(static_cast<int>(a / (2.0f * std::numbers::pi_v<float>) * kMassSectors), kMassSectors - 1);
				};
				// wrapped around the trunk: out on (nearly) every side of it
				std::uint32_t sides = 0;
				for (const auto v : piece.verts) {
					if (away(v) > core) {
						sides |= 1u << sector(v);
					}
				}
				if (std::popcount(sides) < kMassSectors - 2) {
					return false;
				}
				const float band = std::max(kMassBand * u, tall / 8.0f);
				std::map<int, std::vector<std::uint32_t>> cells;
				for (const auto v : piece.verts) {
					hub[v] = 1;  // never an arm
					if (away(v) > core) {
						const int level = static_cast<int>((pos[v].z - lowZ[a_j]) / band);
						cells[level * kMassSectors + sector(v)].push_back(v);
					}
				}
				for (auto& [key, verts] : cells) {
					const auto inner = *std::ranges::min_element(verts, {}, away);
					addLimb(std::move(verts), RE::NiPoint3{ cx, cy, pos[inner].z }, false);
				}
				piece.mass = true;
				return true;
			};
			for (std::size_t j = 0; j < a_data.pieces.size(); ++j) {
				auto& piece = a_data.pieces[j];
				if (piece.radius <= kRigidSize * u) {
					continue;
				}
				piece.big = true;
				anyBig = true;
				if (sliceMass(j)) {
					continue;
				}
				if (lowZ[j] > airborne) {
					crown.push_back(static_cast<std::uint32_t>(j));
				}
				std::uint32_t root = piece.verts.front();
				for (const auto v : piece.verts) {
					if ((pos[v] - foot).SqrLength() < (pos[root] - foot).SqrLength()) {
						root = v;
					}
				}
				float longest = 0.0f;
				for (const auto v : piece.verts) {
					reach[v] = pos[v].GetDistance(pos[root]);
					longest = std::max(longest, reach[v]);
				}
				const float hubRadius = std::max(6.0f * u, longest * kHubShare);
				for (const auto v : piece.verts) {
					hub[v] = reach[v] <= hubRadius ? 1 : 0;
				}
			}
			if (anyBig) {
				std::vector<std::uint32_t> arm(n);
				std::iota(arm.begin(), arm.end(), 0u);
				auto free = [&](std::uint32_t a_v) { return a_data.pieces[a_data.piece[a_v]].big && !hub[a_v]; };
				for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
					for (const auto [a, b] : { std::pair{ idx[i], idx[i + 1] }, std::pair{ idx[i + 1], idx[i + 2] }, std::pair{ idx[i], idx[i + 2] } }) {
						if (free(a) && free(b)) {
							Unite(arm, a, b);
						}
					}
				}
				for (std::uint32_t i = 0; i < n; ++i) {
					if (free(i) && free(twin[i])) {
						Unite(arm, i, twin[i]);
					}
				}
				std::unordered_map<std::uint32_t, std::vector<std::uint32_t>> arms;
				for (std::uint32_t i = 0; i < n; ++i) {
					if (free(i)) {
						arms[Find(arm, i)].push_back(i);
					}
				}
				for (auto& [key, verts] : arms) {
					const auto start = *std::ranges::min_element(verts, {}, [&](std::uint32_t a_v) { return reach[a_v]; });
					addLimb(std::move(verts), pos[start], false);
				}
			}
			for (const auto j : crown) {
				MeshData::Limb limb;
				limb.whole = true;
				limb.verts = a_data.pieces[j].verts;
				limb.pivot = a_data.pieces[j].anchor;  // (set per plant where it is used)
				limb.center = a_data.pieces[j].centroid;
				limb.radius = a_data.pieces[j].radius;
				a_data.wholeLimb[j] = static_cast<std::uint32_t>(a_data.limbs.size());
				a_data.limbs.push_back(std::move(limb));
			}

			// small pieces off the ground become bits
			std::vector<std::uint32_t> tris(a_data.pieces.size(), 0);
			for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
				++tris[a_data.piece[idx[i]]];
			}
			for (std::uint32_t p = 0; p < a_data.pieces.size(); ++p) {
				const auto& piece = a_data.pieces[p];
				if (piece.big || piece.radius > kChipSize * u || piece.weight < 0.3f || piece.verts.size() < 3 || piece.verts.size() > kChipVerts) {
					continue;
				}
				if (tris[p] < 1 || tris[p] > kChipTris) {
					continue;
				}
				MeshData::Chip chip;
				chip.piece = p;
				for (const auto v : piece.verts) {
					chip.verts.push_back(static_cast<std::uint16_t>(v));
				}
				a_data.chips.push_back(std::move(chip));
			}
		}

		RE::NiPoint3 ReadPosition(const std::uint8_t* a_vertex, bool a_full)
		{
			if (a_full) {
				RE::NiPoint3 p;
				std::memcpy(&p.x, a_vertex, sizeof(float) * 3);
				return p;
			}
			std::uint16_t h[3];
			std::memcpy(h, a_vertex, sizeof(h));
			return { DirectX::PackedVector::XMConvertHalfToFloat(h[0]), DirectX::PackedVector::XMConvertHalfToFloat(h[1]),
				DirectX::PackedVector::XMConvertHalfToFloat(h[2]) };
		}

		std::uint64_t Checksum(const std::uint8_t* a_bytes, std::size_t a_size)
		{
			std::uint64_t h = 1469598103934665603ull;
			for (std::size_t i = 0; i < std::min<std::size_t>(a_size, 512); ++i) {
				h = (h ^ a_bytes[i]) * 1099511628211ull;
			}
			return h;
		}

		// median triangle edge / size of the whole: small for a real surface, large for garbage
		float EdgeShare(const std::vector<RE::NiPoint3>& a_pos, const std::vector<std::uint16_t>& a_idx)
		{
			if (a_idx.size() < 3 || a_pos.empty()) {
				return FLT_MAX;
			}
			RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
			RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (const auto& p : a_pos) {
				lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
				hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
			}
			const float size = (hi - lo).Length();
			if (size <= 0.0f) {
				return FLT_MAX;
			}
			std::vector<float> edges;
			const std::size_t  step = std::max<std::size_t>(1, a_idx.size() / 3 / 400) * 3;  // up to ~400 triangles
			for (std::size_t i = 0; i + 2 < a_idx.size(); i += step) {
				edges.push_back(a_pos[a_idx[i]].GetDistance(a_pos[a_idx[i + 1]]));
				edges.push_back(a_pos[a_idx[i + 1]].GetDistance(a_pos[a_idx[i + 2]]));
			}
			std::ranges::nth_element(edges, edges.begin() + edges.size() / 2);
			return edges[edges.size() / 2] / size;
		}

		int logged = 0;

		void LogMesh(const MeshData& a_data, const char* a_name)
		{
			if (logged >= 30) {
				return;
			}
			++logged;
			const auto big = std::ranges::count_if(a_data.pieces, [](const MeshData::Piece& a_p) { return a_p.big; });
			const auto trunks = std::ranges::count_if(a_data.pieces, [](const MeshData::Piece& a_p) { return a_p.fixed; });
			const auto masses = std::ranges::count_if(a_data.pieces, [](const MeshData::Piece& a_p) { return a_p.mass; });
			logs::debug("branches: mesh '{}': {} vertices, stride {} with {} positions{}, height {:.0f}..{:.0f} (ground {}); {} pieces ({} big{}, made of {} limbs), {} can fall off{}",
				a_name, a_data.count, a_data.stride, a_data.full ? "float" : "half float", a_data.turned ? " (stored lying down, turned upright)" : "", a_data.zmin,
				a_data.zmin + a_data.span, a_data.groundKnown ? std::format("{:.0f}", a_data.ground) : "unknown", a_data.pieces.size(), big,
				masses > 0 ? std::format(", {} a whole crown cut around the trunk", masses) : "", a_data.limbs.size(), a_data.chips.size(),
				a_data.woody ? std::format("; bark: {} trunk pieces stay ({} of them above the ground), {} branches bend", trunks, a_data.upperTrunks, a_data.limbs.size()) : "");
		}

		// a mesh being split into its pieces in the background
		struct PendingData
		{
			std::shared_ptr<MeshData> data;  // count, check, woody and turn are set before the job starts
			std::string               name;
			std::uint64_t             posted{ 0 };  // frame it was handed to the background
			std::atomic<bool>         done{ false };
		};
		std::unordered_map<const std::uint8_t*, std::shared_ptr<PendingData>> pendingData;
		bool                                                                  dataPending{ false };  // the last DataOf: its model is being split

		struct Layout
		{
			std::uint32_t             stride{ 0 };
			std::uint32_t             posOffset{ 0 };
			bool                      full{ false };
			std::vector<RE::NiPoint3> pos;
			std::size_t               indices{ SIZE_MAX };  // which index list fits
		};

		// The mesh flags can't be trusted for the layout in memory (the game stores positions as full floats even for
		// meshes saved with half floats), so the layout is measured: the stride from the GPU buffer size, the position
		// format by checking every vertex is a real number in the mesh's bounds and the triangles are small next to the
		// whole. Several index lists can be offered (a skinned mesh's partitions): the one making the smallest triangles
		// wins. Anything that doesn't fit is refused.
		bool ReadLayout(const std::uint8_t* a_raw, RE::BSGraphics::VertexDesc a_desc, std::uint32_t a_count, std::uint32_t a_byteWidth,
			const std::vector<std::vector<std::uint16_t>>& a_indices, const RE::NiBound* a_bound, Layout& a_out)
		{
			const auto          raw = RawDesc(a_desc);
			const std::uint32_t descStride = static_cast<std::uint32_t>(raw & 0xF) * 4;
			const std::uint32_t fullStride = a_desc.GetSize();  // counts the position as 4 floats
			const std::uint32_t posOffset = a_desc.GetAttributeOffset(Vertex::VA_POSITION);
			const std::uint32_t maxStride = a_byteWidth / a_count;

			std::vector<std::uint32_t> strides;
			if (a_byteWidth % a_count == 0) {
				strides.push_back(maxStride);
			}
			strides.push_back(descStride);
			strides.push_back(fullStride);
			std::ranges::sort(strides);
			const auto [first, last] = std::ranges::unique(strides);
			strides.erase(first, last);

			const float limit = a_bound ? a_bound->radius * 1.15f + 2.0f : 0.0f;
			auto read = [&](std::uint32_t a_stride, bool a_full, std::vector<RE::NiPoint3>& a_out) {
				if (a_stride == 0 || a_stride > maxStride || posOffset + (a_full ? 12u : 6u) > a_stride || (a_bound && a_bound->radius <= 0.0f)) {
					return false;
				}
				a_out.resize(a_count);
				for (std::uint32_t i = 0; i < a_count; ++i) {
					const auto p = ReadPosition(a_raw + static_cast<std::size_t>(i) * a_stride + posOffset, a_full);
					if (!std::isfinite(p.x) || !std::isfinite(p.y) || !std::isfinite(p.z) || std::abs(p.x) > 1e5f || std::abs(p.y) > 1e5f ||
						std::abs(p.z) > 1e5f || (a_bound && p.GetDistance(a_bound->center) > limit)) {
						return false;
					}
					a_out[i] = p;
				}
				return true;
			};

			std::uint32_t stride = 0;
			auto&         pos = a_out.pos;
			for (const auto candidate : strides) {
				for (const bool f : { true, false }) {
					if (!read(candidate, f, pos)) {
						continue;
					}
					// the index list making the smallest triangles; garbage positions make no small triangles at all
					float       best = FLT_MAX;
					std::size_t which = SIZE_MAX;
					for (std::size_t k = 0; k < a_indices.size(); ++k) {
						if (const float e = EdgeShare(pos, a_indices[k]); e < best) {
							best = e;
							which = k;
						}
					}
					// without bounds to check against (skinned meshes), the triangles decide; low-poly cards have big ones
					if (!a_bound && best > 0.35f) {
						continue;
					}
					stride = candidate;
					a_out.full = f;
					a_out.indices = which;
					break;
				}
				if (stride) {
					break;
				}
			}
			a_out.stride = stride;
			a_out.posOffset = posOffset;
			return stride != 0;
		}

		std::shared_ptr<const MeshData> DataOf(RE::BSGeometry* a_geometry, const std::uint8_t* a_raw, RE::BSGraphics::VertexDesc a_desc,
			std::uint32_t a_count, std::uint32_t a_byteWidth, const std::vector<std::vector<std::uint16_t>>& a_indices, const RE::NiBound* a_bound,
			Bark a_bark, const RE::NiMatrix3* a_upright = nullptr, bool a_async = false, const RE::NiTransform* a_place = nullptr, bool a_blades = false)
		{
			dataPending = false;
			// turned upright when the plant's up isn't the mesh's z (skinned meshes never: their bones work in mesh space)
			const bool turn = a_upright && a_upright->entry[2][2] < 0.995f;
			const std::uint64_t check = Checksum(a_raw, std::min<std::size_t>(a_byteWidth, static_cast<std::size_t>(a_count) * 8));
			if (const auto it = cache.find(a_raw); it != cache.end()) {
				if (it->second.data && it->second.data->count == a_count && it->second.data->check == check && it->second.data->bark == a_bark &&
					it->second.data->askBlades == a_blades && it->second.data->placed == (a_place != nullptr) && it->second.data->turned == turn && (!turn || it->second.data->turn == *a_upright)) {
					it->second.lastUse = frame;
					return it->second.data;
				}
				cache.erase(it);
			}
			if (a_async) {
				if (const auto it = pendingData.find(a_raw); it != pendingData.end()) {
					const auto&    job = *it->second;
					const MeshData& d = *job.data;
					if (d.count == a_count && d.check == check && d.bark == a_bark && d.askBlades == a_blades && d.placed == (a_place != nullptr) && d.turned == turn && (!turn || d.turn == *a_upright)) {
						if (!job.done.load(std::memory_order_acquire)) {
							dataPending = true;
							return nullptr;
						}
						std::shared_ptr<const MeshData> data = job.data;
						LogMesh(*data, job.name.c_str());
						pendingData.erase(it);
						cache[a_raw] = { data, frame };
						return data;
					}
					pendingData.erase(it);  // another model at that address now (its job ends unseen)
				}
			}
			Layout layout;
			if (!ReadLayout(a_raw, a_desc, a_count, a_byteWidth, a_indices, a_bound, layout)) {
				if (logged < 30) {
					++logged;
					logs::debug("branches: mesh '{}': {} vertices, buffer {} bytes: no vertex layout fits, not parted", a_geometry->name.c_str(), a_count, a_byteWidth);
				}
				return nullptr;
			}

			auto data = std::make_shared<MeshData>();
			data->count = a_count;
			data->stride = layout.stride;
			data->posOffset = layout.posOffset;
			data->full = layout.full;
			data->bark = a_bark;
			data->placed = a_place != nullptr;
			data->woody = a_bark == Bark::kYes;  // kIfTrunk: FindPieces decides
			data->check = check;
			data->pos = std::move(layout.pos);
			data->askBlades = a_blades;
			if (turn) {
				data->turned = true;
				data->turn = *a_upright;
				data->back = a_upright->Transpose();
				for (auto& p : data->pos) {
					p = data->turn * p;
				}
			}
			// bounds, and the horizontal spread (for the direction the mesh is thinnest along: across the wall for ivy)
			RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
			RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
			double       sx = 0.0, sy = 0.0, sxx = 0.0, syy = 0.0, sxy = 0.0;
			for (const auto& p : data->pos) {
				lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
				hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
				sx += p.x;
				sy += p.y;
				sxx += static_cast<double>(p.x) * p.x;
				syy += static_cast<double>(p.y) * p.y;
				sxy += static_cast<double>(p.x) * p.y;
			}
			data->bound.center = (lo + hi) * 0.5f;
			data->bound.radius = (hi - lo).Length() * 0.5f;
			// the scale from this shape up to the plant's root (the reference's own node, which holds the reference)
			for (const RE::NiAVObject* node = a_geometry; node && !node->GetUserData(); node = node->parent) {
				data->unit *= node->local.scale;
			}
			if (!std::isfinite(data->unit) || data->unit < 0.01f || data->unit > 1000.0f) {
				data->unit = 1.0f;
			}
			{
				const double k = 1.0 / std::max(static_cast<double>(data->pos.size()), 1.0);
				const double cxx = sxx * k - sx * k * sx * k;
				const double cyy = syy * k - sy * k * sy * k;
				const double cxy = sxy * k - sx * k * sy * k;
				// eigenvector of the smaller eigenvalue of [[cxx cxy] [cxy cyy]]
				const double angle = 0.5 * std::atan2(2.0 * cxy, cxx - cyy);  // direction of the larger spread
				data->wallNormal = { static_cast<float>(-std::sin(angle)), static_cast<float>(std::cos(angle)) };
			}
			const float span = hi.z - lo.z;
			data->zmin = lo.z;
			data->span = span;
			// a_place (trees): where the mesh sits under the plant's root. The root's z 0 (the plant's foot) on the mesh's middle
			// line, in the (upright) positions' z; only when the mesh stands upright there, else unknown (as before)
			if (a_place && a_place->scale > 1e-4f) {
				const auto rotate = data->turned ? a_place->rotate * data->back : a_place->rotate;
				const auto& r = rotate.entry[2];
				if (r[2] >= 0.9f) {
					const auto& c = data->bound.center;
					const float z = (-a_place->translate.z / a_place->scale - r[0] * c.x - r[1] * c.y) / r[2];
					if (std::isfinite(z) && std::abs(z) < 1e5f) {
						data->ground = z;
						data->groundKnown = true;
					}
				}
			}
			if (layout.indices != SIZE_MAX) {
				data->indices = a_indices[layout.indices];
			}
			if (a_async) {
				auto job = std::make_shared<PendingData>();
				job->data = data;
				job->name = a_geometry->name.c_str();
				job->posted = frame;
				pendingData[a_raw] = job;
				Background().Post([job] {
					FindPieces(*job->data);
					job->done.store(true, std::memory_order_release);
				});
				dataPending = true;
				return nullptr;
			}
			FindPieces(*data);
			LogMesh(*data, a_geometry->name.c_str());
			pendingData.erase(a_raw);
			cache[a_raw] = { data, frame };
			return data;
		}

		// the transform of a mesh's (upright) positions under the plant root; with a geometry's world transform, the
		// same into the world
		RE::NiTransform Frame(const RE::NiTransform& a_local, const MeshData& a_data)
		{
			auto out = a_local;
			if (a_data.turned) {
				out.rotate = a_local.rotate * a_data.back;
			}
			return out;
		}

		// The tree wind shader flutters every vertex of a leaf mesh along its normal with a phase taken from the vertex's
		// own position (x + y + z, one cycle per unit). A vertex we move would get a new phase every frame, so its leaf
		// flickered instead of fluttering: a moved vertex is nudged along (1, 1, 1) (a third of a unit at most) so that
		// its x + y + z keeps the phase of where it rests. a_steady: the index of the vertex in a tree wind mesh, else -1
		float PhaseError(float a_want, float a_have)
		{
			const float d = a_want - a_have;
			return d - std::round(d);
		}

		void WritePosition(std::uint8_t* a_vertex, const MeshData& a_data, const RE::NiPoint3& a_upright, std::int64_t a_steady = -1)
		{
			auto        a_p = a_data.Raw(a_upright);
			// (meshes drawn scaled up, like Blubbo's trees at 65x, would be nudged too far, and flicker little anyway: the
			// phase moves slowly over them)
			const bool  steady = a_steady >= 0 && static_cast<std::size_t>(a_steady) < a_data.pos.size() && a_data.unit < 2.0f;
			float       want = 0.0f;
			if (steady) {
				const auto rest = a_data.Raw(a_data.pos[static_cast<std::size_t>(a_steady)]);
				want = rest.x + rest.y + rest.z;
				const float t = PhaseError(want, a_p.x + a_p.y + a_p.z) / 3.0f;
				a_p += RE::NiPoint3{ t, t, t };
			}
			auto* v = a_vertex + a_data.posOffset;
			if (a_data.full) {
				std::memcpy(v, &a_p.x, sizeof(float) * 3);
			} else {
				using DirectX::PackedVector::XMConvertFloatToHalf;
				using DirectX::PackedVector::XMConvertHalfToFloat;
				std::uint16_t h[3]{ XMConvertFloatToHalf(a_p.x), XMConvertFloatToHalf(a_p.y), XMConvertFloatToHalf(a_p.z) };
				if (steady) {
					// half floats round each coordinate: put what rounding took off back on the coarsest one, in its own steps
					const float have = XMConvertHalfToFloat(h[0]) + XMConvertHalfToFloat(h[1]) + XMConvertHalfToFloat(h[2]);
					const float err = PhaseError(want, have);
					int         k = 0;
					float       best = std::abs(a_p.x);
					for (int i = 1; i < 3; ++i) {
						if (const float c = std::abs((&a_p.x)[i]); c > best) {
							best = c;
							k = i;
						}
					}
					const float q = XMConvertHalfToFloat(h[k]);
					const float step = std::abs(XMConvertHalfToFloat(static_cast<std::uint16_t>(h[k] + 1)) - q);
					if (step > 1e-6f && std::isfinite(step)) {
						const float n = std::clamp(std::round(err / step), -3.0f, 3.0f);
						if (n != 0.0f) {
							const auto fixed = XMConvertFloatToHalf(q + n * step);
							const float after = PhaseError(want, have - q + XMConvertHalfToFloat(fixed));
							if (std::abs(after) < std::abs(err)) {
								h[k] = fixed;
							}
						}
					}
				}
				std::memcpy(v, h, sizeof(h));  // the 4th half (bitangent x) stays
			}
		}

		bool TreeWind(const RE::BSGeometry* a_geometry)
		{
			if (!a_geometry) {
				return false;
			}
			const auto* property = const_cast<RE::BSGeometry*>(a_geometry)->GetGeometryRuntimeData().shaderProperty.get();
			return property && property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim);
		}

		void Retire(ID3D11Buffer* a_buffer, TriShape* a_tri)
		{
			retired.push_back({ a_buffer, a_tri, kRetireFrames });
		}

		void Free(Retired& a_r)
		{
			if (a_r.buffer) {
				a_r.buffer->Release();
			}
			if (a_r.tri) {
				if (a_r.tri->vertexBuffer) {
					D3D(a_r.tri->vertexBuffer)->Release();
				}
				if (a_r.tri->indexBuffer) {
					D3D(a_r.tri->indexBuffer)->Release();
				}
				RE::free(a_r.tri);
			}
		}

		ID3D11Buffer* Create(const D3D11_BUFFER_DESC& a_desc, const void* a_data)
		{
			auto* const device = Device();
			if (!device) {
				return nullptr;
			}
			D3D11_SUBRESOURCE_DATA init{};
			init.pSysMem = a_data;
			ID3D11Buffer* buffer = nullptr;
			if (FAILED(device->CreateBuffer(&a_desc, &init, &buffer)) || !buffer) {
				if (failures++ < 5) {
					logs::warn("branches: couldn't create a buffer ({} bytes)", a_desc.ByteWidth);
				}
				return nullptr;
			}
			return buffer;
		}

		// a_bytes into a new vertex buffer for a_tri (the old one retires). Never written in place: that needs the
		// device context, which the renderer (and ENB frame generation, upscalers) use from other threads, and a
		// rewrite can make the driver wait for the GPU while it is busy with the previous frames -> freezes
		bool UploadTo(TriShape* a_tri, const D3D11_BUFFER_DESC& a_desc, const std::vector<std::uint8_t>& a_bytes)
		{
			auto* const buffer = Create(a_desc, a_bytes.data());
			if (!buffer) {
				return false;
			}
			auto* const old = D3D(a_tri->vertexBuffer);
			a_tri->vertexBuffer = reinterpret_cast<REX::W32::ID3D11Buffer*>(buffer);
			if (old) {
				Retire(old, nullptr);
			}
			return true;
		}

		// a_node and every node above it hold the sphere (culling goes from the top down)
		void Contain(RE::NiAVObject* a_node, RE::NiBound a_sphere)
		{
			for (auto* node = a_node; node; node = node->parent) {
				auto&       b = node->worldBound;
				const float d = b.center.GetDistance(a_sphere.center);
				if (b.radius > 0.0f && d + a_sphere.radius <= b.radius) {
					return;  // already holds it, and so does every node above
				}
				if (node == a_node || b.radius <= 0.0f || d + b.radius <= a_sphere.radius) {
					b = a_sphere;
				} else {
					const float r = (d + b.radius + a_sphere.radius) * 0.5f;
					b.center = b.center + (a_sphere.center - b.center) * ((r - b.radius) / d);
					b.radius = r;
				}
				a_sphere = b;
			}
		}

		// the culling sphere of a geometry (model and world) holds every vertex we wrote
		void Bound(RE::BSGeometry* a_geometry, const RE::NiBound& a_rest, float a_radius)
		{
			auto& model = a_geometry->GetModelData().modelBound;
			model.center = a_rest.center;
			model.radius = std::max(a_rest.radius, a_radius) + 2.0f;
			const auto& w = a_geometry->world;
			RE::NiBound world;
			world.center = w.translate + w.rotate * (model.center * w.scale);
			world.radius = model.radius * w.scale * 1.15f;  // a leaned plant's rotation is a shear: some room for it
			Contain(a_geometry, world);
		}

		// a copy of a plant's material keeps the plant's fade node: the game takes a tree's leaf wind (amplitude,
		// frequency, time) from it when it draws leaves with the tree wind shader, so without it the copy's leaves stood
		// still while it was shown (the leaves stopped moving whenever someone touched the plant)
		int fadeLogs = 0;
		void KeepFade(RE::BSShaderProperty* a_copy, const RE::BSShaderProperty* a_from, const RE::BSGeometry* a_source)
		{
			if (!a_copy || !a_from || a_copy->fadeNode == a_from->fadeNode) {
				return;
			}
			if (fadeLogs++ < 8) {
				logs::debug("leaf wind: the copy of '{}' had {} fade node, given the plant's ({}){}", a_source ? a_source->name.c_str() : "",
					a_copy->fadeNode ? "another" : "no", a_from->fadeNode ? a_from->fadeNode->name.c_str() : "none",
					a_from->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim) ? ", tree wind shader" : "");
			}
			a_copy->fadeNode = a_from->fadeNode;
		}

		// clones a_source (the game's own data in it, not ours), puts it under a_root with its own TriShape: our vertex
		// buffer from a_bytes, a_index for indices, a_desc for the vertex layout
		bool MakeLayer(Layer& a_layer, RE::NiNode* a_root, RE::BSGeometry* a_source, TriShape* a_sourceTri, const RE::NiTransform& a_local,
			RE::BSGraphics::VertexDesc a_desc, REX::W32::ID3D11Buffer* a_index, std::uint32_t a_vertices, std::uint32_t a_triangles,
			RE::BSShaderProperty* a_shader, const RE::NiBound& a_bound, const D3D11_BUFFER_DESC& a_vdesc, const std::vector<std::uint8_t>& a_bytes,
			const std::vector<std::uint16_t>& a_indices)
		{
			if (!a_root || !a_source || !a_index || a_vertices > 0xFFFF || a_triangles > 0xFFFF) {
				return false;
			}
			auto&       runtime = a_source->GetGeometryRuntimeData();
			auto* const current = runtime.rendererData;
			runtime.rendererData = a_sourceTri;
			const auto before = a_sourceTri ? static_cast<std::uint32_t>(a_sourceTri->refCount) : 0u;
			auto* const object = a_source->Clone();
			const auto  after = a_sourceTri ? static_cast<std::uint32_t>(a_sourceTri->refCount) : 0u;
			runtime.rendererData = current;

			RE::NiPointer<RE::NiObject> keep(object);
			auto* const                 clone = object ? object->AsTriShape() : nullptr;
			if (!clone) {
				if (layerLogs++ < 10) {
					logs::warn("branches: couldn't copy mesh '{}'", a_source->name.c_str());
				}
				return false;
			}
			auto& crt = clone->GetGeometryRuntimeData();
			a_layer.engineTri = crt.rendererData;
			a_layer.engineCounted = a_sourceTri && crt.rendererData == a_sourceTri && after == before + 1;

			// a material of its own: the game keeps a mesh's draw passes in its material, and two meshes on one material
			// break that list (the renderer then loops forever, the game freezes)
			RE::BSShaderProperty* const base = a_shader ? a_shader : crt.shaderProperty.get();
			if (base && (a_shader || base == runtime.shaderProperty.get())) {
				auto* const copy = base->Clone();
				if (!copy || copy == base) {
					if (layerLogs++ < 10) {
						logs::warn("branches: couldn't copy the material of '{}'", a_source->name.c_str());
					}
					return false;
				}
				if (!a_shader && shareLogs++ < 3) {
					logs::debug("branches: the copy of '{}' shared the plant's material, gave it its own", a_source->name.c_str());
				}
				crt.shaderProperty = RE::NiPointer<RE::BSShaderProperty>(static_cast<RE::BSShaderProperty*>(copy));
			}
			KeepFade(crt.shaderProperty.get(), runtime.shaderProperty.get(), a_source);

			auto* const tri = static_cast<TriShape*>(RE::malloc(sizeof(TriShape)));
			std::memset(tri, 0, sizeof(TriShape));
			tri->vertexDesc = a_desc;
			tri->indexBuffer = a_index;
			D3D(a_index)->AddRef();
			tri->refCount = 1;
			a_layer.tri = tri;
			a_layer.desc = a_vdesc;
			if (!UploadTo(tri, a_vdesc, a_bytes)) {
				crt.rendererData = a_layer.engineCounted ? a_layer.engineTri : nullptr;
				Retire(nullptr, tri);
				a_layer.tri = nullptr;
				return false;
			}

			// CPU copies for decals, sized for the widest stride the layout could be read with
			auto              layout = a_desc;
			const std::size_t stride = (std::max)(static_cast<std::size_t>(layout.GetSize()), std::size_t{ 64 });  // 64 = the largest stride the layout field holds
			a_layer.cpuVertices.assign((std::max)(a_bytes.size(), static_cast<std::size_t>(a_vertices) * stride), 0);
			std::memcpy(a_layer.cpuVertices.data(), a_bytes.data(), a_bytes.size());
			tri->rawVertexData = a_layer.cpuVertices.data();
			if (a_indices.size() >= static_cast<std::size_t>(a_triangles) * 3) {
				a_layer.cpuIndices.assign(a_indices.begin(), a_indices.begin() + static_cast<std::ptrdiff_t>(a_triangles) * 3);
				tri->rawIndexData = a_layer.cpuIndices.data();
			}

			crt.skinInstance.reset();
			crt.vertexDesc = a_desc;
			crt.rendererData = tri;
			auto& shape = clone->GetTrishapeRuntimeData();
			shape.vertexCount = static_cast<std::uint16_t>(a_vertices);
			shape.triangleCount = static_cast<std::uint16_t>(a_triangles);
			clone->GetModelData().modelBound = a_bound;
			// next to the source (a detail-level switch above it then shows or hides the copy with it), else under the root
			RE::NiNode*     parent = a_root;
			RE::NiTransform local = a_local;
			if (auto* const p = a_source->parent; p && p != a_root && !IsSwitch(p)) {
				if (RE::NiTransform parentUnderRoot; UnderRoot(p, a_root, parentUnderRoot)) {
					parent = p;
					local = Compose(parentUnderRoot.Invert(), a_local);
				}
			}
			clone->local = local;
			clone->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
			clone->GetFlags().set(RE::NiAVObject::Flag::kNoDecals);  // footprints and blood stay on the plant itself
			a_layer.node = RE::NiPointer<RE::BSGeometry>(clone);
			parent->AttachChild(clone, true);
			RE::NiUpdateData update;
			update.time = 0.0f;
			update.flags = RE::NiUpdateData::Flag::kDisableCollision;
			clone->Update(update);
			return true;
		}

		void DropLayer(Layer& a_layer)
		{
			if (!a_layer.node) {
				return;
			}
			if (auto* const parent = a_layer.node->parent) {
				parent->DetachChild(a_layer.node.get());
			}
			auto& crt = a_layer.node->GetGeometryRuntimeData();
			if (crt.rendererData == a_layer.tri) {
				crt.rendererData = a_layer.engineCounted ? a_layer.engineTri : nullptr;
			}
			if (a_layer.tri) {
				a_layer.tri->rawVertexData = nullptr;  // the CPU copies go with the layer
				a_layer.tri->rawIndexData = nullptr;
				if (a_layer.tri->refCount <= 1) {
					Retire(nullptr, a_layer.tri);
				} else {
					logs::warn("branches: a copy's mesh data is still used elsewhere, left alone");
				}
			}
			a_layer = {};
		}

		void DropSkin(Mesh& a_mesh);

		void Uninstall(Mesh& a_mesh)
		{
			DropLayer(a_mesh.bitsLayer);
			if (a_mesh.part) {
				DropLayer(a_mesh.still);  // a meadow's tile: the big mesh draws it again (PlantDeleter)
				a_mesh.own = nullptr;
				return;
			}
			if (a_mesh.hidden) {
				// a skinned plant: our copy goes, the game's animated mesh comes back
				DropSkin(a_mesh);
				DropLayer(a_mesh.still);
				a_mesh.hidden->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				a_mesh.hidden.reset();
				a_mesh.own = nullptr;
				return;
			}
			if (!a_mesh.own) {
				return;
			}
			auto& geometry = a_mesh.geometry->GetGeometryRuntimeData();
			if (a_mesh.installed) {
				if (geometry.rendererData == a_mesh.own) {
					geometry.rendererData = a_mesh.shared;
				}
				a_mesh.geometry->GetModelData().modelBound = a_mesh.oldBound;
				a_mesh.installed = false;
			}
			a_mesh.own->rawVertexData = nullptr;  // the shared CPU copies aren't ours to keep pointing at
			a_mesh.own->rawIndexData = nullptr;
			if (a_mesh.own->refCount <= 1) {
				Retire(nullptr, a_mesh.own);
			} else {
				logs::warn("branches: our mesh data is still used elsewhere ({} users), left alone", static_cast<std::uint32_t>(a_mesh.own->refCount));
			}
			a_mesh.own = nullptr;
		}

		// the plant's mesh shows our vertex buffer
		bool Upload(Mesh& a_mesh)
		{
			if (!UploadTo(a_mesh.own, a_mesh.desc, a_mesh.bytes)) {
				return false;
			}
			if (!a_mesh.installed) {
				a_mesh.geometry->GetGeometryRuntimeData().rendererData = a_mesh.own;
				a_mesh.installed = true;
			}
			return true;
		}

		// the game-skinned copy shows our vertex buffer (all its partitions share it)
		bool UploadParts(Mesh& a_mesh)
		{
			auto* const buffer = Create(a_mesh.desc, a_mesh.bytes.data());
			if (!buffer) {
				return false;
			}
			for (std::size_t i = 0; i < a_mesh.parts.size(); ++i) {
				auto* const part = a_mesh.parts[i];
				auto* const old = D3D(part->vertexBuffer);
				if (i > 0) {
					buffer->AddRef();
				}
				part->vertexBuffer = reinterpret_cast<REX::W32::ID3D11Buffer*>(buffer);
				if (old) {
					Retire(old, nullptr);
				}
			}
			if (a_mesh.parts.empty()) {
				buffer->Release();
			}
			return true;
		}

		// the game-skinned copy gets the game's partition back; ours goes without touching the game's lists
		void DropSkin(Mesh& a_mesh)
		{
			if (a_mesh.partition) {
				if (a_mesh.still.node) {
					if (auto* const skin = a_mesh.still.node->GetGeometryRuntimeData().skinInstance.get(); skin && skin->skinPartition == a_mesh.partition) {
						skin->skinPartition = a_mesh.enginePartition;
					}
				}
				auto* const ours = a_mesh.partition.get();
				ours->numPartitions = 0;
				std::memset(static_cast<void*>(&ours->partitions), 0, sizeof(ours->partitions));
				a_mesh.partition.reset();
			}
			if (a_mesh.partitionBlock) {
				RE::free(a_mesh.partitionBlock);
				a_mesh.partitionBlock = nullptr;
			}
			for (auto* const part : a_mesh.parts) {
				Retire(nullptr, part);
			}
			a_mesh.parts.clear();
			a_mesh.enginePartition.reset();
			if (a_mesh.flatIndex) {
				Retire(a_mesh.flatIndex, nullptr);
				a_mesh.flatIndex = nullptr;
			}
			a_mesh.gpu = false;
		}

		// a copy of a skinned mesh the game keeps skinning with the plant's own bones, drawn from our vertex buffer
		// (rest shape, bent by us); false (and nothing left behind) if this mesh isn't built the way we expect
		bool MakeSkinnedCopy(Mesh& a_mesh, RE::NiNode* a_root, RE::BSGeometry* a_source, RE::NiSkinPartition* a_partition, std::string& a_why)
		{
			using Partition = RE::NiSkinPartition::Partition;
			static_assert(sizeof(RE::SimpleArray<Partition>) == sizeof(void*));
			auto&       runtime = a_source->GetGeometryRuntimeData();
			const auto  n = a_partition->partitions.size();
			if (n == 0 || n != a_partition->numPartitions) {
				a_why = std::format("{} / {} partitions", n, a_partition->numPartitions);
				return false;
			}
			REX::W32::ID3D11Buffer* vb = nullptr;
			for (const auto& part : a_partition->partitions) {
				if (!part.buffData || !part.buffData->vertexBuffer || (vb && part.buffData->vertexBuffer != vb)) {
					a_why = "partitions on different vertex buffers";
					return false;
				}
				vb = part.buffData->vertexBuffer;
			}
			auto* const                 object = a_source->Clone();
			RE::NiPointer<RE::NiObject> keep(object);
			auto* const                 clone = object ? object->AsTriShape() : nullptr;
			if (!clone) {
				a_why = "couldn't copy it";
				return false;
			}
			auto&       crt = clone->GetGeometryRuntimeData();
			auto* const skin = crt.skinInstance.get();
			if (!skin) {
				a_why = "its copy has no skin";
				return false;
			}
			if (skin == runtime.skinInstance.get()) {
				a_why = "its copy shares the plant's skin";
				return false;
			}
			if (!skin->bones) {
				a_why = "its copy's skin has no bones";
				return false;
			}
			// a copy that brought its own copy of the partition: our own skinning (smooth on these young trees; the
			// game-skinned copy looked choppy on them in 2.1.3)
			if (skin->skinPartition.get() != a_partition) {
				a_why = "its copy has a skin partition of its own";
				return false;
			}
			if (auto* const skinData = skin->skinData.get(); !skinData) {
				a_why = "its copy has no skin data";
				return false;
			} else {
				for (std::uint32_t i = 0; i < skinData->GetBoneCount(); ++i) {
					if (!skin->bones[i] || skin->bones[i] != runtime.skinInstance->bones[i]) {
						a_why = "its copy's bones aren't the plant's";
						return false;
					}
				}
			}
			auto* const base = crt.shaderProperty.get();
			auto* const material = base ? base->Clone() : nullptr;
			if (!material || material == base) {
				a_why = "couldn't copy its material";
				return false;
			}
			crt.shaderProperty = RE::NiPointer<RE::BSShaderProperty>(static_cast<RE::BSShaderProperty*>(material));
			KeepFade(crt.shaderProperty.get(), runtime.shaderProperty.get(), a_source);

			// our partition object: the game's lists as they are, our TriShapes (our vertex buffer)
			auto* const block = static_cast<std::size_t*>(RE::malloc(sizeof(std::size_t) + n * sizeof(Partition)));
			if (!block) {
				a_why = "out of memory";
				return false;
			}
			*block = n;
			auto* const parts = reinterpret_cast<Partition*>(block + 1);
			std::memcpy(static_cast<void*>(parts), a_partition->partitions.data(), n * sizeof(Partition));
			std::unordered_map<TriShape*, TriShape*> mine;
			for (std::size_t i = 0; i < n; ++i) {
				auto*& buff = parts[i].buffData;
				auto [it, added] = mine.try_emplace(buff, nullptr);
				if (added) {
					auto* const tri = static_cast<TriShape*>(RE::malloc(sizeof(TriShape)));
					std::memcpy(tri, buff, sizeof(TriShape));
					tri->vertexBuffer = nullptr;
					tri->refCount = 1;
					if (tri->indexBuffer) {
						D3D(tri->indexBuffer)->AddRef();
					}
					it->second = tri;
					a_mesh.parts.push_back(tri);
				}
				buff = it->second;
			}
			auto* const ours = static_cast<RE::NiSkinPartition*>(RE::malloc(sizeof(RE::NiSkinPartition)));
			std::memcpy(static_cast<void*>(ours), a_partition, sizeof(RE::NiSkinPartition));
			*reinterpret_cast<std::uint32_t*>(reinterpret_cast<std::uint8_t*>(ours) + 8) = 0;  // NiRefObject count
			auto* const data = parts;
			std::memcpy(static_cast<void*>(&ours->partitions), &data, sizeof(void*));
			a_mesh.partition = RE::NiPointer<RE::NiSkinPartition>(ours);
			a_mesh.partitionBlock = block;
			a_mesh.enginePartition = RE::NiPointer<RE::NiSkinPartition>(a_partition);
			if (!UploadParts(a_mesh)) {
				DropSkin(a_mesh);
				a_why = "couldn't make its vertex buffer";
				return false;
			}
			skin->skinPartition = a_mesh.partition;

			// next to the source, as the source sits
			RE::NiNode* parent = a_source->parent ? a_source->parent : a_root;
			clone->local = a_source->parent ? a_source->local : RE::NiTransform{};
			clone->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
			clone->GetFlags().set(RE::NiAVObject::Flag::kNoDecals);  // footprints and blood stay off our copy, as on the layers
			a_mesh.still.node = RE::NiPointer<RE::BSGeometry>(clone);
			a_mesh.still.tri = nullptr;
			a_mesh.still.engineTri = crt.rendererData;
			a_mesh.still.engineCounted = true;
			parent->AttachChild(clone, true);
			RE::NiUpdateData update;
			update.time = 0.0f;
			update.flags = RE::NiUpdateData::Flag::kDisableCollision;
			clone->Update(update);
			a_mesh.gpu = true;
			return true;
		}

		RE::NiPoint2 Wind()
		{
			auto* const player = RE::PlayerCharacter::GetSingleton();
			const auto* cell = player ? player->GetParentCell() : nullptr;
			auto* const sky = RE::Sky::GetSingleton();
			if (!sky || !cell || cell->IsInteriorCell()) {
				return {};
			}
			float       speed = sky->windSpeed;
			const float angle = sky->windAngle;
			if (!std::isfinite(speed) || !std::isfinite(angle)) {
				return {};
			}
			if (speed > 1.0f) {
				speed /= 255.0f;
			}
			speed = 25.0f + 170.0f * std::clamp(speed, 0.0f, 1.0f);
			return { std::sin(angle) * speed, std::cos(angle) * speed };
		}

		Affine ToAffine(const RE::NiTransform& a_t)
		{
			return { a_t.rotate * a_t.scale, a_t.translate };
		}

		bool Inverse(const Affine& a_a, Affine& a_out)
		{
			if (!Invert(a_a.m, a_out.m)) {
				return false;
			}
			a_out.t = -(a_out.m * a_a.t);
			return true;
		}

		// a_v turned by a_angle about the unit axis a_axis (Rodrigues)
		RE::NiPoint3 Rotate(const RE::NiPoint3& a_v, const RE::NiPoint3& a_axis, float a_angle)
		{
			float s;
			float c;
			SinCos(a_angle, s, c);
			return a_v * c + a_axis.Cross(a_v) * s + a_axis * (a_axis.Dot(a_v) * (1.0f - c));
		}

		// the bones and weights of every vertex of a skinned mesh: from the skin partitions' own lists, else from the
		// vertex data (4 half-float weights + 4 byte indices); empty if nothing adds up
		std::vector<Influence> InfluencesOf(RE::NiSkinInstance* a_skin, const TriShape* a_buff, const MeshData& a_data, std::string& a_how)
		{
			auto* const         partition = a_skin->skinPartition.get();
			const std::uint32_t boneCount = a_skin->skinData->GetBoneCount();
			const std::uint32_t n = a_data.count;
			auto add = [](Influence& a_in, std::uint32_t a_bone, float a_w) {
				if (a_w <= 0.0f) {
					return;
				}
				for (std::size_t k = 0; k < 4; ++k) {
					if (a_in.w[k] > 0.0f && a_in.bone[k] == a_bone) {
						a_in.w[k] += a_w;
						return;
					}
				}
				const auto k = static_cast<std::size_t>(std::ranges::min_element(a_in.w) - a_in.w.begin());
				if (a_w > a_in.w[k]) {
					a_in.bone[k] = static_cast<std::uint16_t>(a_bone);
					a_in.w[k] = a_w;
				}
			};
			// every vertex weighs 1 in all and only names bones that are there
			auto finish = [&](std::vector<Influence>& a_out) {
				for (auto& in : a_out) {
					const float sum = in.w[0] + in.w[1] + in.w[2] + in.w[3];
					if (!(sum > 0.5f && sum < 1.5f)) {
						return false;
					}
					for (std::size_t k = 0; k < 4; ++k) {
						in.w[k] /= sum;
						if (in.w[k] > 0.0f && (in.bone[k] >= boneCount || !a_skin->bones[in.bone[k]])) {
							return false;
						}
					}
				}
				return true;
			};
			if (!partition || partition->partitions.empty()) {
				a_how = "no skin partitions";
				return {};
			}

			// 1: the partitions' lists (a vertex on a partition border is in both: the first one counts)
			{
				std::vector<Influence> out(n);
				std::vector<char>      filled(n, 0);
				bool                   ok = true;
				for (auto& p : partition->partitions) {
					const std::uint32_t per = p.bonesPerVertex;
					if (!p.vertexMap || !p.weights || !p.bonePalette || !p.bones || per == 0 || per > 8 || p.numBones == 0) {
						ok = false;
						break;
					}
					for (std::uint32_t i = 0; i < p.vertices && ok; ++i) {
						const auto g = p.vertexMap[i];
						if (g >= n) {
							ok = false;
							break;
						}
						if (filled[g]) {
							continue;
						}
						filled[g] = 1;
						for (std::uint32_t k = 0; k < per; ++k) {
							const float w = p.weights[i * per + k];
							const auto  b = p.bonePalette[i * per + k];
							if (!std::isfinite(w) || w < -0.01f || w > 1.01f || (w > 0.0f && b >= p.numBones)) {
								ok = false;
								break;
							}
							if (w > 0.0f) {
								add(out[g], p.bones[b], w);
							}
						}
					}
					if (!ok) {
						break;
					}
				}
				if (ok && finish(out)) {
					a_how = "the skin partitions' lists";
					return out;
				}
			}

			// 2: the vertex data; indices name the bones of the vertex's partition, or of the whole skin
			if (a_buff && a_buff->rawVertexData) {
				using Partition = RE::NiSkinPartition::Partition;
				std::vector<const Partition*> owner(n, nullptr);
				for (auto& p : partition->partitions) {
					for (std::uint32_t i = 0; p.vertexMap && i < p.vertices; ++i) {
						if (p.vertexMap[i] < n && !owner[p.vertexMap[i]]) {
							owner[p.vertexMap[i]] = &p;
						}
					}
				}
				if (partition->partitions.size() == 1) {
					std::ranges::replace(owner, nullptr, &partition->partitions[0]);
				}
				const int base = static_cast<int>(a_buff->vertexDesc.GetAttributeOffset(Vertex::VA_SKINNING));
				for (const int shift : { 0, 8, -8 }) {
					const int offset = base + shift;
					if (offset < 0 || offset + 12 > static_cast<int>(a_data.stride)) {
						continue;
					}
					for (const bool local : { true, false }) {
						std::vector<Influence> out(n);
						bool                   ok = true;
						for (std::uint32_t v = 0; v < n && ok; ++v) {
							const auto*   q = a_buff->rawVertexData + static_cast<std::size_t>(v) * a_data.stride + offset;
							std::uint16_t h[4];
							std::uint8_t  b[4];
							std::memcpy(h, q, sizeof(h));
							std::memcpy(b, q + 8, sizeof(b));
							for (std::size_t k = 0; k < 4 && ok; ++k) {
								const float w = DirectX::PackedVector::XMConvertHalfToFloat(h[k]);
								if (!std::isfinite(w) || w < -0.01f || w > 1.01f) {
									ok = false;
								} else if (w > 0.0f) {
									const auto* p = owner[v];
									if (local && (!p || !p->bones || b[k] >= p->numBones)) {
										ok = false;
									} else {
										add(out[v], local ? p->bones[b[k]] : b[k], w);
									}
								}
							}
						}
						if (ok && finish(out)) {
							a_how = std::format("the vertex data (offset {}, {} bone lists)", offset, local ? "partition" : "whole skin");
							return out;
						}
					}
				}
			}
			a_how = "no bone weights found";
			return {};
		}

		// where a mesh is now (our copies: from their parent, a copy's own world transform may not be kept up to
		// date while it is put away hidden)
		RE::NiTransform MeshWorld(const Mesh& a_mesh)
		{
			const auto* const geometry = a_mesh.geometry.get();
			return a_mesh.hidden && geometry->parent ? Compose(geometry->parent->world, geometry->local) : geometry->world;
		}

		// a copy skinned by us shown, or the game's own mesh
		void ShowCopy(Mesh& a_mesh, bool a_show)
		{
			if (!a_mesh.hidden || a_mesh.gpu || !a_mesh.geometry || a_mesh.copyShown == a_show) {
				return;
			}
			a_mesh.copyShown = a_show;
			if (a_show) {
				a_mesh.geometry->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				a_mesh.hidden->GetFlags().set(RE::NiAVObject::Flag::kHidden);
			} else {
				a_mesh.hidden->GetFlags().reset(RE::NiAVObject::Flag::kHidden);
				a_mesh.geometry->GetFlags().set(RE::NiAVObject::Flag::kHidden);
			}
		}

		// this frame's skin -> copy transform per bone; true if it isn't what the drawn vertices used
		bool UpdateBones(Mesh& a_mesh)
		{
			if (a_mesh.influences.empty() || !a_mesh.hidden || !a_mesh.geometry) {
				return false;
			}
			auto* const skin = a_mesh.hidden->GetGeometryRuntimeData().skinInstance.get();
			auto* const skinData = skin ? skin->skinData.get() : nullptr;
			Affine      toCopy;
			if (!skinData || !skin->bones || !Inverse(ToAffine(MeshWorld(a_mesh)), toCopy)) {
				return false;
			}
			const std::uint32_t count = skinData->GetBoneCount();
			a_mesh.bones.resize(count);
			for (std::uint32_t i = 0; i < count; ++i) {
				auto* const bone = skin->bones[i];
				a_mesh.bones[i] = bone ? toCopy * ToAffine(bone->world) * ToAffine(skinData->GetBoneDataSkinToBone(i)) : Affine{};
			}
			if (a_mesh.bonesShown.size() != count) {
				return true;
			}
			for (std::uint32_t i = 0; i < count; ++i) {
				const auto& a = a_mesh.bones[i];
				const auto& b = a_mesh.bonesShown[i];
				if ((a.t - b.t).SqrLength() > 0.01f * 0.01f) {
					return true;
				}
				for (int r = 0; r < 3; ++r) {
					for (int c = 0; c < 3; ++c) {
						if (std::abs(a.m.entry[r][c] - b.m.entry[r][c]) > 1e-4f) {
							return true;
						}
					}
				}
			}
			return false;
		}

		// a bent position moved by the vertex's bones (skinned plants), in the copy's model space
		RE::NiPoint3 Skin(const Mesh& a_mesh, std::uint32_t a_v, const RE::NiPoint3& a_p)
		{
			if (a_mesh.influences.empty() || a_mesh.bones.empty()) {
				return a_p;
			}
			const auto&  in = a_mesh.influences[a_v];
			RE::NiPoint3 out;
			for (std::size_t k = 0; k < 4; ++k) {
				if (in.w[k] > 0.0f) {
					out += a_mesh.bones[in.bone[k]](a_p) * in.w[k];
				}
			}
			return out;
		}

		// writes the bent positions (through the bones of a skinned plant) into a new vertex buffer
		void Draw(Mesh& a_mesh)
		{
			const auto& data = *a_mesh.data;
			// the bytes still hold what was drawn last: only the vertices that moved since are written again (bones
			// moving a copy we skin move them all)
			const bool  kept = a_mesh.drawnShape.size() == data.count && a_mesh.shape.size() == data.count;
			const bool  wind = TreeWind(a_mesh.geometry.get());  // leaves fluttering in the tree wind shader keep their phase
			auto        moved = [&](std::uint32_t a_i) {
                const auto& a = a_mesh.shape[a_i];
                const auto& b = a_mesh.drawnShape[a_i];
                return a.x != b.x || a.y != b.y || a.z != b.z;
			};
			if (a_mesh.gpu) {
				// the game skins it: the rest shape goes in as bent
				for (std::uint32_t i = 0; i < data.count; ++i) {
					if (!kept || moved(i)) {
						WritePosition(a_mesh.bytes.data() + static_cast<std::size_t>(i) * data.stride, data, a_mesh.shape[i], wind ? i : -1);
					}
				}
				UploadParts(a_mesh);
				return;
			}
			const bool partial = kept && a_mesh.influences.empty();
			float      radius2 = 0.0f;  // farthest written vertex from the bound center (model)
			for (std::uint32_t i = 0; i < data.count; ++i) {
				const auto out = Skin(a_mesh, i, a_mesh.shape[i]);
				radius2 = std::max(radius2, (data.Raw(out) - a_mesh.oldBound.center).SqrLength());
				if (!partial || moved(i)) {
					WritePosition(a_mesh.bytes.data() + static_cast<std::size_t>(i) * data.stride, data, out, wind ? i : -1);
				}
			}
			if (Upload(a_mesh)) {
				Bound(a_mesh.geometry.get(), a_mesh.oldBound, std::sqrt(radius2));
				a_mesh.bonesShown = a_mesh.bones;
			}
		}

		// a skinned (animated) mesh: its vertices and triangles from the skin partitions, a still copy shown instead
		// a_probe: only read and measure (DataOf and where it sits), make nothing
		bool AttachSkinned(Mesh& a_mesh, RE::NiNode* a_root, RE::BSGeometry* a_geometry, bool a_probe, bool a_tree)
		{
			// why an animated mesh stays as it is (the first ones go to the log)
			auto refuse = [&](std::string_view a_why) {
				if (!a_probe && skinLogs++ < 30) {
					logs::debug("branches: animated mesh '{}' not parted: {}", a_geometry->name.c_str(), a_why);
				}
				return false;
			};
			dataPending = false;  // (a refusal before DataOf leaves nothing in the background)
			auto& runtime = a_geometry->GetGeometryRuntimeData();
			auto* const skin = runtime.skinInstance.get();
			auto* const skinData = skin ? skin->skinData.get() : nullptr;
			auto* const partition = skin ? skin->skinPartition.get() : nullptr;
			if (!skin || !skinData || !partition || !skin->bones || skinData->GetBoneCount() == 0) {
				return refuse("no skin data");
			}
			if (partition->partitions.empty()) {
				return refuse("no skin partitions");
			}
			// the vertex data: the first partition that has it (they share one buffer)
			TriShape* buff = nullptr;
			for (auto& p : partition->partitions) {
				if (p.buffData && p.buffData->rawVertexData && p.buffData->vertexBuffer) {
					buff = p.buffData;
					break;
				}
			}
			if (!buff) {
				return refuse("no CPU copy of its vertices");
			}
			// the count: the shape's own (the partition object's field isn't always it), checked against the buffer
			D3D(buff->vertexBuffer)->GetDesc(&a_mesh.desc);
			const std::uint32_t shapeCount = static_cast<RE::BSTriShape*>(a_geometry)->GetTrishapeRuntimeData().vertexCount;
			std::uint32_t       count = 0;
			for (const std::uint32_t c : { shapeCount, partition->vertexCount }) {
				if (c > 0 && c <= 0xFFFF && a_mesh.desc.ByteWidth / c >= 8 && a_mesh.desc.ByteWidth / c <= 128) {
					count = c;
					break;
				}
			}
			if (count == 0 || count > kMaxVertices) {
				return refuse(std::format("vertex count {} / {} doesn't fit a buffer of {} bytes", shapeCount, partition->vertexCount, a_mesh.desc.ByteWidth));
			}
			// triangles: the partitions' lists as they are (whole-mesh indices), or mapped through their vertex maps
			std::vector<std::vector<std::uint16_t>> candidates(2);
			for (auto& p : partition->partitions) {
				if (!p.triList || p.triangles == 0) {
					continue;
				}
				for (std::uint32_t i = 0; i < static_cast<std::uint32_t>(p.triangles) * 3; ++i) {
					const auto v = p.triList[i];
					candidates[0].push_back(v);
					candidates[1].push_back(p.vertexMap && v < p.vertices ? p.vertexMap[v] : static_cast<std::uint16_t>(0xFFFF));
				}
			}
			std::erase_if(candidates, [&](const std::vector<std::uint16_t>& a_list) {
				return a_list.empty() || std::ranges::any_of(a_list, [&](std::uint16_t a_i) { return a_i >= count; });
			});
			if (candidates.empty()) {
				return refuse(std::format("no triangle list fits its {} vertices", count));
			}

			// where the skin's space sits under the root: a bone that doesn't sway (the trunk), then its skin-to-bone
			std::uint32_t bone = 0;
			for (std::uint32_t i = 0; i < skinData->GetBoneCount(); ++i) {
				if (auto* const b = skin->bones[i]; b && std::string_view(b->name.c_str()).find("runk") != std::string_view::npos) {
					bone = i;
					break;
				}
			}
			RE::NiTransform boneUnderRoot;
			if (!skin->bones[bone] || !UnderRoot(skin->bones[bone], a_root, boneUnderRoot)) {
				return refuse("its bones aren't under the plant");
			}
			a_mesh.local = Compose(boneUnderRoot, skinData->GetBoneDataSkinToBone(bone));

			a_mesh.data = DataOf(a_geometry, buff->rawVertexData, buff->vertexDesc, count, a_mesh.desc.ByteWidth, candidates, nullptr, Woody(a_geometry, a_tree), nullptr, true,
				a_tree ? &a_mesh.local : nullptr);
			if (!a_mesh.data && dataPending) {
				return false;  // split in the background, tried again next frame
			}
			if (!a_mesh.data || a_mesh.data->indices.size() < 3) {
				return refuse("vertex layout not understood");
			}
			const auto&       data = *a_mesh.data;
			const std::size_t used = static_cast<std::size_t>(count) * data.stride;
			if (used > a_mesh.desc.ByteWidth) {
				return refuse("vertices bigger than the buffer");
			}

			if (a_probe) {
				return true;
			}

			// our index buffer (the partitions' lists as one) and a vertex layout without skinning
			D3D11_BUFFER_DESC indexDesc{};
			indexDesc.ByteWidth = static_cast<UINT>(data.indices.size() * sizeof(std::uint16_t));
			indexDesc.Usage = D3D11_USAGE_DEFAULT;
			indexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
			auto* const index = Create(indexDesc, data.indices.data());
			if (!index) {
				return refuse("couldn't make its index buffer");
			}
			auto desc = buff->vertexDesc;
			desc.ClearFlag(Vertex::VF_SKINNED);

			// the shader without skinning, on a copy of the material settings (the game's mesh keeps its own)
			RE::NiPointer<RE::BSShaderProperty> shader;
			if (auto* const original = runtime.shaderProperty.get()) {
				if (auto* const copy = original->Clone(); copy && copy != original) {
					shader = RE::NiPointer<RE::BSShaderProperty>(static_cast<RE::BSShaderProperty*>(copy));
					shader->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kSkinned, false);
					KeepFade(shader.get(), original, a_geometry);
				}
			}
			if (!shader) {
				index->Release();
				return refuse("couldn't copy its material");
			}

			a_mesh.desc.Usage = D3D11_USAGE_DEFAULT;
			a_mesh.desc.CPUAccessFlags = 0;
			a_mesh.bytes.assign(a_mesh.desc.ByteWidth, 0);
			std::memcpy(a_mesh.bytes.data(), buff->rawVertexData, used);

			// best: the game keeps skinning a copy (TAA and upscalers get its motion); else we skin a still copy
			std::string why;
			if (MakeSkinnedCopy(a_mesh, a_root, a_geometry, partition, why)) {
				a_mesh.flatIndex = reinterpret_cast<ID3D11Buffer*>(index);  // our reference, for the bits
				a_mesh.flatDesc = desc;
				a_mesh.geometry = a_mesh.still.node;
				a_mesh.own = a_mesh.parts.front();
				a_mesh.installed = true;
				a_mesh.oldBound = data.bound;
				a_mesh.hidden = RE::NiPointer<RE::BSGeometry>(a_geometry);
				std::string how;
				a_mesh.influences = InfluencesOf(skin, buff, data, how);  // where its leaves are (snow, bits)
				a_mesh.shape = data.pos;
				UpdateBones(a_mesh);
				a_geometry->GetFlags().set(RE::NiAVObject::Flag::kHidden);
				if (layerLogs++ < 20) {
					logs::debug("branches: animated mesh '{}' shown as a copy the game skins ({} vertices, {} triangles, {} partitions, {} bones)",
						a_geometry->name.c_str(), count, data.indices.size() / 3, partition->partitions.size(), skinData->GetBoneCount());
				}
				return true;
			}
			if (skinLogs++ < 30) {
				logs::debug("branches: animated mesh '{}' can't be skinned by the game as a copy ({}), skinned by us", a_geometry->name.c_str(), why);
			}
			const bool made = MakeLayer(a_mesh.still, a_root, a_geometry, runtime.rendererData, a_mesh.local, desc,
				reinterpret_cast<REX::W32::ID3D11Buffer*>(index), count, static_cast<std::uint32_t>(data.indices.size() / 3), shader.get(), data.bound,
				a_mesh.desc, a_mesh.bytes, data.indices);
			index->Release();  // the copy's TriShape holds it
			if (!made) {
				return refuse("couldn't make the still copy");
			}
			a_mesh.geometry = a_mesh.still.node;
			a_mesh.own = a_mesh.still.tri;
			a_mesh.installed = true;
			a_mesh.oldBound = data.bound;
			a_mesh.hidden = RE::NiPointer<RE::BSGeometry>(a_geometry);

			// the copy sways with the plant's bones: drawn in the pose the game's mesh has right now, so the swap
			// can't be seen (no jump when it starts or ends, the wind keeps moving it). It waits hidden until a
			// branch is bent (Deform swaps it in): the game's mesh has the same shape until then
			std::string how;
			a_mesh.influences = InfluencesOf(skin, buff, data, how);
			a_mesh.shape = data.pos;
			a_mesh.copyShown = false;
			a_mesh.still.node->GetFlags().set(RE::NiAVObject::Flag::kHidden);
			UpdateBones(a_mesh);
			if (layerLogs++ < 20) {
				logs::debug("branches: animated mesh '{}' shown as a copy while touched ({} vertices, {} triangles); {}", a_geometry->name.c_str(), count,
					data.indices.size() / 3,
					a_mesh.influences.empty() ? std::format("it can't follow the wind bones ({}), stands still", how) :
												std::format("follows its {} wind bones (weights from {})", skinData->GetBoneCount(), how));
			}
			return true;
		}

		// one limb of a plant (mesh, limb in its data) and how it bends this frame (plant root space)
		struct PlantLimb
		{
			std::uint32_t                                         mesh{ 0 };
			std::uint32_t                                         limb{ 0 };
			std::vector<std::pair<std::uint32_t, std::uint32_t>> samples;  // (mesh, vertex): its own and its leaves'
			RE::NiPoint3                                          center;   // bounds of the samples (root space)
			float                                                 radius{ 0.0f };
			float                                                 lever{ 8.0f };  // least lever arm (root units)
			RE::NiPoint3                                          pivot;    // where it bends from (its mesh's positions)
			float                                                 length{ 0.0f };  // farthest vertex from the pivot
			bool                                                  unused{ false };  // no vertex moves with it in this plant
		};

		struct Bend
		{
			RE::NiPoint3 axis;
			RE::NiPoint3 pivot;
			float        theta{ 0.0f };  // full angle, from lc on out
			float        lc{ 1.0f };     // distance from the pivot where the push is: the limb curves up to it
			bool         moved{ false };
			RE::NiPoint3 spin;           // what is drawn: how fast the bend changes (turn vector per second)
		};

		// the angle grows from 0 at the pivot to the full bend where the body pushes, then stays: the limb curves
		// smoothly and everything beyond turns with it (a branch's tip follows, it is never cut in two)
		RE::NiPoint3 BendPoint(const Bend& a_b, const RE::NiPoint3& a_p)
		{
			const auto  r = a_p - a_b.pivot;
			const float angle = a_b.theta * Smooth(0.0f, 1.0f, r.Length() / a_b.lc);
			return angle < 1e-5f ? a_p : a_b.pivot + Rotate(r, a_b.axis, angle);
		}

		// a bend in the model space of a mesh
		Bend BendIn(const Bend& a_b, const Mesh& a_mesh)
		{
			Bend out = a_b;
			if (!a_b.moved) {
				return out;
			}
			out.axis = a_mesh.fromRoot.rotate * a_b.axis;
			if (out.axis.Unitize() < 1e-6f) {
				out.moved = false;
			}
			out.pivot = a_mesh.fromRoot * a_b.pivot;
			out.lc = std::max(a_b.lc * a_mesh.fromRoot.scale, 0.5f);
			return out;
		}

		// leaves go with the branch they grow on: per piece, the plant limb it follows. Pieces touching a bark branch
		// follow it first (needles, leaf cards, berries on a tree or bush), then pieces touching an arm of a stem
		void LinkFresh(std::vector<Mesh>& a_meshes, std::vector<PlantLimb>& a_limbs)
		{
			a_limbs.clear();
			for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
				auto&       mesh = a_meshes[m];
				const auto& data = *mesh.data;
				mesh.fromRoot = mesh.frame.Invert();
				mesh.limbBase = static_cast<std::uint32_t>(a_limbs.size());
				mesh.follow.assign(data.pieces.size(), -1);
				mesh.shape = data.pos;
				for (std::uint32_t l = 0; l < data.limbs.size(); ++l) {
					PlantLimb pl{ m, l };
					pl.pivot = data.limbs[l].pivot;
					pl.length = data.limbs[l].length;
					pl.unused = data.limbs[l].whole;  // until step 4 below picks it
					a_limbs.push_back(std::move(pl));
				}
			}

			// Where limbs are (and where things stay: trunks and hubs), in root space: their vertices and points along
			// their triangles' edges every few units. A thin twig has few vertices, so a berry or a leaf card sitting
			// on it can be far from all of them while it touches the twig itself.
			constexpr std::int32_t kStays = -2;
			struct Grid
			{
				float                                                                                cell{ 16.0f };
				std::unordered_map<std::uint64_t, std::vector<std::pair<std::int32_t, RE::NiPoint3>>> cells;
			};
			auto cellOf = [](const Grid& a_g, const RE::NiPoint3& a_p, int a_dx, int a_dy, int a_dz) {
				const auto q = [&](float v, int d) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v / a_g.cell)) + d) & 0x1FFFFF; };
				return q(a_p.x, a_dx) | (q(a_p.y, a_dy) << 21) | (q(a_p.z, a_dz) << 42);
			};
			// a_ids(mesh) -> per vertex the id it is filed under (-1: not in this grid)
			auto fill = [&](Grid& a_g, auto&& a_ids) {
				for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
					const auto&                     mesh = a_meshes[m];
					const auto&                     data = *mesh.data;
					const std::vector<std::int32_t> ids = a_ids(m);
					if (std::ranges::all_of(ids, [](std::int32_t a_id) { return a_id == -1; })) {
						continue;
					}
					std::vector<RE::NiPoint3> at(data.count);
					for (std::uint32_t v = 0; v < data.count; ++v) {
						at[v] = mesh.frame * data.pos[v];
						if (ids[v] != -1) {
							a_g.cells[cellOf(a_g, at[v], 0, 0, 0)].emplace_back(ids[v], at[v]);
						}
					}
					const auto& idx = data.indices;
					for (std::size_t i = 0; i + 2 < idx.size(); i += 3) {
						for (const auto [a, b] : { std::pair{ idx[i], idx[i + 1] }, std::pair{ idx[i + 1], idx[i + 2] }, std::pair{ idx[i + 2], idx[i] } }) {
							if (a >= data.count || b >= data.count || ids[a] == -1 || ids[a] != ids[b]) {
								continue;
							}
							const int steps = std::min(static_cast<int>(at[a].GetDistance(at[b]) / 4.0f), 64);
							for (int k = 1; k < steps; ++k) {
								const auto p = at[a] + (at[b] - at[a]) * (static_cast<float>(k) / static_cast<float>(steps));
								a_g.cells[cellOf(a_g, p, 0, 0, 0)].emplace_back(ids[a], p);
							}
						}
					}
				}
			};
			// what the piece touches: the id of the grid point nearest to any of its vertices (within the cell size),
			// ids a_skip says no to left out; -1 if nothing
			auto nearest = [&](const Grid& a_g, const Mesh& a_mesh, const MeshData::Piece& a_piece, auto&& a_skip, std::size_t a_samples = 48) {
				if (a_g.cells.empty()) {
					return -1;
				}
				float             best = a_g.cell * a_g.cell;
				std::int32_t      id = -1;
				const std::size_t step = std::max<std::size_t>(1, a_piece.verts.size() / a_samples);
				for (std::size_t i = 0; i < a_piece.verts.size(); i += step) {
					const auto p = a_mesh.frame * a_mesh.data->pos[a_piece.verts[i]];
					for (int dx = -1; dx <= 1; ++dx) {
						for (int dy = -1; dy <= 1; ++dy) {
							for (int dz = -1; dz <= 1; ++dz) {
								const auto it = a_g.cells.find(cellOf(a_g, p, dx, dy, dz));
								if (it == a_g.cells.end()) {
									continue;
								}
								for (const auto& [limb, q] : it->second) {
									if (const float d = (q - p).SqrLength(); d < best && !a_skip(limb)) {
										best = d;
										id = limb;
									}
								}
							}
						}
					}
				}
				return id;
			};

			// a coarse grid for the wider search: a_from's points, one per id per 8 unit cube (the fine grids hold a point
			// every 4 units along every edge: in cells this big, a big tree would make the search slow)
			auto thinInto = [&](const Grid& a_from, Grid& a_to) {
				std::unordered_set<std::uint64_t> seen;
				for (const auto& [key, points] : a_from.cells) {
					for (const auto& point : points) {
						const auto q = [](float v) { return static_cast<std::uint64_t>(static_cast<std::int64_t>(std::floor(v / 8.0f)) & 0xFFFF); };
						const std::uint64_t voxel = q(point.second.x) | (q(point.second.y) << 16) | (q(point.second.z) << 32) |
						                            (static_cast<std::uint64_t>(static_cast<std::uint16_t>(point.first)) << 48);
						if (seen.insert(voxel).second) {
							a_to.cells[cellOf(a_to, point.second, 0, 0, 0)].push_back(point);
						}
					}
				}
			};

			// the plant's foot (root space): big pieces starting there are stems; others hang on something
			float                           zmin = FLT_MAX;
			float                           zmax = -FLT_MAX;
			std::vector<std::vector<float>> lowest(a_meshes.size());
			for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
				const auto& mesh = a_meshes[m];
				lowest[m].assign(mesh.data->pieces.size(), FLT_MAX);
				for (std::uint32_t v = 0; v < mesh.data->count; ++v) {
					const float z = (mesh.frame * mesh.data->pos[v]).z;
					zmin = std::min(zmin, z);
					zmax = std::max(zmax, z);
					auto& low = lowest[m][mesh.data->piece[v]];
					low = std::min(low, z);
				}
			}
			const float ground = zmin + std::max(8.0f, (zmax - zmin) * 0.08f);
			auto        grounded = [&](std::uint32_t a_m, std::size_t a_j) { return lowest[a_m][a_j] <= ground; };

			// 1. bark: leaves, needles, berries and twig cards go with the bark branch they touch (none on trunks)
			Grid bark;
			bark.cell = kBarkReach;
			fill(bark, [&](std::uint32_t a_m) {
				const auto&               mesh = a_meshes[a_m];
				const auto&               data = *mesh.data;
				std::vector<std::int32_t> ids(data.count, -1);
				if (data.woody) {
					for (std::uint32_t v = 0; v < data.count; ++v) {
						ids[v] = data.limbOf[v] != kNone ? static_cast<std::int32_t>(mesh.limbBase + data.limbOf[v]) :
						         data.pieces[data.piece[v]].fixed ? kStays :
						                                            -1;
					}
				}
				return ids;
			});
			const auto keepAll = [](std::int32_t) { return false; };
			// a bark piece that doesn't touch a trunk hangs on another branch (a twig built as its own piece): it goes
			// with that branch, and so on down to the branch growing out of the trunk
			std::vector<std::int32_t> parent(a_limbs.size(), -1);
			for (auto& mesh : a_meshes) {
				const auto& data = *mesh.data;
				if (!data.woody) {
					continue;
				}
				for (const auto& piece : data.pieces) {
					if (piece.fixed || data.limbOf[piece.verts.front()] == kNone) {
						continue;
					}
					const auto own = static_cast<std::int32_t>(mesh.limbBase + data.limbOf[piece.verts.front()]);
					if (nearest(bark, mesh, piece, [](std::int32_t a_id) { return a_id != kStays; }) == kStays) {
						continue;  // grows out of a trunk
					}
					parent[own] = std::max(nearest(bark, mesh, piece, [&](std::int32_t a_id) { return a_id == own || a_id == kStays; }), -1);
				}
			}
			// twigs not touching anything (a gap in the model): the nearest branch or trunk a little farther decides
			Grid barkFar;
			barkFar.cell = kFarReach;
			bool barkFarFilled = false;
			for (auto& mesh : a_meshes) {
				const auto& data = *mesh.data;
				if (!data.woody) {
					continue;
				}
				for (const auto& piece : data.pieces) {
					if (piece.fixed || data.limbOf[piece.verts.front()] == kNone) {
						continue;
					}
					const auto own = static_cast<std::int32_t>(mesh.limbBase + data.limbOf[piece.verts.front()]);
					if (parent[own] >= 0 || nearest(bark, mesh, piece, [](std::int32_t a_id) { return a_id != kStays; }) == kStays) {
						continue;
					}
					if (!barkFarFilled) {
						thinInto(bark, barkFar);
						barkFarFilled = true;
					}
					parent[own] = std::max(nearest(barkFar, mesh, piece, [&](std::int32_t a_id) { return a_id == own; }, 16), -1);  // a trunk: stays -1
				}
			}
			auto rootOf = [&](std::int32_t a_id) {
				for (int i = 0; i < 64 && a_id >= 0 && parent[a_id] >= 0; ++i) {
					a_id = parent[a_id];
				}
				return a_id;
			};
			for (auto& mesh : a_meshes) {
				const auto& data = *mesh.data;
				for (std::size_t j = 0; j < data.pieces.size(); ++j) {
					if (data.woody) {
						if (const auto& piece = data.pieces[j]; !piece.fixed && data.limbOf[piece.verts.front()] != kNone) {
							const auto own = static_cast<std::int32_t>(mesh.limbBase + data.limbOf[piece.verts.front()]);
							mesh.follow[j] = parent[own] >= 0 ? rootOf(own) : -1;
						}
					} else if (!data.pieces[j].mass) {
						mesh.follow[j] = rootOf(std::max(nearest(bark, mesh, data.pieces[j], keepAll), -1));
					}
				}
			}

			// 2. stems (big pieces growing from the plant's foot): small pieces and hanging clusters go with the arm
			// they touch (none at its hub)
			Grid stems;
			stems.cell = kStemReach;
			fill(stems, [&](std::uint32_t a_m) {
				const auto&               mesh = a_meshes[a_m];
				const auto&               data = *mesh.data;
				std::vector<std::int32_t> ids(data.count, -1);
				if (!data.woody) {
					for (std::uint32_t v = 0; v < data.count; ++v) {
						const auto j = data.piece[v];
						if (data.pieces[j].big && mesh.follow[j] < 0 && (grounded(a_m, j) || data.pieces[j].mass)) {
							ids[v] = data.limbOf[v] != kNone ? static_cast<std::int32_t>(mesh.limbBase + data.limbOf[v]) : kStays;
						}
					}
				}
				return ids;
			});
			for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
				auto& mesh = a_meshes[m];
				if (mesh.data->woody) {
					continue;
				}
				for (std::size_t j = 0; j < mesh.data->pieces.size(); ++j) {
					if (mesh.follow[j] < 0 && !mesh.data->pieces[j].mass && (!mesh.data->pieces[j].big || !grounded(m, j))) {
						mesh.follow[j] = std::max(nearest(stems, mesh, mesh.data->pieces[j], keepAll), -1);
					}
				}
			}

			// 3. leaves and twig cards still on their own but hanging in the air (not growing from the ground): they
			// grow on something a little farther, the nearest branch or arm within kFarReach (else they'd stay behind
			// while their branch moves away)
			int  farLinked = 0;
			Grid farGrid;
			farGrid.cell = kFarReach;
			bool farFilled = false;
			for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
				auto&       mesh = a_meshes[m];
				const auto& data = *mesh.data;
				if (data.woody) {
					continue;
				}
				for (std::size_t j = 0; j < data.pieces.size(); ++j) {
					const auto& piece = data.pieces[j];
					if (mesh.follow[j] >= 0 || piece.fixed || piece.mass || grounded(m, j)) {
						continue;
					}
					if (!farFilled) {
						thinInto(bark, farGrid);
						thinInto(stems, farGrid);
						farFilled = true;
					}
					const auto id = nearest(farGrid, mesh, piece, keepAll, 16);
					if (id >= 0) {
						mesh.follow[j] = rootOf(id);
						++farLinked;
					}
				}
			}
			if (farLinked > 0) {
				logs::debug("branches: {} leaf pieces a little away from their branch now move with it", farLinked);
			}

			// 4. big pieces up in a tree's crown still on their own (no branch within reach): they grow out of the bark
			// nearest to them (a pine branch made of one needle card, out of the trunk) and bend as one from their point
			// nearest it. By their root nearest the plant's foot, a drooping branch bent from its low outer tip and its
			// end came off the trunk (Happy Little Trees, whose cards start up to a few hundred units off the trunk).
			// Pieces with no bark within three times their size keep their old root.
			int  rooted = 0;
			Grid wide;
			wide.cell = 48.0f;
			for (std::uint32_t m = 0; m < a_meshes.size() && !bark.cells.empty(); ++m) {
				auto&       mesh = a_meshes[m];
				const auto& data = *mesh.data;
				if (data.woody || data.wholeLimb.size() != data.pieces.size()) {
					continue;
				}
				std::vector<std::vector<std::uint32_t>> armsOf;  // per piece: its arm limbs (made when first needed)
				for (std::size_t j = 0; j < data.pieces.size(); ++j) {
					if (data.wholeLimb[j] == kNone || mesh.follow[j] >= 0) {
						continue;
					}
					if (wide.cells.empty()) {
						thinInto(bark, wide);
					}
					// the piece's vertex nearest any bark: rings of cells around the piece, out to the reach
					const auto&               piece = data.pieces[j];
					const std::size_t         step = std::max<std::size_t>(1, piece.verts.size() / 64);
					std::vector<std::uint32_t> verts;
					std::vector<RE::NiPoint3>  at;
					RE::NiPoint3               lo{ FLT_MAX, FLT_MAX, FLT_MAX };
					RE::NiPoint3               hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
					for (std::size_t i = 0; i < piece.verts.size(); i += step) {
						const auto p = mesh.frame * data.pos[piece.verts[i]];
						verts.push_back(piece.verts[i]);
						at.push_back(p);
						lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
						hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					}
					const float reach = std::max(kFarReach, 3.0f * piece.radius * mesh.frame.scale);
					const auto  c = [&](float a_v) { return static_cast<int>(std::floor(a_v / wide.cell)); };
					const int   x0 = c(lo.x), x1 = c(hi.x), y0 = c(lo.y), y1 = c(hi.y), z0 = c(lo.z), z1 = c(hi.z);
					const int   rings = static_cast<int>(std::ceil(reach / wide.cell)) + 1;
					float         best = reach * reach;
					std::uint32_t nearestVertex = kNone;
					for (int r = 0; r <= rings; ++r) {
						for (int x = x0 - r; x <= x1 + r; ++x) {
							for (int y = y0 - r; y <= y1 + r; ++y) {
								for (int z = z0 - r; z <= z1 + r; ++z) {
									if (r > 0 && x > x0 - r && x < x1 + r && y > y0 - r && y < y1 + r && z > z0 - r && z < z1 + r) {
										z = z1 + r - 1;  // inside: only the shell of this ring
										continue;
									}
									const RE::NiPoint3 corner{ (static_cast<float>(x) + 0.5f) * wide.cell, (static_cast<float>(y) + 0.5f) * wide.cell,
										(static_cast<float>(z) + 0.5f) * wide.cell };
									const auto it = wide.cells.find(cellOf(wide, corner, 0, 0, 0));
									if (it == wide.cells.end()) {
										continue;
									}
									for (const auto& point : it->second) {
										for (std::size_t i = 0; i < at.size(); ++i) {
											if (const float d = (point.second - at[i]).SqrLength(); d < best) {
												best = d;
												nearestVertex = verts[i];
											}
										}
									}
								}
							}
						}
						// anything in a farther ring is at least r cells away from the piece's box
						if (nearestVertex != kNone && best <= (static_cast<float>(r) * wide.cell) * (static_cast<float>(r) * wide.cell)) {
							break;
						}
					}
					if (nearestVertex == kNone) {
						continue;
					}
					const auto atVertex = nearestVertex;
					const auto whole = static_cast<std::int32_t>(mesh.limbBase + data.wholeLimb[j]);
					auto&      pl = a_limbs[static_cast<std::size_t>(whole)];
					pl.unused = false;
					pl.pivot = data.pos[atVertex];
					pl.length = 0.0f;
					for (const auto v : piece.verts) {
						pl.length = std::max(pl.length, data.pos[v].GetDistance(pl.pivot));
					}
					mesh.follow[j] = whole;
					if (armsOf.empty()) {
						armsOf.resize(data.pieces.size());
						for (std::uint32_t l = 0; l < data.limbs.size(); ++l) {
							if (!data.limbs[l].whole && !data.limbs[l].verts.empty()) {
								armsOf[data.piece[data.limbs[l].verts.front()]].push_back(l);
							}
						}
					}
					for (const auto l : armsOf[j]) {
						a_limbs[mesh.limbBase + l].unused = true;
					}
					++rooted;
				}
			}
			if (rooted > 0) {
				logs::debug("branches: {} crown pieces bend from where they touch the trunk", rooted);
			}

			// what pushes a limb: its own vertices and those of the leaves on it (they are what a body walks into); a
			// whole-piece limb has its piece as a follower below
			for (auto& pl : a_limbs) {
				const auto& mesh = a_meshes[pl.mesh];
				const auto& limb = mesh.data->limbs[pl.limb];
				if (!pl.unused && !limb.whole) {
					for (const auto v : limb.verts) {
						pl.samples.emplace_back(pl.mesh, v);
					}
				}
				pl.lever = std::max(8.0f, pl.length * 0.3f * mesh.frame.scale);
			}
			for (std::uint32_t m = 0; m < a_meshes.size(); ++m) {
				const auto& mesh = a_meshes[m];
				for (std::size_t j = 0; j < mesh.follow.size(); ++j) {
					if (const auto f = mesh.follow[j]; f >= 0) {
						for (const auto v : mesh.data->pieces[j].verts) {
							a_limbs[f].samples.emplace_back(m, v);
						}
					}
				}
			}
			for (auto& pl : a_limbs) {
				if (pl.samples.empty()) {
					continue;  // (unused)
				}
				RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
				RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
				for (const auto& [m, v] : pl.samples) {
					const auto p = a_meshes[m].frame * a_meshes[m].data->pos[v];
					lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
					hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
				}
				pl.center = (lo + hi) * 0.5f;
				pl.radius = (hi - lo).Length() * 0.5f;
			}
		}

		// what LinkFresh found for one model (the same meshes at the same places under the root): every plant of that
		// model links the same way, so the next touch of it (or of another plant of the same model) costs nothing
		struct LinkEntry
		{
			std::vector<std::weak_ptr<const MeshData>> data;
			std::vector<RE::NiTransform>               frames;
			std::vector<std::vector<std::int32_t>>     follow;
			std::vector<PlantLimb>                     limbs;
			std::uint64_t                              lastUse{ 0 };
		};
		constexpr std::size_t  kLinkKeep = 32;
		std::vector<LinkEntry> linkCache;
		std::uint64_t          linkUses{ 0 };

		bool SameFrame(const RE::NiTransform& a_a, const RE::NiTransform& a_b)
		{
			if (std::abs(a_a.scale - a_b.scale) > 1e-4f || (a_a.translate - a_b.translate).SqrLength() > 1e-4f) {
				return false;
			}
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					if (std::abs(a_a.rotate.entry[r][c] - a_b.rotate.entry[r][c]) > 1e-4f) {
						return false;
					}
				}
			}
			return true;
		}

		LinkEntry* FindLink(const std::vector<Mesh>& a_meshes)
		{
			const auto hit = std::ranges::find_if(linkCache, [&](const LinkEntry& a_e) {
				if (a_e.data.size() != a_meshes.size()) {
					return false;
				}
				for (std::size_t m = 0; m < a_meshes.size(); ++m) {
					if (a_e.data[m].lock() != a_meshes[m].data || !SameFrame(a_e.frames[m], a_meshes[m].frame)) {
						return false;
					}
				}
				return true;
			});
			return hit != linkCache.end() ? &*hit : nullptr;
		}

		void StoreLink(LinkEntry&& a_entry)
		{
			// models gone from the mesh cache can't match again; else the one unused longest makes room
			std::erase_if(linkCache, [](const LinkEntry& a_e) {
				return std::ranges::any_of(a_e.data, [](const std::weak_ptr<const MeshData>& a_d) { return a_d.expired(); });
			});
			if (linkCache.size() >= kLinkKeep) {
				linkCache.erase(std::ranges::min_element(linkCache, {}, &LinkEntry::lastUse));
			}
			linkCache.push_back(std::move(a_entry));
		}

		// true if the links came from the cache
		bool Link(std::vector<Mesh>& a_meshes, std::vector<PlantLimb>& a_limbs)
		{
			if (const auto hit = FindLink(a_meshes)) {
				a_limbs = hit->limbs;
				std::uint32_t base = 0;
				for (std::size_t m = 0; m < a_meshes.size(); ++m) {
					auto& mesh = a_meshes[m];
					mesh.fromRoot = mesh.frame.Invert();
					mesh.limbBase = base;
					base += static_cast<std::uint32_t>(mesh.data->limbs.size());
					mesh.follow = hit->follow[m];
					mesh.shape = mesh.data->pos;
				}
				hit->lastUse = ++linkUses;
				return true;
			}

			LinkFresh(a_meshes, a_limbs);
			LinkEntry entry;
			for (const auto& mesh : a_meshes) {
				entry.data.emplace_back(mesh.data);
				entry.frames.push_back(mesh.frame);
				entry.follow.push_back(mesh.follow);
			}
			entry.limbs = a_limbs;
			entry.lastUse = ++linkUses;
			StoreLink(std::move(entry));
			return false;
		}

		// links worked out in the background: the meshes hold only their data and frame (all LinkFresh reads)
		struct LinkJob
		{
			std::vector<Mesh>      meshes;
			std::vector<PlantLimb> limbs;
			float                  ms{ 0.0f };
			std::atomic<bool>      done{ false };
		};
		std::vector<std::shared_ptr<LinkJob>> linkJobs;
		int                                   linkJobLogs{ 0 };

		void StartLink(std::vector<Mesh>&& a_meshes)
		{
			const bool running = std::ranges::any_of(linkJobs, [&](const std::shared_ptr<LinkJob>& a_job) {
				if (a_job->meshes.size() != a_meshes.size()) {
					return false;
				}
				for (std::size_t m = 0; m < a_meshes.size(); ++m) {
					if (a_job->meshes[m].data != a_meshes[m].data || !SameFrame(a_job->meshes[m].frame, a_meshes[m].frame)) {
						return false;
					}
				}
				return true;
			});
			if (running) {
				return;
			}
			auto job = std::make_shared<LinkJob>();
			job->meshes = std::move(a_meshes);
			linkJobs.push_back(job);
			Background().Post([job] {
				const auto started = std::chrono::steady_clock::now();
				LinkFresh(job->meshes, job->limbs);
				job->ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
				job->done.store(true, std::memory_order_release);
			});
		}

		// finished background links go into the cache (main thread)
		void DrainLinks()
		{
			for (auto it = linkJobs.begin(); it != linkJobs.end();) {
				auto& job = **it;
				if (!job.done.load(std::memory_order_acquire)) {
					++it;
					continue;
				}
				LinkEntry entry;
				for (auto& mesh : job.meshes) {
					entry.data.emplace_back(mesh.data);
					entry.frames.push_back(mesh.frame);
					entry.follow.push_back(std::move(mesh.follow));
				}
				entry.limbs = std::move(job.limbs);
				entry.lastUse = ++linkUses;
				if (linkJobLogs < 40) {
					++linkJobLogs;
					logs::debug("branches: worked out in the background how the leaves of a model hang on its branches ({} meshes, {:.1f} ms)", job.meshes.size(), job.ms);
				}
				StoreLink(std::move(entry));
				it = linkJobs.erase(it);
			}
		}

		// ---- meadows: many tufts of grass and flowers merged into a few big meshes (Grass Of The Cities' pre-baked city
		// sections: thousands of cards, 4000 units across, on ground that goes up and down). They are cut into tiles, and
		// a tile is parted like a plant of its own: while someone walks through it, a small copy draws its grass, and the
		// big mesh leaves those triangles out. The big vertex buffers are never written, only a small list of indices when
		// a tile comes or goes.

		constexpr float       kTileSize = 192.0f;     // grass is cut into squares this big
		constexpr float       kGroundCell = 64.0f;    // the ground's height is looked up in cells this big
		constexpr float       kGrounded = 30.0f;      // grass starts at most this high above it
		constexpr float       kClusterCell = 24.0f;   // flowers less than this apart are one plant
		constexpr float       kFlowerHeight = 170.0f;  // a full size sunflower
		constexpr std::size_t kMaxFieldMeshes = 32;

		// the part of one big mesh that lies in a tile
		struct TilePart
		{
			std::uint32_t                   shape{ 0 };
			std::shared_ptr<const MeshData> data;
			std::vector<std::uint8_t>       bytes;      // its vertices as they rest
			std::vector<std::uint32_t>      triangles;  // in the big mesh
		};

		struct FieldTile
		{
			Tile                  info;
			RE::NiPoint3          up{ 0.0f, 0.0f, 1.0f };  // height above the tile's ground = up . point - level (root space)
			float                 level{ 0.0f };
			std::vector<TilePart> parts;
		};

		// what the background needs of a big mesh, copied
		struct FieldSource
		{
			std::vector<std::uint8_t>  raw;
			std::uint32_t              count{ 0 };
			RE::BSGraphics::VertexDesc desc{};
			RE::NiBound                bound{};
			RE::NiTransform            local;  // under the root
			std::vector<std::uint16_t> indices;
			bool                       cutOut{ false };
			Bark                       bark{ Bark::kNo };
		};

		struct FieldWork
		{
			std::vector<FieldSource> sources;
			std::vector<FieldTile>   tiles;
			std::size_t              cards{ 0 };
			std::size_t              clusters{ 0 };
			float                    ms{ 0.0f };
			std::atomic<bool>        done{ false };
		};

		struct Field
		{
			struct Shape
			{
				RE::NiPointer<RE::BSGeometry> geometry;
				TriShape*                     shared{ nullptr };  // the game's
				TriShape*                     own{ nullptr };     // ours while some tile is left out: the same vertices, fewer triangles
				std::vector<std::uint16_t>    left;
				int                           cuts{ 0 };
			};
			RE::NiPointer<RE::NiAVObject> root;
			std::vector<Shape>            shapes;
			std::shared_ptr<FieldWork>    work;  // the background never holds anything of the game's
			std::vector<Tile>             tiles;
			bool                          ready{ false };
			int                           cuts{ 0 };
			std::uint64_t                 lastUse{ 0 };
		};
		std::unordered_map<const RE::NiAVObject*, std::shared_ptr<Field>> fields;

		std::int64_t CellKey(float a_x, float a_y, float a_size, int a_dx = 0, int a_dy = 0)
		{
			const auto x = static_cast<std::int64_t>(std::floor(a_x / a_size)) + a_dx;
			const auto y = static_cast<std::int64_t>(std::floor(a_y / a_size)) + a_dy;
			return (x << 32) ^ (y & 0xFFFFFFFF);
		}

		// some pieces of a big mesh as a mesh of their own
		TilePart Slice(const FieldSource& a_source, std::uint32_t a_shape, const MeshData& a_whole, const std::vector<std::uint32_t>& a_pieces,
			const std::vector<std::vector<std::uint32_t>>& a_trianglesOf, bool a_blades, float a_height)
		{
			TilePart part;
			part.shape = a_shape;
			auto data = std::make_shared<MeshData>();
			data->stride = a_whole.stride;
			data->posOffset = a_whole.posOffset;
			data->full = a_whole.full;
			// (flowers planted small bend like the full size ones: what counts as a stem or a leaf goes by the plant's height)
			data->unit = a_whole.unit * (a_blades ? 1.0f : std::clamp(kFlowerHeight / std::max(a_height, 1.0f), 1.0f, 5.0f));
			data->blades = a_blades;
			data->askBlades = a_blades;
			if (!a_blades) {
				data->bark = a_source.bark;
				data->woody = a_source.bark == Bark::kYes;
			}
			std::unordered_map<std::uint32_t, std::uint16_t> renumbered;
			RE::NiPoint3                                     lo{ FLT_MAX, FLT_MAX, FLT_MAX };
			RE::NiPoint3                                     hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
			for (const auto j : a_pieces) {
				for (const auto v : a_whole.pieces[j].verts) {
					renumbered.emplace(v, static_cast<std::uint16_t>(data->pos.size()));
					const auto& p = a_whole.pos[v];
					data->pos.push_back(p);
					lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
					hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
					const auto* const from = a_source.raw.data() + static_cast<std::size_t>(v) * a_whole.stride;
					part.bytes.insert(part.bytes.end(), from, from + a_whole.stride);
				}
			}
			for (const auto j : a_pieces) {
				for (const auto t : a_trianglesOf[j]) {
					part.triangles.push_back(t);
					for (std::size_t k = 0; k < 3; ++k) {
						data->indices.push_back(renumbered.at(a_whole.indices[static_cast<std::size_t>(t) * 3 + k]));
					}
				}
			}
			data->count = static_cast<std::uint32_t>(data->pos.size());
			data->bound.center = (lo + hi) * 0.5f;
			data->bound.radius = (hi - lo).Length() * 0.5f;
			data->zmin = lo.z;
			data->span = hi.z - lo.z;
			FindPieces(*data);
			part.data = std::move(data);
			return part;
		}

		// the tile's ground: the plane through the feet of its grass (a gust tilts the grass along it)
		void FitGround(FieldTile& a_tile, const std::vector<RE::NiPoint3>& a_feet)
		{
			if (a_feet.empty()) {
				a_tile.level = a_tile.info.min.z;
				return;
			}
			RE::NiPoint3 mean;
			for (const auto& p : a_feet) {
				mean += p;
			}
			mean /= static_cast<float>(a_feet.size());
			float sxx = 0.0f;
			float syy = 0.0f;
			float sxy = 0.0f;
			float sxz = 0.0f;
			float syz = 0.0f;
			for (const auto& p : a_feet) {
				const auto d = p - mean;
				sxx += d.x * d.x;
				syy += d.y * d.y;
				sxy += d.x * d.y;
				sxz += d.x * d.z;
				syz += d.y * d.z;
			}
			const float det = sxx * syy - sxy * sxy;
			if (det > 0.05f * sxx * syy && det > 1.0f) {
				a_tile.up.x = -std::clamp((sxz * syy - syz * sxy) / det, -1.5f, 1.5f);
				a_tile.up.y = -std::clamp((syz * sxx - sxz * sxy) / det, -1.5f, 1.5f);
			}
			a_tile.level = a_tile.up.Dot(mean);
		}

		// the slow work, once per meadow, in the background: which pieces are grass, which are flowers, what goes in which tile
		void SplitField(FieldWork& a_work)
		{
			struct Whole
			{
				MeshData                                data;
				std::vector<RE::NiPoint3>               at;         // root space
				std::vector<float>                      low;        // per piece
				std::vector<std::vector<std::uint32_t>> triangles;  // per piece
				bool                                    used{ false };
				bool                                    grass{ false };
			};
			std::vector<Whole>                      wholes(a_work.sources.size());
			std::unordered_map<std::int64_t, float> ground;
			for (std::size_t s = 0; s < wholes.size(); ++s) {
				const auto& source = a_work.sources[s];
				auto&       whole = wholes[s];
				auto&       data = whole.data;
				Layout      layout;
				const std::vector<std::vector<std::uint16_t>> lists{ source.indices };
				if (!ReadLayout(source.raw.data(), source.desc, source.count, static_cast<std::uint32_t>(source.raw.size()), lists, &source.bound, layout) ||
					layout.indices == SIZE_MAX) {
					continue;
				}
				data.count = source.count;
				data.stride = layout.stride;
				data.posOffset = layout.posOffset;
				data.full = layout.full;
				data.pos = std::move(layout.pos);
				data.indices = source.indices;
				data.unit = source.local.scale;
				Connect(data);
				whole.used = true;
				whole.at.resize(data.count);
				whole.low.assign(data.pieces.size(), FLT_MAX);
				for (std::uint32_t v = 0; v < data.count; ++v) {
					const auto p = source.local * data.pos[v];
					whole.at[v] = p;
					const auto [it, added] = ground.try_emplace(CellKey(p.x, p.y, kGroundCell), p.z);
					if (!added) {
						it->second = std::min(it->second, p.z);
					}
					auto& low = whole.low[data.piece[v]];
					low = std::min(low, p.z);
				}
				whole.triangles.resize(data.pieces.size());
				for (std::uint32_t t = 0; static_cast<std::size_t>(t) * 3 + 2 < data.indices.size(); ++t) {
					whole.triangles[data.piece[data.indices[static_cast<std::size_t>(t) * 3]]].push_back(t);
				}
			}

			// grass: cut-out cards that start at the ground; anything else (stems, their leaves and flowers) is a plant
			// (grass on steep banks: 67% and more of its cards; the flowers of sunflowers: 19% at most)
			for (std::size_t s = 0; s < wholes.size(); ++s) {
				auto& whole = wholes[s];
				if (!whole.used || !a_work.sources[s].cutOut) {
					continue;
				}
				const auto  total = whole.data.pieces.size();
				std::size_t cards = 0;
				std::size_t standing = 0;
				for (std::size_t j = 0; j < total; ++j) {
					const auto& verts = whole.data.pieces[j].verts;
					cards += verts.size() <= kBladeVerts ? 1 : 0;
					const auto& p = whole.at[verts.front()];
					const auto  it = ground.find(CellKey(p.x, p.y, kGroundCell));
					standing += it != ground.end() && whole.low[j] <= it->second + kGrounded ? 1 : 0;
				}
				whole.grass = cards * 100 >= total * 95 && standing * 100 >= total * 45;
				a_work.cards += whole.grass ? total : 0;
			}
			if (a_work.cards == 0) {
				return;  // no meadow
			}

			// which pieces go in which tile
			using Pieces = std::map<std::uint32_t, std::vector<std::uint32_t>>;  // per mesh
			std::map<std::int64_t, Pieces> squares;
			std::map<std::int64_t, Pieces> plants;
			// plants: small cells of the ground with something of them above, next to each other
			std::unordered_map<std::int64_t, std::uint32_t> cellIndex;
			std::vector<RE::NiPoint2>                       cellAt;
			for (const auto& whole : wholes) {
				if (!whole.used || whole.grass) {
					continue;
				}
				for (const auto& p : whole.at) {
					if (cellIndex.try_emplace(CellKey(p.x, p.y, kClusterCell), static_cast<std::uint32_t>(cellAt.size())).second) {
						cellAt.push_back({ p.x, p.y });
					}
				}
			}
			std::vector<std::uint32_t> parent(cellAt.size());
			std::iota(parent.begin(), parent.end(), 0u);
			for (std::uint32_t c = 0; c < cellAt.size(); ++c) {
				for (int dx = -1; dx <= 1; ++dx) {
					for (int dy = -1; dy <= 1; ++dy) {
						if (const auto it = cellIndex.find(CellKey(cellAt[c].x, cellAt[c].y, kClusterCell, dx, dy)); it != cellIndex.end()) {
							Unite(parent, c, it->second);
						}
					}
				}
			}
			for (std::uint32_t s = 0; s < wholes.size(); ++s) {
				const auto& whole = wholes[s];
				if (!whole.used) {
					continue;
				}
				for (std::uint32_t j = 0; j < whole.data.pieces.size(); ++j) {
					const auto& verts = whole.data.pieces[j].verts;
					if (whole.grass) {
						RE::NiPoint3 sum;
						for (const auto v : verts) {
							sum += whole.at[v];
						}
						sum /= static_cast<float>(verts.size());
						squares[CellKey(sum.x, sum.y, kTileSize)][s].push_back(j);
					} else {
						const auto& p = whole.at[verts.front()];
						plants[Find(parent, cellIndex.at(CellKey(p.x, p.y, kClusterCell)))][s].push_back(j);
					}
				}
			}

			const auto add = [&](const Pieces& a_pieces, bool a_grass) {
				FieldTile tile;
				tile.info.grass = a_grass;
				tile.info.min = { FLT_MAX, FLT_MAX, FLT_MAX };
				tile.info.max = { -FLT_MAX, -FLT_MAX, -FLT_MAX };
				std::vector<RE::NiPoint3> feet;
				for (const auto& [s, pieces] : a_pieces) {
					const auto& whole = wholes[s];
					for (const auto j : pieces) {
						const auto& verts = whole.data.pieces[j].verts;
						for (const auto v : verts) {
							const auto& p = whole.at[v];
							auto&       lo = tile.info.min;
							auto&       hi = tile.info.max;
							lo = { std::min(lo.x, p.x), std::min(lo.y, p.y), std::min(lo.z, p.z) };
							hi = { std::max(hi.x, p.x), std::max(hi.y, p.y), std::max(hi.z, p.z) };
						}
						if (a_grass) {
							const auto& p = whole.at[verts.front()];
							feet.push_back({ p.x, p.y, whole.low[j] });
						}
					}
				}
				for (const auto& [s, pieces] : a_pieces) {
					tile.parts.push_back(Slice(a_work.sources[s], s, wholes[s].data, pieces, wholes[s].triangles, a_grass, tile.info.max.z - tile.info.min.z));
				}
				FitGround(tile, feet);
				a_work.tiles.push_back(std::move(tile));
			};
			for (const auto& [key, pieces] : squares) {
				add(pieces, true);
			}
			for (const auto& [key, pieces] : plants) {
				add(pieces, false);
			}
			a_work.clusters = plants.size();
			for (auto& source : a_work.sources) {
				source.raw = {};  // every tile has its own bytes now
			}
		}

		// leaves a tile's triangles out of the big mesh (a_out), or puts them back
		bool Cut(Field& a_field, const TilePart& a_part, bool a_out)
		{
			auto&       shape = a_field.shapes[a_part.shape];
			const auto& all = a_field.work->sources[a_part.shape].indices;
			auto&       runtime = shape.geometry->GetGeometryRuntimeData();
			if (a_out && runtime.rendererData != shape.shared && runtime.rendererData != shape.own) {
				return false;  // something else changed the mesh
			}
			const auto mark = [&](bool a_gone) {
				for (const auto t : a_part.triangles) {
					for (std::size_t k = 0; k < 3; ++k) {
						const auto i = static_cast<std::size_t>(t) * 3 + k;
						shape.left[i] = a_gone ? std::uint16_t{ 0 } : all[i];  // a triangle without area: nothing drawn
					}
				}
			};
			if (!a_out && shape.cuts <= 1) {
				// all of it is back: the game's own mesh data too
				if (runtime.rendererData == shape.own) {
					runtime.rendererData = shape.shared;
				}
				if (shape.own) {
					shape.own->rawVertexData = nullptr;  // the game's CPU copies aren't ours to keep pointing at
					shape.own->rawIndexData = nullptr;
					Retire(nullptr, shape.own);
				}
				shape.own = nullptr;
				shape.left = {};
				shape.cuts = 0;
				--a_field.cuts;
				return true;
			}
			if (shape.cuts == 0) {
				shape.left = all;
			}
			mark(a_out);
			D3D11_BUFFER_DESC desc{};
			desc.ByteWidth = static_cast<UINT>(shape.left.size() * sizeof(std::uint16_t));
			desc.Usage = D3D11_USAGE_DEFAULT;
			desc.BindFlags = D3D11_BIND_INDEX_BUFFER;
			auto* const buffer = Create(desc, shape.left.data());
			if (!buffer && a_out) {
				mark(false);
				return false;
			}
			if (!shape.own) {
				shape.own = static_cast<TriShape*>(RE::malloc(sizeof(TriShape)));
				std::memcpy(shape.own, shape.shared, sizeof(TriShape));
				shape.own->refCount = 1;
				shape.own->indexBuffer = nullptr;
				D3D(shape.own->vertexBuffer)->AddRef();
			}
			if (buffer) {
				auto* const old = D3D(shape.own->indexBuffer);
				shape.own->indexBuffer = reinterpret_cast<REX::W32::ID3D11Buffer*>(buffer);
				if (old) {
					Retire(old, nullptr);
				}
			}
			runtime.rendererData = shape.own;
			shape.cuts += a_out ? 1 : -1;
			a_field.cuts += a_out ? 1 : -1;
			return true;
		}

		// the copy that draws the bits: the same mesh, every vertex folded away but the flying pieces
		bool MakeBitsLayer(Mesh& a_mesh, RE::NiNode* a_root)
		{
			const auto& data = *a_mesh.data;
			a_mesh.bitsBytes = a_mesh.bytes;
			for (std::uint32_t v = 0; v < data.count; ++v) {
				WritePosition(a_mesh.bitsBytes.data() + static_cast<std::size_t>(v) * data.stride, data, data.bound.center);
			}
			RE::BSGeometry* source = a_mesh.hidden ? a_mesh.hidden.get() : a_mesh.geometry.get();
			TriShape*       sourceTri = a_mesh.hidden ? a_mesh.hidden->GetGeometryRuntimeData().rendererData : a_mesh.shared;
			auto* const     own = a_mesh.own;
			RE::BSShaderProperty* shader = a_mesh.hidden ? a_mesh.geometry->GetGeometryRuntimeData().shaderProperty.get() : nullptr;
			const auto            triangles = data.indices.empty() ? static_cast<std::uint32_t>(static_cast<RE::BSTriShape*>(a_mesh.geometry.get())->GetTrishapeRuntimeData().triangleCount) :
			                                                         static_cast<std::uint32_t>(data.indices.size() / 3);
			const auto desc = a_mesh.gpu ? a_mesh.flatDesc : own->vertexDesc;
			auto* const index = a_mesh.gpu ? reinterpret_cast<REX::W32::ID3D11Buffer*>(a_mesh.flatIndex) : own->indexBuffer;
			if (!MakeLayer(a_mesh.bitsLayer, a_root, source, sourceTri, a_mesh.local, desc, index, data.count, triangles, shader, data.RawBound(), a_mesh.desc,
					a_mesh.bitsBytes, data.indices)) {
				return false;
			}
			if (a_mesh.gpu) {
				if (auto* const material = a_mesh.bitsLayer.node->GetGeometryRuntimeData().shaderProperty.get()) {
					material->SetFlags(RE::BSShaderProperty::EShaderPropertyFlag8::kSkinned, false);
				}
			}
			return true;
		}
	}

	class Plant
	{
	public:
		RE::NiPointer<RE::NiNode> root;
		std::vector<Mesh>         meshes;
		std::vector<PlantLimb>    limbs;
		std::vector<Bend>         bends;    // per limb, root space: what is drawn (eases toward targets)
		std::vector<Bend>         targets;  // per limb: where the bodies push it now
		bool                      settling{ false };
		bool                      wall{ false };  // ivy on a wall: leaves lift off it about their top
		std::shared_ptr<Field>    field;          // a tile of a meadow (tile = its index), else none
		std::size_t               tile{ 0 };
		std::vector<float>        lastKey;
		float                     sinceUpload{ 1.0f };  // seconds since its buffers were last replaced
	};

	void PlantDeleter::operator()(Plant* a_plant) const
	{
		if (!a_plant) {
			return;
		}
		for (auto& mesh : a_plant->meshes) {
			if (mesh.cut) {
				Cut(*a_plant->field, *mesh.part, false);
			}
			Uninstall(mesh);
		}
		--attached;
		delete a_plant;
	}

	PlantPtr Attach(RE::NiAVObject* a_root, const RE::NiTransform& a_rootRest, bool a_bits, bool a_wall, bool a_tree, bool a_blades)
	{
		auto* const root = a_root ? a_root->AsNode() : nullptr;
		if (!root || !Device()) {
			return nullptr;
		}
		const auto started = std::chrono::steady_clock::now();
		PlantPtr   plant(new Plant);
		++attached;  // the deleter takes it back
		plant->root = RE::NiPointer<RE::NiNode>(root);
		plant->wall = a_wall;
		plant->meshes.reserve(kMaxMeshes);

		// first the list (our copies are added under the root while we go); what isn't used goes to the log once per model
		std::vector<RE::BSGeometry*> geometries;
		std::string                  skipped;
		bool                         probing = false;
		auto note = [&](RE::BSGeometry* a_geometry, std::string_view a_why) {
			if (probing) {
				return;
			}
			skipped += std::format("{}'{}': {}", skipped.empty() ? "" : "; ", a_geometry->name.c_str(), a_why);
		};
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			if (a_geometry->GetFlags().any(RE::NiAVObject::Flag::kHidden)) {
				note(a_geometry, "hidden");
			} else if (a_geometry->GetType() != RE::BSGeometry::Type::kTriShape) {
				note(a_geometry, std::format("geometry type {}", static_cast<int>(a_geometry->GetType().get())));
			} else {
				geometries.push_back(a_geometry);
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});

		// First a quick look that makes nothing: is this model's slow work (its meshes split into pieces, its leaves linked
		// to their branches) done? If not, it starts in the background and the plant is tried again next frame.
		attachWaiting = false;
		DrainLinks();
		std::vector<Mesh> probe;
		bool              waiting = false;
		for (int pass = 0; pass < 2; ++pass) {
			probing = pass == 0;
			if (pass == 1) {
				if (waiting) {
					attachWaiting = true;
					return nullptr;
				}
				if (!probe.empty() && !FindLink(probe)) {
					StartLink(std::move(probe));
					attachWaiting = true;
					return nullptr;
				}
			}
			for (auto* const geometry : geometries) {
				if ((probing ? probe.size() : plant->meshes.size()) >= kMaxMeshes) {
					note(geometry, "too many meshes in one plant");
					continue;
				}
				if (Ground(geometry)) {
					note(geometry, "rock or ground part, stays still");
					continue;
				}
				auto&       runtime = geometry->GetGeometryRuntimeData();
				auto* const tri = runtime.rendererData;
				auto* const skinPartition = runtime.skinInstance ? runtime.skinInstance->skinPartition.get() : nullptr;
				const bool  skinned = runtime.skinInstance || runtime.vertexDesc.HasFlag(Vertex::VF_SKINNED) ||
				                     (tri && tri->vertexDesc.HasFlag(Vertex::VF_SKINNED));
				const auto  shapeCount = static_cast<RE::BSTriShape*>(geometry)->GetTrishapeRuntimeData().vertexCount;
				Mesh        mesh;
				if (FarLevel(geometry, a_root)) {
					note(geometry, "far detail level (the LOD0 next to it is parted)");
					continue;
				}
				mesh.active = Shown(geometry, a_root);
				if (!mesh.active && !probing && switchLogs++ < 10) {
					// parted anyway: the copies sit next to their source, so the game's own switch picks what is drawn
					logs::debug("branches: mesh '{}' looks like a hidden detail level ({}), parted anyway", geometry->name.c_str(), SwitchState(geometry, a_root));
				}

				if (skinned && runtime.skinInstance && skinPartition) {
					if (!AttachSkinned(mesh, root, geometry, probing, a_tree)) {
						waiting = waiting || (probing && dataPending);
						note(geometry, "animated, see the line above");
						continue;
					}
				} else {
					if (skinned || !tri || !tri->vertexBuffer || !tri->indexBuffer) {
						note(geometry, std::format("skin {} partition {} renderer data {} vertex buffer {} skinned flag {} vertices {}", runtime.skinInstance ? "yes" : "no",
							skinPartition ? "yes" : "no", tri ? "yes" : "no", tri && tri->vertexBuffer ? "yes" : "no", skinned ? "yes" : "no", shapeCount));
						continue;
					}
					if (!tri->rawVertexData) {
						note(geometry, "no CPU copy of its vertices");
						if (!cpuMissing.exchange(true)) {
							logs::info("branches: a mesh ({}) has no CPU copy of its vertices, it only leans as a whole", geometry->name.c_str());
						}
						continue;
					}
					const std::uint32_t count = shapeCount;
					if (count == 0 || count > kMaxVertices || !UnderRoot(geometry, a_root, mesh.local)) {
						note(geometry, std::format("{} vertices", count));
						continue;
					}
					D3D11_BUFFER_DESC indexDesc{};
					D3D(tri->vertexBuffer)->GetDesc(&mesh.desc);
					D3D(tri->indexBuffer)->GetDesc(&indexDesc);
					const std::uint32_t indexCount = std::min<std::uint32_t>(static_cast<RE::BSTriShape*>(geometry)->GetTrishapeRuntimeData().triangleCount * 3u, indexDesc.ByteWidth / 2u);
					std::vector<std::vector<std::uint16_t>> indices;
					if (tri->rawIndexData && indexCount >= 3) {
						indices.emplace_back(tri->rawIndexData, tri->rawIndexData + indexCount);
						if (std::ranges::any_of(indices[0], [&](std::uint16_t a_i) { return a_i >= count; })) {
							indices.clear();
						}
					}
					mesh.data = DataOf(geometry, tri->rawVertexData, tri->vertexDesc, count, mesh.desc.ByteWidth, indices, &geometry->GetModelData().modelBound,
						Woody(geometry, a_tree), &mesh.local.rotate, true, a_tree ? &mesh.local : nullptr, a_blades);
					if (!mesh.data && dataPending) {
						waiting = true;
						continue;
					}
					if (!mesh.data) {
						note(geometry, "vertex layout not understood");
						continue;
					}
					mesh.frame = Frame(mesh.local, *mesh.data);
					// a part mostly under the plant's foot (a nirnroot's bulb and roots): the ground holds it
					if (!a_wall && !mesh.data->pos.empty()) {
						const auto&  r = mesh.frame.rotate.entry;
						std::size_t  below = 0;
						for (const auto& p : mesh.data->pos) {
							const float z = mesh.frame.translate.z + mesh.frame.scale * (r[2][0] * p.x + r[2][1] * p.y + r[2][2] * p.z);
							below += z < -2.0f ? 1 : 0;
						}
						if (below * 10 >= mesh.data->pos.size() * 6) {
							note(geometry, "under the ground, stays still");
							continue;
						}
					}
					const std::size_t used = static_cast<std::size_t>(count) * mesh.data->stride;
					if (used > mesh.desc.ByteWidth) {
						note(geometry, "vertices bigger than the buffer");
						continue;  // not the layout we expect
					}
					if (probing) {
						Mesh light;
						light.data = mesh.data;
						light.frame = mesh.frame;
						probe.push_back(std::move(light));
						continue;
					}
					mesh.desc.Usage = D3D11_USAGE_DEFAULT;
					mesh.desc.CPUAccessFlags = 0;
					mesh.bytes.assign(mesh.desc.ByteWidth, 0);
					std::memcpy(mesh.bytes.data(), tri->rawVertexData, used);
					mesh.oldBound = geometry->GetModelData().modelBound;
					mesh.geometry = RE::NiPointer<RE::BSGeometry>(geometry);
					mesh.shared = tri;
					mesh.own = static_cast<TriShape*>(RE::malloc(sizeof(TriShape)));
					std::memcpy(mesh.own, tri, sizeof(TriShape));
					mesh.own->vertexBuffer = nullptr;
					mesh.own->refCount = 1;
					D3D(mesh.own->indexBuffer)->AddRef();
				}

				mesh.frame = Frame(mesh.local, *mesh.data);
				if (probing) {
					// an animated mesh measured by AttachSkinned
					Mesh light;
					light.data = mesh.data;
					light.frame = mesh.frame;
					probe.push_back(std::move(light));
					continue;
				}
				// rest transform of this mesh: the root's rest, then the nodes below it (they never move)
				const auto rest = Compose(a_rootRest, mesh.frame);
				mesh.toModel = rest.rotate.Transpose();
				mesh.origin = rest.translate;
				mesh.invScale = rest.scale > 1e-4f ? 1.0f / rest.scale : 1.0f;
				mesh.bits = a_bits && !mesh.data->chips.empty();
				plant->meshes.push_back(std::move(mesh));
			}
		}
		if (!skipped.empty() && skipReports.size() < 40 && skipReports.insert(skipped).second) {
			logs::debug("branches: plant '{}' ({} of its meshes parted), not parted: {}", a_root->name.c_str(), plant->meshes.size(), skipped);
		}
		if (plant->meshes.empty()) {
			return nullptr;
		}
		const bool cached = Link(plant->meshes, plant->limbs);
		if (readyLogs < 60) {
			++readyLogs;
			const auto ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
			logs::debug("branches: plant '{}' ready in {:.1f} ms ({})", a_root->name.c_str(), ms,
				cached ? "how its leaves hang on its branches known from before" : "worked out how its leaves hang on its branches");
		}
		plant->bends.assign(plant->limbs.size(), {});
		plant->targets.assign(plant->limbs.size(), {});
		// per model once: how its meshes were read (what moves with what)
		if (linkReports < 40 && linkedModels.insert(a_root->name.c_str()).second) {
			++linkReports;
			std::string meshes;
			for (const auto& mesh : plant->meshes) {
				const auto& data = *mesh.data;
				const auto  following = std::ranges::count_if(mesh.follow, [](std::int32_t a_f) { return a_f >= 0; });
				const auto  big = std::ranges::count_if(data.pieces, [](const MeshData::Piece& a_p) { return a_p.big; });
				meshes += std::format("{}'{}' ({}{} pieces, {} big, {} limbs, {} go with a branch or stem)", meshes.empty() ? "" : "; ",
					mesh.geometry->name.c_str(), data.woody ? "bark, " : "", data.pieces.size(), big, data.limbs.size(), following);
			}
			logs::debug("branches: plant '{}': {}", a_root->name.c_str(), meshes);
		}
		return plant;
	}

	TileState TilesOf(RE::NiAVObject* a_root, std::span<const Tile>& a_out)
	{
		a_out = {};
		if (!a_root) {
			return TileState::kNone;
		}
		if (const auto it = fields.find(a_root); it != fields.end()) {
			auto& field = *it->second;
			field.lastUse = frame;
			if (!field.work) {
				return TileState::kNone;
			}
			if (!field.ready) {
				if (!field.work->done.load(std::memory_order_acquire)) {
					return TileState::kPending;
				}
				field.ready = true;
				for (const auto& tile : field.work->tiles) {
					field.tiles.push_back(tile.info);
				}
				logs::debug("meadow '{}': {} meshes, {} grass cards in {} tiles, {} other plants ({:.0f} ms in the background)", a_root->name.c_str(),
					field.shapes.size(), field.work->cards, field.tiles.size() - field.work->clusters, field.work->clusters, field.work->ms);
			}
			a_out = field.tiles;
			return field.tiles.empty() ? TileState::kNone : TileState::kReady;
		}

		auto field = std::make_shared<Field>();
		field->root = RE::NiPointer<RE::NiAVObject>(a_root);
		field->lastUse = frame;
		auto work = std::make_shared<FieldWork>();
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			auto&       runtime = a_geometry->GetGeometryRuntimeData();
			auto* const property = runtime.shaderProperty.get();
			auto* const tri = runtime.rendererData;
			if (field->shapes.size() >= kMaxFieldMeshes || a_geometry->GetFlags().any(RE::NiAVObject::Flag::kHidden) ||
				a_geometry->GetType() != RE::BSGeometry::Type::kTriShape || runtime.skinInstance || !property ||
				!property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim) || !tri || !tri->vertexBuffer || !tri->indexBuffer ||
				!tri->rawVertexData || !tri->rawIndexData || tri->vertexDesc.HasFlag(Vertex::VF_SKINNED) || FarLevel(a_geometry, a_root)) {
				return RE::BSVisit::BSVisitControl::kContinue;  // stays as it is
			}
			const auto& shape = static_cast<RE::BSTriShape*>(a_geometry)->GetTrishapeRuntimeData();
			FieldSource source;
			source.count = shape.vertexCount;
			const std::uint32_t indexCount = shape.triangleCount * 3u;
			D3D11_BUFFER_DESC   vertexDesc{};
			D3D11_BUFFER_DESC   indexDesc{};
			D3D(tri->vertexBuffer)->GetDesc(&vertexDesc);
			D3D(tri->indexBuffer)->GetDesc(&indexDesc);
			if (source.count == 0 || indexCount < 3 || indexDesc.ByteWidth < indexCount * 2u || !UnderRoot(a_geometry, a_root, source.local) ||
				source.local.rotate.entry[2][2] < 0.995f || source.local.scale < 1e-3f) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			source.indices.assign(tri->rawIndexData, tri->rawIndexData + indexCount);
			if (std::ranges::any_of(source.indices, [&](std::uint16_t a_i) { return a_i >= source.count; })) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const std::size_t stride = vertexDesc.ByteWidth / source.count;
			source.raw.assign(tri->rawVertexData, tri->rawVertexData + stride * source.count);
			source.desc = tri->vertexDesc;
			source.bound = a_geometry->GetModelData().modelBound;
			source.cutOut = runtime.alphaProperty && runtime.alphaProperty->GetAlphaTesting();
			source.bark = Woody(a_geometry);
			Field::Shape ours;
			ours.geometry = RE::NiPointer<RE::BSGeometry>(a_geometry);
			ours.shared = tri;
			field->shapes.push_back(std::move(ours));
			work->sources.push_back(std::move(source));
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		const bool any = !field->shapes.empty();
		if (any) {
			field->work = work;
		}
		fields[a_root] = std::move(field);
		if (!any) {
			return TileState::kNone;
		}
		Background().Post([work] {
			const auto started = std::chrono::steady_clock::now();
			SplitField(*work);
			work->ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - started).count();
			work->done.store(true, std::memory_order_release);
		});
		return TileState::kPending;
	}

	PlantPtr AttachTile(RE::NiAVObject* a_root, const RE::NiTransform& a_rootRest, std::size_t a_tile)
	{
		attachWaiting = false;
		auto* const root = a_root ? a_root->AsNode() : nullptr;
		const auto  found = fields.find(a_root);
		if (!root || !Device() || found == fields.end() || !found->second->ready || a_tile >= found->second->tiles.size()) {
			return nullptr;
		}
		const auto  field = found->second;
		const auto& tile = field->work->tiles[a_tile];
		field->lastUse = frame;
		if (!tile.info.grass) {
			// how the leaves and flowers hang on their stems: worked out in the background once
			DrainLinks();
			std::vector<Mesh> probe;
			for (const auto& part : tile.parts) {
				Mesh light;
				light.data = part.data;
				light.frame = field->work->sources[part.shape].local;
				probe.push_back(std::move(light));
			}
			if (!FindLink(probe)) {
				StartLink(std::move(probe));
				attachWaiting = true;
				return nullptr;
			}
		}

		PlantPtr plant(new Plant);
		++attached;  // the deleter takes it back
		plant->root = RE::NiPointer<RE::NiNode>(root);
		plant->field = field;
		plant->tile = a_tile;
		plant->meshes.reserve(tile.parts.size());
		for (const auto& part : tile.parts) {
			const auto& shape = field->shapes[part.shape];
			const auto& data = *part.data;
			auto&       mesh = plant->meshes.emplace_back();
			mesh.part = &part;
			mesh.data = part.data;
			mesh.local = field->work->sources[part.shape].local;
			mesh.frame = mesh.local;
			mesh.bytes = part.bytes;
			mesh.desc.ByteWidth = static_cast<UINT>(part.bytes.size());
			mesh.desc.Usage = D3D11_USAGE_DEFAULT;
			mesh.desc.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			D3D11_BUFFER_DESC indexDesc{};
			indexDesc.ByteWidth = static_cast<UINT>(data.indices.size() * sizeof(std::uint16_t));
			indexDesc.Usage = D3D11_USAGE_DEFAULT;
			indexDesc.BindFlags = D3D11_BIND_INDEX_BUFFER;
			auto* const index = Create(indexDesc, data.indices.data());
			if (!index) {
				return nullptr;
			}
			const bool made = MakeLayer(mesh.still, root, shape.geometry.get(), shape.shared, mesh.local, shape.shared->vertexDesc,
				reinterpret_cast<REX::W32::ID3D11Buffer*>(index), data.count, static_cast<std::uint32_t>(part.triangles.size()), nullptr, data.bound,
				mesh.desc, mesh.bytes, data.indices);
			index->Release();  // the copy holds it
			if (!made) {
				return nullptr;
			}
			mesh.geometry = mesh.still.node;
			mesh.geometry->previousWorld = mesh.geometry->world;  // it didn't move: it stood there in the big mesh
			mesh.own = mesh.still.tri;
			mesh.installed = true;
			mesh.oldBound = data.bound;
			const auto rest = Compose(a_rootRest, mesh.frame);
			mesh.toModel = rest.rotate.Transpose();
			mesh.origin = rest.translate;
			mesh.invScale = rest.scale > 1e-4f ? 1.0f / rest.scale : 1.0f;
		}
		// all copies are there: the big meshes leave their part out
		for (auto& mesh : plant->meshes) {
			mesh.cut = Cut(*field, *mesh.part, true);
			if (!mesh.cut) {
				return nullptr;
			}
		}
		if (tile.info.grass) {
			for (auto& mesh : plant->meshes) {
				mesh.fromRoot = mesh.frame.Invert();
				mesh.follow.assign(mesh.data->pieces.size(), -1);
				mesh.shape = mesh.data->pos;
			}
		} else {
			Link(plant->meshes, plant->limbs);
		}
		plant->bends.assign(plant->limbs.size(), {});
		plant->targets.assign(plant->limbs.size(), {});
		return plant;
	}

	void Sway(Plant& a_plant, const RE::NiTransform& a_rootRest, RE::NiPoint2 a_lean)
	{
		if (!a_plant.field) {
			return;
		}
		// every point moves along the lean by its height above the tile's ground: a transform of the copies, so the game
		// knows how they move
		const auto&     tile = a_plant.field->work->tiles[a_plant.tile];
		const auto      lean = a_rootRest.rotate.Transpose() * RE::NiPoint3{ a_lean.x, a_lean.y, 0.0f };
		RE::NiTransform sway;
		const float     l[3]{ lean.x, lean.y, lean.z };
		const float     up[3]{ tile.up.x, tile.up.y, tile.up.z };
		for (int r = 0; r < 3; ++r) {
			for (int c = 0; c < 3; ++c) {
				sway.rotate.entry[r][c] = (r == c ? 1.0f : 0.0f) + l[r] * up[c];
			}
		}
		sway.translate = lean * -tile.level;
		sway.scale = 1.0f;
		RE::NiUpdateData update;
		update.time = 0.0f;
		update.flags = RE::NiUpdateData::Flag::kDisableCollision;
		for (auto& mesh : a_plant.meshes) {
			auto* const node = mesh.geometry.get();
			auto* const parent = node ? node->parent : nullptr;
			if (!parent) {
				continue;
			}
			auto local = Compose(sway, mesh.local);
			if (parent != a_plant.root.get()) {
				RE::NiTransform above;
				if (!UnderRoot(parent, a_plant.root.get(), above)) {
					continue;
				}
				local = Compose(above.Invert(), local);
			}
			node->local = local;
			node->UpdateWorldData(&update);
			node->UpdateWorldBound();
			auto sphere = node->worldBound;
			sphere.radius *= 1.15f;
			Contain(node, sphere);
		}
	}

	void Deform(Plant& a_plant, std::span<const Contact> a_contacts, float a_strength, float a_width, const BitTuning& a_bits, float a_frameDt)
	{
		// new vertex buffers only when something changed
		a_plant.sinceUpload += a_frameDt;
		const float a_dt = std::min(a_plant.sinceUpload, 0.1f);
		// nothing changed since the last upload, nothing flying, no wind bone moved: keep the buffers
		std::vector<float> key;
		key.reserve(a_contacts.size() * 6 + 2);
		key.push_back(a_strength);
		key.push_back(a_width);
		for (const auto& c : a_contacts) {
			// (a gust's amount is an angle: finer steps, or its slow end would move in visible jumps)
			key.insert(key.end(), { c.amount * (c.gust ? 4000.0f : 100.0f), c.feet.x * 2.0f, c.feet.y * 2.0f, c.feet.z * 2.0f, c.axis.x * 200.0f, c.axis.y * 200.0f });
		}
		const bool moved = key.size() != a_plant.lastKey.size() ||
		                   !std::ranges::equal(key, a_plant.lastKey, [](float a, float b) { return std::abs(a - b) < 0.5f; });
		const bool flying = std::ranges::any_of(a_plant.meshes, [](const Mesh& a_m) {
			return std::ranges::any_of(a_m.slots, [](const Bit& a_b) { return a_b.flying || a_b.shown; });
		});
		const bool spawning = a_bits.amount > 0.0f && std::ranges::any_of(a_contacts, [](const Contact& c) {
			return c.burst > 0.0f || (!c.gust && c.amount > 0.3f && c.vel.x * c.vel.x + c.vel.y * c.vel.y > 40.0f * 40.0f);
		});
		std::vector<char> swayed(a_plant.meshes.size(), 0);
		std::vector<char> draws(a_plant.meshes.size(), 0);  // new vertex buffers to write (after every mesh is bent)
		bool              swaying = false;
		for (std::size_t m = 0; m < a_plant.meshes.size(); ++m) {
			// (a copy put away needs no redraw: the game's mesh sways in its place; its bones are kept for when it's back)
			if (a_plant.meshes[m].own && UpdateBones(a_plant.meshes[m]) && !a_plant.meshes[m].gpu && a_plant.meshes[m].copyShown) {
				swayed[m] = 1;
				swaying = true;
			}
		}
		const bool settling = a_plant.settling;
		if (!moved && !flying && !spawning && !swaying && !settling) {
			return;
		}
		a_plant.sinceUpload = 0.0f;
		if (moved) {
			a_plant.lastKey = std::move(key);
		}
		const auto wind = (flying || spawning) ? Wind() : RE::NiPoint2{};
		const auto bitMeshes = std::ranges::count_if(a_plant.meshes, [](const Mesh& a_m) { return a_m.bits && a_m.own; });

		// the bodies in each mesh's model space
		struct Local
		{
			float x, y, z, top, radius, reach, dragX, dragY, amount, ax, ay, half;
			bool  gust;
		};
		std::vector<std::vector<Local>> locals(a_plant.meshes.size());
		std::vector<float>              maxMove(a_plant.meshes.size(), 0.0f);
		bool                            anyContact = false;
		// a gust in each mesh's model space: tilt direction, angle (radians) and the heights it reaches
		struct GustHere
		{
			RE::NiPoint2 dir;
			float        angle{ 0.0f };
			float        z{ 0.0f };
			float        top{ 0.0f };
			bool         on{ false };
		};
		std::vector<GustHere> gusts(a_plant.meshes.size());
		// how much of a gust reaches height a_z of mesh a_m (fades out over 60 units above its top)
		auto gustAt = [&](std::size_t a_m, float a_z) {
			const auto& g = gusts[a_m];
			return g.on && a_z > g.z - 40.0f ? 1.0f - Smooth(g.top, g.top + 60.0f, a_z) : 0.0f;
		};
		for (std::size_t m = 0; m < a_plant.meshes.size(); ++m) {
			const auto& mesh = a_plant.meshes[m];
			if (!mesh.own) {
				continue;
			}
			for (const auto& c : a_contacts) {
				if (std::abs(c.amount) < 1e-4f) {
					continue;
				}
				const auto  p = mesh.toModel * (c.feet - mesh.origin) * mesh.invScale;
				const auto  drag = mesh.toModel * RE::NiPoint3{ c.drag.x, c.drag.y, 0.0f };
				auto        axis = mesh.toModel * RE::NiPoint3{ c.axis.x, c.axis.y, 0.0f };
				const float axisLength = std::sqrt(axis.x * axis.x + axis.y * axis.y);
				axis = axisLength > 1e-4f ? axis / axisLength : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
				if (c.gust) {
					auto        dir = mesh.toModel * RE::NiPoint3{ c.drag.x, c.drag.y, 0.0f };
					const float dirLength = std::sqrt(dir.x * dir.x + dir.y * dir.y);
					if (dirLength > 1e-4f) {
						gusts[m] = { { dir.x / dirLength, dir.y / dirLength }, c.amount, p.z, p.z + c.height * mesh.invScale, true };
					}
				}
				const float r = c.radius * mesh.invScale;
				// reach > r / 0.6 keeps the push monotonic: branches never fold through each other (a gust reaches everything)
				const float reach = c.gust ? 1e7f : std::max(r * 2.4f * a_width, r / 0.6f);
				locals[m].push_back({ p.x, p.y, p.z, p.z + c.height * mesh.invScale, r, reach, drag.x, drag.y, c.amount, axis.x, axis.y,
					c.half * mesh.invScale, c.gust });
				maxMove[m] = std::max(maxMove[m], r * 1.4f);
				anyContact = true;
			}
		}

		// horizontal push at a point of mesh a_m: away from each body, along its walking, fading above the head
		auto push = [&](std::size_t a_m, const RE::NiPoint3& a_p, float a_w) {
			RE::NiPoint2 o{ 0.0f, 0.0f };
			if (a_w <= 0.0f) {
				return o;
			}
			for (const auto& l : locals[a_m]) {
				if (a_p.z > l.top + 30.0f || a_p.z < l.z - 40.0f) {
					continue;  // above the head, below the feet
				}
				if (l.gust) {
					continue;  // a gust tilts branches by an angle (below), it doesn't push them a distance
				}
				// from the nearest point of the body (a long body is a capsule)
				float       dx = a_p.x - l.x;
				float       dy = a_p.y - l.y;
				const float along = std::clamp(dx * l.ax + dy * l.ay, -l.half, l.half);
				dx -= l.ax * along;
				dy -= l.ay * along;
				const float d2 = dx * dx + dy * dy;
				if (d2 >= l.reach * l.reach) {
					continue;
				}
				const float dist = std::sqrt(d2);
				float       ux = dist > 0.01f ? dx / dist : 1.0f;
				float       uy = dist > 0.01f ? dy / dist : 0.0f;
				ux += l.dragX * kDrag;
				uy += l.dragY * kDrag;
				const float ul = std::sqrt(ux * ux + uy * uy);
				if (ul < 1e-3f) {
					continue;
				}
				const float t = (l.reach - dist) / l.reach;
				const float fade = (1.0f - Smooth(l.top, l.top + 30.0f, a_p.z)) * Smooth(l.z - 40.0f, l.z - 15.0f, a_p.z);  // soft above the head and below the feet
				const float k = l.radius * t * std::sqrt(t) * l.amount * a_w * fade;
				o.x += ux / ul * k;
				o.y += uy / ul * k;
			}
			const float o2 = o.x * o.x + o.y * o.y;
			if (o2 > maxMove[a_m] * maxMove[a_m]) {
				o *= maxMove[a_m] / std::sqrt(o2);
			}
			return o;
		};

		// 1. every limb's bend: the least turn about its pivot that gets each of its points out of the way (the
		// strongest one decides), the axis averaged over the points that want it most
		if (moved && !a_plant.wall) {
			auto& bends = a_plant.targets;
			const std::vector<Bend> before = std::move(bends);
			bends.assign(a_plant.limbs.size(), {});
			for (std::size_t li = 0; anyContact && li < a_plant.limbs.size(); ++li) {
				const auto& pl = a_plant.limbs[li];
				const auto& mesh = a_plant.meshes[pl.mesh];
				if (pl.unused || !mesh.own || locals[pl.mesh].empty()) {
					continue;
				}
				// nobody near it: no work
				const auto  center = mesh.fromRoot * pl.center;
				const float radius = pl.radius * mesh.fromRoot.scale;
				const bool  nearby = std::ranges::any_of(locals[pl.mesh], [&](const Local& l) {
                    const float dx = center.x - l.x;
                    const float dy = center.y - l.y;
                    const float r = l.reach + l.half + radius;
                    return dx * dx + dy * dy < r * r && center.z - radius < l.top + 30.0f && center.z + radius > l.z - 40.0f;
                });
				if (!nearby) {
					continue;
				}
				const auto   pivot = mesh.frame * pl.pivot;
				RE::NiPoint3 axisSum;
				float        weightSum = 0.0f;
				float        reachSum = 0.0f;
				float        theta = 0.0f;
				for (const auto& [m, v] : pl.samples) {
					const auto& sm = a_plant.meshes[m];
					const auto& p = sm.data->pos[v];
					const auto  o = push(m, p, a_strength);
					if (o.x == 0.0f && o.y == 0.0f) {
						continue;
					}
					const auto  r = sm.frame * p - pivot;
					const float s = r.Length();
					if (s < 0.5f) {
						continue;
					}
					const auto along = r / s;
					auto       across = sm.frame.rotate * RE::NiPoint3{ o.x, o.y, 0.0f } * sm.frame.scale;
					across -= along * along.Dot(across);
					const float k = across.Length();
					if (k < 1e-3f) {
						continue;
					}
					// (pushes right at the pivot get a longer lever: no wild turns)
					const float t = std::asin(std::min(k / std::max(s, pl.lever), kSinMaxBend));
					const float w = t * t;
					axisSum += along.Cross(across / k) * w;
					weightSum += w;
					reachSum += s * w;
					theta = std::max(theta, t);
				}
				// the side it went to last time wins a near tie (a branch right through the body would flip sides with
				// every small step otherwise: jitter)
				if (li < before.size() && before[li].moved && weightSum > 0.0f) {
					axisSum += before[li].axis * (weightSum * kKeepSide);
				}
				const float  axisLength = axisSum.Length();
				const bool   body = weightSum > 0.0f && axisLength > 1e-6f && theta > 1e-4f;
				RE::NiPoint3 turn = body ? axisSum / axisLength * theta : RE::NiPoint3{};
				// a gust: the whole limb tilts a little toward it (about the axis across the gust)
				float        gustTheta = 0.0f;
				const auto&  limb = mesh.data->limbs[pl.limb];
				if (!limb.verts.empty()) {
					const auto& data = *mesh.data;
					const float reach = gustAt(pl.mesh, (mesh.fromRoot * pl.center).z);
					gustTheta = gusts[pl.mesh].angle * reach * data.pieces[data.piece[limb.verts.front()]].weight;
				}
				if (gustTheta > 1e-5f) {
					const auto& g = gusts[pl.mesh];
					auto        up = mesh.frame.rotate * RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
					auto        toward = mesh.frame.rotate * RE::NiPoint3{ g.dir.x, g.dir.y, 0.0f };
					auto        across = up.Cross(toward);
					if (across.Unitize() > 1e-6f) {
						turn += across * gustTheta;
					}
				}
				const float turnAngle = turn.Length();
				if (turnAngle < 1e-5f) {
					continue;
				}
				Bend b;
				b.axis = turn / turnAngle;
				b.pivot = pivot;
				// a gust bends the limb along most of its length
				b.lc = body ? std::max(reachSum / weightSum, 1.0f) : std::max(pl.length * 0.6f * mesh.frame.scale, 1.0f);
				b.theta = std::min(turnAngle, kMaxBend);
				b.moved = true;
				bends[li] = b;
			}
		}

		// what is drawn follows the targets as a spring (turn vectors): held by a body, closely and smoothly (small
		// steps and noise in where the bodies are never shake the branches); let go, it whips back and swings out
		const bool bendsChanged = moved || settling;
		bool       anyBend = false;
		if (bendsChanged) {
			const float blend = 1.0f - std::exp(-a_dt / kBendEase);
			bool        more = false;
			a_plant.bends.resize(a_plant.targets.size());
			const int   steps = std::clamp(static_cast<int>(std::ceil(a_dt / kSpringStep)), 1, 12);
			const float h = a_dt / static_cast<float>(steps);
			for (std::size_t li = 0; li < a_plant.targets.size(); ++li) {
				auto&       s = a_plant.bends[li];
				const auto& t = a_plant.targets[li];
				auto        v = s.moved ? s.axis * s.theta : RE::NiPoint3{};
				const auto  vt = t.moved ? t.axis * t.theta : RE::NiPoint3{};
				if (t.moved) {
					s.lc = s.moved ? s.lc + (t.lc - s.lc) * blend : t.lc;
					s.pivot = t.pivot;
				}
				float speed = kHeldSpeed;
				float damping = kHeldDamping;
				if (!t.moved) {
					speed = 6.2832f * std::clamp(kFreeHertz * std::sqrt(kFreeLength / std::max(s.lc, 5.0f)), 1.2f, 4.5f);
					damping = kFreeDamping;
				}
				for (int i = 0; i < steps; ++i) {
					s.spin += ((vt - v) * (speed * speed) - s.spin * (2.0f * damping * speed)) * h;
					v += s.spin * h;
				}
				float theta = v.Length();
				if (theta > kMaxBend) {
					v *= kMaxBend / theta;
					theta = kMaxBend;
				}
				const bool still = (v - vt).Length() < 4e-4f && s.spin.Length() < 6e-3f;
				if (still && !t.moved) {
					v = {};
					theta = 0.0f;
					s.spin = {};
				}
				if (theta < 1e-4f) {
					s.moved = false;
					s.theta = 0.0f;
				} else {
					s.axis = v / theta;
					s.theta = theta;
					s.moved = true;
					anyBend = true;
				}
				if (!still || (t.moved && std::abs(s.lc - t.lc) > 0.2f)) {
					more = true;
				}
			}
			a_plant.settling = more;
		} else {
			anyBend = std::ranges::any_of(a_plant.bends, [](const Bend& a_b) { return a_b.moved; });
		}

		for (std::size_t m = 0; m < a_plant.meshes.size(); ++m) {
			auto& mesh = a_plant.meshes[m];
			if (!mesh.own) {
				continue;
			}
			const auto& data = *mesh.data;
			const auto& loc = locals[m];
			const bool  meshFlying = std::ranges::any_of(mesh.slots, [](const Bit& a_b) { return a_b.flying || a_b.shown; });
			const bool  meshSpawning = spawning && mesh.bits && !mesh.bitsFailed;
			const bool  reshape = bendsChanged && (!loc.empty() || anyBend || mesh.tilting || mesh.displaced);
			if (!reshape && !swayed[m] && !meshFlying && !meshSpawning) {
				continue;  // this mesh is already drawn as it should be
			}

			// the plant's bends in this mesh's space
			std::vector<Bend> here;
			if (reshape || meshSpawning) {
				here.reserve(a_plant.bends.size());
				for (const auto& b : a_plant.bends) {
					here.push_back(BendIn(b, mesh));
				}
			}

			// a push of length k at height h bends the stem below over: sin and cos of the angle (length kept)
			auto bend = [](const RE::NiPoint2& a_o, float a_h, RE::NiPoint2& a_dir, float& a_sin, float& a_cos) {
				const float k = std::sqrt(a_o.x * a_o.x + a_o.y * a_o.y);
				if (k < 1e-3f) {
					return false;
				}
				a_dir = a_o / k;
				a_sin = std::min(k / std::max(a_h, 1.0f), kSinMaxBend);
				a_cos = std::sqrt(1.0f - a_sin * a_sin);
				return true;
			};

			// where a piece turning on its own is pushed now: tilt direction * angle
			auto tiltTarget = [&](std::size_t j) {
				const auto&  piece = data.pieces[j];
				RE::NiPoint2 dir;
				float        sn = 0.0f;
				float        cs = 1.0f;
				RE::NiPoint2 tilt{};
				if (bend(push(m, piece.centroid, piece.weight * a_strength), piece.centroid.z - piece.foot, dir, sn, cs)) {
					tilt = dir * std::asin(sn);
				}
				if (const float gust = gusts[m].angle * gustAt(m, piece.centroid.z) * piece.weight; gust > 1e-5f) {
					tilt += gusts[m].dir * gust;  // a gust tilts the piece a little more, toward it
				}
				const float angle = std::sqrt(tilt.x * tilt.x + tilt.y * tilt.y);
				return angle > kMaxBend ? tilt * (kMaxBend / angle) : tilt;
			};

			// ivy on a wall: the open side is where the bodies are (nobody stands inside the wall)
			if (a_plant.wall && !loc.empty()) {
				const auto& n = data.wallNormal;
				const float side = (loc.front().x - data.bound.center.x) * n.x + (loc.front().y - data.bound.center.y) * n.y;
				if (std::abs(side) > 1e-3f) {
					mesh.wallSide = side > 0.0f ? 1.0f : -1.0f;
				}
			}
			const RE::NiPoint2 wallOut = data.wallNormal * (mesh.wallSide != 0.0f ? mesh.wallSide : 1.0f);
			// an ivy leaf brushed: (lift off the wall, swing along it) in radians. Always away from the wall, however
			// the body pushes; the push along the wall (walking past) swings it sideways
			auto wallTarget = [&](std::size_t j) {
				const auto& piece = data.pieces[j];
				const auto  o = push(m, piece.centroid, a_strength);
				const float k = std::sqrt(o.x * o.x + o.y * o.y);
				if (k < 1e-3f) {
					return RE::NiPoint2{};
				}
				const float hang = std::max({ piece.top.z - piece.anchor.z, piece.radius, 8.0f / data.unit });
				const float along = o.x * -wallOut.y + o.y * wallOut.x;
				const float lift = std::asin(std::min(k / hang, kSinWallLift));
				const float swing = std::asin(std::clamp(along * 0.6f / hang, -kSinWallSwing, kSinWallSwing));
				return RE::NiPoint2{ lift, swing };
			};

			// small pieces turn as one: with the branch or stem they grow on, else around the ground point under
			// where they hang
			struct Turn
			{
				RE::NiMatrix3 rotate;
				RE::NiPoint3  pivot;
				bool          moved{ false };
			};
			auto turnOf = [&](std::size_t j) {
				Turn        turn;
				const auto& piece = data.pieces[j];
				if (a_plant.wall) {
					// about its top: lifted off the wall (axis along the wall) and swung along it (axis across the wall)
					if (piece.fixed || j >= mesh.tilt.size()) {
						return turn;
					}
					const auto&        t = mesh.tilt[j];
					const RE::NiPoint3 v = RE::NiPoint3{ wallOut.y, -wallOut.x, 0.0f } * t.x + RE::NiPoint3{ wallOut.x, wallOut.y, 0.0f } * t.y;
					const float        angle = v.Length();
					if (angle < 1e-5f) {
						return turn;
					}
					turn.rotate = AxisAngle(v / angle, angle);
					turn.pivot = piece.top;
					turn.moved = true;
					return turn;
				}
				if (piece.fixed || piece.big) {
					return turn;
				}
				if (const auto f = mesh.follow[j]; f >= 0) {
					if (static_cast<std::size_t>(f) >= here.size() || !here[f].moved) {
						return turn;
					}
					const auto& b = here[f];
					const float angle = b.theta * Smooth(0.0f, 1.0f, piece.centroid.GetDistance(b.pivot) / b.lc);
					if (angle < 1e-5f) {
						return turn;
					}
					turn.rotate = AxisAngle(b.axis, angle);
					turn.pivot = b.pivot;
					turn.moved = true;
					return turn;
				}
				if (j >= mesh.tilt.size()) {
					return turn;
				}
				const auto  tilt = mesh.tilt[j];
				const float angle = std::sqrt(tilt.x * tilt.x + tilt.y * tilt.y);
				if (angle < 1e-5f) {
					return turn;
				}
				const auto dir = tilt / angle;
				float      sn;
				float      cs;
				SinCos(angle, sn, cs);
				// Rodrigues around the axis (-dir.y, dir.x, 0): up tips toward dir
				const float ax = -dir.y;
				const float ay = dir.x;
				const float c1 = 1.0f - cs;
				auto&       r = turn.rotate;
				r.entry[0][0] = cs + ax * ax * c1;
				r.entry[0][1] = ax * ay * c1;
				r.entry[0][2] = ay * sn;
				r.entry[1][0] = ax * ay * c1;
				r.entry[1][1] = cs + ay * ay * c1;
				r.entry[1][2] = -ax * sn;
				r.entry[2][0] = -ay * sn;
				r.entry[2][1] = ax * sn;
				r.entry[2][2] = cs;
				turn.pivot = { piece.anchor.x, piece.anchor.y, data.zmin };
				turn.moved = true;
				return turn;
			};

			// the pieces turning on their own follow their push as springs too: they ease into it and, let go, swing
			// back past upright and settle (never snap)
			if (reshape && (!loc.empty() || mesh.tilting)) {
				mesh.tilt.resize(data.pieces.size());
				mesh.tiltSpin.resize(data.pieces.size());
				const int   steps = std::clamp(static_cast<int>(std::ceil(a_dt / kSpringStep)), 1, 12);
				const float h = a_dt / static_cast<float>(steps);
				const float freeSpeed = 6.2832f * kPieceFreeHertz;
				bool        tilting = false;
				for (std::size_t j = 0; j < data.pieces.size(); ++j) {
					const auto& piece = data.pieces[j];
					if (piece.fixed || (!a_plant.wall && (piece.big || mesh.follow[j] >= 0))) {
						continue;
					}
					auto&      v = mesh.tilt[j];
					auto&      w = mesh.tiltSpin[j];
					const auto target = loc.empty() ? RE::NiPoint2{} : a_plant.wall ? wallTarget(j) : tiltTarget(j);
					const bool held = target.x * target.x + target.y * target.y > 1e-8f;
					if (!held && v.x == 0.0f && v.y == 0.0f && w.x == 0.0f && w.y == 0.0f) {
						continue;  // upright and still
					}
					const float speed = held ? kPieceHeldSpeed : freeSpeed;
					const float damping = held ? kHeldDamping : kPieceFreeDamping;
					for (int i = 0; i < steps; ++i) {
						w += ((target - v) * (speed * speed) - w * (2.0f * damping * speed)) * h;
						v += w * h;
					}
					const float dx = v.x - target.x;
					const float dy = v.y - target.y;
					if (!held && dx * dx + dy * dy < 1.6e-7f && w.x * w.x + w.y * w.y < 3.6e-5f) {
						v = {};
						w = {};
					} else {
						tilting = true;
					}
				}
				mesh.tilting = tilting;
			}

			if (reshape) {
				if (loc.empty() && !anyBend && !mesh.tilting) {
					mesh.shape = data.pos;
					mesh.bentNow = false;
				} else if (data.blades) {
					// grass: every card bends over from its own bottom edge, which stays on the ground
					for (std::size_t j = 0; j < data.pieces.size(); ++j) {
						const auto& piece = data.pieces[j];
						const auto  t = j < mesh.tilt.size() ? mesh.tilt[j] : RE::NiPoint2{};
						const float angle = std::sqrt(t.x * t.x + t.y * t.y);
						if (angle < 1e-5f) {
							for (const auto v : piece.verts) {
								mesh.shape[v] = data.pos[v];
							}
							continue;
						}
						float sn;
						float cs;
						SinCos(angle, sn, cs);
						const auto over = t * (sn / angle);
						for (const auto v : piece.verts) {
							const auto& p = data.pos[v];
							const float h = p.z - piece.foot;
							mesh.shape[v] = { p.x + over.x * h, p.y + over.y * h, piece.foot + cs * h };
						}
					}
					mesh.bentNow = true;
				} else {
					static std::vector<Turn> turns;  // kept between frames: no allocation per mesh per frame
					turns.assign(data.pieces.size(), Turn{});
					for (std::size_t j = 0; j < data.pieces.size(); ++j) {
						turns[j] = turnOf(j);
					}
					for (std::uint32_t i = 0; i < data.count; ++i) {
						const auto& p = data.pos[i];
						const auto  j = data.piece[i];
						const auto& piece = data.pieces[j];
						auto&       out = mesh.shape[i];
						out = p;
						if (a_plant.wall) {
							if (turns[j].moved) {
								out = turns[j].pivot + turns[j].rotate * (p - turns[j].pivot);
							}
							continue;  // ivy leaves only turn as one
						}
						// a limb vertex: of the branch the big piece grows on, else of its own limb
						std::int32_t limb = -1;
						if (piece.big && mesh.follow[j] >= 0) {
							limb = mesh.follow[j];
						} else if (data.limbOf[i] != kNone && mesh.follow[j] < 0) {
							limb = static_cast<std::int32_t>(mesh.limbBase + data.limbOf[i]);
						}
						if (limb >= 0) {
							if (static_cast<std::size_t>(limb) < here.size() && here[limb].moved) {
								out = BendPoint(here[limb], p);
							}
						} else if (!piece.big && turns[j].moved) {
							out = turns[j].pivot + turns[j].rotate * (p - turns[j].pivot);
						}
					}
					mesh.bentNow = false;
					for (std::uint32_t i = 0; i < data.count && !mesh.bentNow; ++i) {
						mesh.bentNow = (mesh.shape[i] - data.pos[i]).SqrLength() > 1e-6f;
					}
				}
				mesh.displaced = !loc.empty() || anyBend || mesh.tilting;
				if (mesh.tilting) {
					a_plant.settling = true;  // pieces still swinging back: keep drawing
				}
			}
			// a new buffer only when the change shows: the last fractions of a swing (under about a millimetre) would
			// only make TAA shimmer (no motion vectors for our vertices); the exact rest shape is always drawn
			bool show = reshape || swayed[m];
			if (show && !swayed[m] && !meshFlying && !meshSpawning) {
				const bool atRest = loc.empty() && !anyBend && !mesh.tilting;
				if (!atRest && mesh.drawnShape.size() == mesh.shape.size()) {
					const float least = kMinStep * mesh.invScale;
					bool        shows = false;
					for (std::size_t i = 0; i < mesh.shape.size() && !shows; ++i) {
						shows = (mesh.shape[i] - mesh.drawnShape[i]).SqrLength() > least * least;
					}
					show = shows;
				}
			}
			draws[m] = show ? 1 : 0;

			if (!mesh.bits || mesh.bitsFailed || (!meshFlying && !meshSpawning)) {
				continue;
			}
			const auto    w = Frame(MeshWorld(mesh), data);
			RE::NiMatrix3 wInv;
			const bool    invertible = Invert(w.rotate, wInv) && w.scale > 1e-4f;
			const auto    restRotate = mesh.toModel.Transpose();  // model -> world without our lean
			float         bitsRadius2 = 0.0f;
			auto          write = [&](std::uint16_t a_vertex, const RE::NiPoint3& a_p) {
                bitsRadius2 = std::max(bitsRadius2, (a_p - data.bound.center).SqrLength());
                WritePosition(mesh.bitsBytes.data() + static_cast<std::size_t>(a_vertex) * data.stride, data, a_p);
			};

			// knock copies of pieces off: walking through the plant, more the faster
			for (const auto& c : a_contacts) {
				const float speed = std::sqrt(c.vel.x * c.vel.x + c.vel.y * c.vel.y);
				if (!meshSpawning || !invertible) {
					continue;
				}
				const float meshShare = 1.0f / static_cast<float>(std::max<std::ptrdiff_t>(bitMeshes, 1));
				if (c.gust) {
					// a gust shakes a few loose at once, anywhere on the plant
					if (c.burst <= 0.0f) {
						continue;
					}
					mesh.spawn += c.burst * a_bits.amount * meshShare;
				} else if (c.burst > 0.0f) {
					// a spell flying through or bursting: a handful at once, near it
					mesh.spawn += c.burst * a_bits.amount * meshShare;
				} else {
					if (c.amount <= 0.3f || speed < 40.0f) {
						continue;
					}
					mesh.spawn += a_dt * 2.2f * a_bits.amount * std::min(speed / 180.0f, 1.6f) * meshShare;
				}
				const auto  feet = mesh.toModel * (c.feet - mesh.origin) * mesh.invScale;
				const float reach = c.gust ? 1e7f : (c.radius * 2.0f * a_width + c.half) * mesh.invScale;
				const float top = feet.z + c.height * mesh.invScale;
				while (mesh.spawn >= 1.0f) {
					mesh.spawn -= 1.0f;
					const auto slot = std::ranges::find_if(mesh.slots, [](const Bit& a_b) { return !a_b.flying && !a_b.shown; });
					if (slot == mesh.slots.end()) {
						mesh.spawn = 0.0f;
						break;
					}
					// a piece near the body that isn't flying already: a few random tries
					std::uint32_t pick = UINT32_MAX;
					for (int tries = 0; tries < 16 && pick == UINT32_MAX; ++tries) {
						const auto  ci = std::uniform_int_distribution<std::uint32_t>(0, static_cast<std::uint32_t>(data.chips.size() - 1))(rng);
						const auto& centroid = data.pieces[data.chips[ci].piece].centroid;
						const float dx = centroid.x - feet.x;
						const float dy = centroid.y - feet.y;
						if (dx * dx + dy * dy < reach * reach && centroid.z > feet.z - 10.0f && centroid.z < top &&
							std::ranges::none_of(mesh.slots, [&](const Bit& a_b) { return (a_b.flying || a_b.shown) && a_b.chip == ci; })) {
							pick = ci;
						}
					}
					if (pick == UINT32_MAX) {
						continue;
					}
					if (!mesh.bitsLayer.node && !MakeBitsLayer(mesh, a_plant.root.get())) {
						mesh.bitsFailed = true;
						logs::debug("branches: no falling bits from '{}' (couldn't copy the mesh)", mesh.geometry->name.c_str());
						break;
					}
					const auto& chip = data.chips[pick];
					const auto& piece = data.pieces[chip.piece];
					const auto  turn = turnOf(chip.piece);
					const auto  bent = turn.moved ? turn.pivot + turn.rotate * (piece.centroid - turn.pivot) : piece.centroid;
					const auto  centerModel = Skin(mesh, chip.verts.front(), bent);

					auto& bit = *slot;
					bit = {};
					bit.flying = true;
					bit.chip = pick;
					bit.pos = w.translate + w.rotate * (centerModel * w.scale);
					bit.rot = turn.moved ? restRotate * turn.rotate : restRotate;
					bit.scale = w.scale;
					bit.size = a_bits.size;
					bit.life = a_bits.life * Random(0.75f, 1.25f);
					bit.phase = Random(0.0f, 6.283f);
					bit.ground = std::min(c.feet.z, (w.translate + w.rotate * (RE::NiPoint3{ 0.0f, 0.0f, data.zmin } * w.scale)).z) + 1.5f;
					if (c.gust) {
						// shaken loose: drops off with a little drift along the gust
						bit.ground = (w.translate + w.rotate * (RE::NiPoint3{ 0.0f, 0.0f, data.zmin } * w.scale)).z + 1.5f;
						bit.vel = { c.vel.x * Random(0.5f, 1.0f) + Random(-12.0f, 12.0f), c.vel.y * Random(0.5f, 1.0f) + Random(-12.0f, 12.0f),
							Random(-10.0f, 30.0f) };
					} else {
						RE::NiPoint2 out{ bit.pos.x - c.feet.x, bit.pos.y - c.feet.y };
						const float  outLen = std::sqrt(out.x * out.x + out.y * out.y);
						out = outLen > 1.0f ? out / outLen : RE::NiPoint2{ c.vel.x / speed, c.vel.y / speed };
						const float kick = Random(30.0f, 80.0f);
						bit.vel = { out.x * kick + c.vel.x * 0.35f, out.y * kick + c.vel.y * 0.35f, Random(40.0f, 110.0f) };
					}
					bit.spinAxis = { Random(-1.0f, 1.0f), Random(-1.0f, 1.0f), Random(-1.0f, 1.0f) };
					if (bit.spinAxis.Unitize() < 1e-3f) {
						bit.spinAxis = { 0.0f, 0.0f, 1.0f };
					}
					bit.spin = Random(3.0f, 9.0f) * (Random(0.0f, 1.0f) < 0.5f ? -1.0f : 1.0f);
					if (++spawned <= 20) {
						logs::debug("bits: a copy of a piece of '{}' knocked off ({} vertices)", mesh.geometry->name.c_str(), chip.verts.size());
					}
				}
			}
			if (!mesh.bitsLayer.node) {
				continue;
			}
			// the bits layer's own space (the same as the copy's, unless the game skins the copy)
			const auto    lw = Frame(mesh.bitsLayer.node->world, data);
			RE::NiMatrix3 lwInv;
			const bool    layerInvertible = Invert(lw.rotate, lwInv) && lw.scale > 1e-4f;
			const auto    toLayer = [&](const RE::NiPoint3& a_world) { return lwInv * (a_world - lw.translate) / lw.scale; };

			// fly, flutter on the wind, land, shrink away
			for (auto& bit : mesh.slots) {
				if (!bit.flying && !bit.shown) {
					continue;
				}
				const auto& chip = data.chips[bit.chip];
				const auto& centroid = data.pieces[chip.piece].centroid;
				if (bit.flying) {
					bit.age += a_dt;
					if (bit.age >= bit.life || !layerInvertible) {
						bit.flying = false;
					}
				}
				if (!bit.flying) {
					for (const auto v : chip.verts) {
						write(v, data.bound.center);  // folded away: no area, nothing drawn
					}
					bit.shown = false;
					continue;
				}
				if (!bit.landed) {
					const RE::NiPoint2 flutter{ std::sin(bit.age * 3.1f + bit.phase) * 25.0f, std::cos(bit.age * 2.3f + bit.phase * 1.7f) * 25.0f };
					const float        follow = std::min(1.8f * a_dt, 1.0f);
					bit.vel.x += (wind.x + flutter.x - bit.vel.x) * follow;
					bit.vel.y += (wind.y + flutter.y - bit.vel.y) * follow;
					bit.vel.z += (-260.0f - 5.8f * bit.vel.z + std::sin(bit.age * 4.0f + bit.phase) * 40.0f) * a_dt;  // ~45/s falling
					bit.pos += bit.vel * a_dt;
					bit.rot = AxisAngle(bit.spinAxis, bit.spin * a_dt) * bit.rot;
					if (bit.pos.z <= bit.ground && bit.vel.z < 0.0f) {
						bit.pos.z = bit.ground;
						bit.landed = true;
					}
				}
				const float grow = 1.0f + (bit.size - 1.0f) * Smooth(0.0f, 0.3f, bit.age);
				const float shrink = 1.0f - Smooth(bit.life * 0.65f, bit.life, bit.age);
				const float k = bit.scale * grow * shrink;
				for (const auto v : chip.verts) {
					write(v, toLayer(bit.pos + bit.rot * ((data.pos[v] - centroid) * k)));
				}
				bit.shown = true;
			}
			if (UploadTo(mesh.bitsLayer.tri, mesh.bitsLayer.desc, mesh.bitsBytes)) {
				// every bit in the air is written each frame, so the bound holds them all
				Bound(mesh.bitsLayer.node.get(), data.RawBound(), std::sqrt(bitsRadius2));
			}
		}

		// copies skinned by us are shown only while a branch of the plant is bent (all of them together: they
		// follow the same bones); at rest the game's own meshes take their place
		const bool bent = std::ranges::any_of(a_plant.meshes, [](const Mesh& a_m) { return a_m.own && a_m.bentNow; });
		for (std::size_t m = 0; m < a_plant.meshes.size(); ++m) {
			auto& mesh = a_plant.meshes[m];
			if (!mesh.own) {
				continue;
			}
			const bool ours = mesh.hidden && !mesh.gpu;
			if (ours && !bent) {
				ShowCopy(mesh, false);
				mesh.drawnShape.clear();
				continue;
			}
			if (ours && !mesh.copyShown) {
				draws[m] = 1;  // in the pose the game's mesh has now, then swapped in
			}
			if (draws[m]) {
				Draw(mesh);
				mesh.drawnShape = mesh.shape;
			}
			if (ours) {
				ShowCopy(mesh, true);
			}
		}
	}

	bool Busy(const Plant& a_plant)
	{
		// branches still swinging back after the bodies let go keep the copy too
		return a_plant.settling || std::ranges::any_of(a_plant.meshes, [](const Mesh& a_m) {
			return std::ranges::any_of(a_m.slots, [](const Bit& a_b) { return a_b.flying || a_b.shown; });
		});
	}

	bool BranchPoint(const Plant& a_plant, const Contact& a_c, float a_width, RE::NiPoint3& a_out)
	{
		std::vector<const Mesh*> meshes;
		for (const bool bark : { false, true }) {
			for (const auto& m : a_plant.meshes) {
				if (m.own && m.data && m.geometry && m.data->woody == bark && m.shape.size() == m.data->count && m.data->count > 0) {
					meshes.push_back(&m);
				}
			}
			if (!meshes.empty()) {
				break;  // leaves and needles first, bark only on a plant made of bark
			}
		}
		if (meshes.empty()) {
			return false;
		}
		for (int tries = 0; tries < 24; ++tries) {
			const auto& mesh = *meshes[std::uniform_int_distribution<std::size_t>(0, meshes.size() - 1)(rng)];
			const auto  v = std::uniform_int_distribution<std::uint32_t>(0, mesh.data->count - 1)(rng);
			const auto& p = mesh.shape[v];
			const auto  feet = mesh.toModel * (a_c.feet - mesh.origin) * mesh.invScale;
			auto        axis = mesh.toModel * RE::NiPoint3{ a_c.axis.x, a_c.axis.y, 0.0f };
			const float axisLength = std::sqrt(axis.x * axis.x + axis.y * axis.y);
			axis = axisLength > 1e-4f ? axis / axisLength : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
			const float r = a_c.radius * mesh.invScale;
			const float reach = std::max(r * 2.4f * a_width, r / 0.6f);
			const float half = a_c.half * mesh.invScale;
			float       dx = p.x - feet.x;
			float       dy = p.y - feet.y;
			const float along = std::clamp(dx * axis.x + dy * axis.y, -half, half);
			dx -= axis.x * along;
			dy -= axis.y * along;
			if (dx * dx + dy * dy > reach * reach || p.z < feet.z + 15.0f * mesh.invScale || p.z > feet.z + (a_c.height + 20.0f) * mesh.invScale) {
				continue;
			}
			const auto  at = Skin(mesh, v, p);
			const auto  w = Frame(MeshWorld(mesh), *mesh.data);
			a_out = w.translate + w.rotate * (at * w.scale);
			return true;
		}
		return false;
	}

	bool Touches(const Plant& a_plant, const Contact& a_c, RE::NiPoint3& a_out)
	{
		std::size_t total = 0;
		for (const auto& m : a_plant.meshes) {
			if (m.own && m.active && m.data && m.geometry && m.shape.size() == m.data->count) {
				total += m.data->count;
			}
		}
		if (total == 0) {
			return false;
		}
		// a few thousand vertices are enough to tell (every n-th one, from a random start)
		const auto stride = static_cast<std::uint32_t>(std::max<std::size_t>(1, total / 3000));
		const auto start = std::uniform_int_distribution<std::uint32_t>(0, stride - 1)(rng);
		for (const auto& m : a_plant.meshes) {
			if (!m.own || !m.active || !m.data || !m.geometry || m.shape.size() != m.data->count) {
				continue;
			}
			const auto  feet = m.toModel * (a_c.feet - m.origin) * m.invScale;
			auto        axis = m.toModel * RE::NiPoint3{ a_c.axis.x, a_c.axis.y, 0.0f };
			const float axisLength = std::sqrt(axis.x * axis.x + axis.y * axis.y);
			axis = axisLength > 1e-4f ? axis / axisLength : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
			const float reach = a_c.radius * m.invScale;  // the body itself, not the parted area around it
			const float half = a_c.half * m.invScale;
			const float low = feet.z + 15.0f * m.invScale;
			const float high = feet.z + a_c.height * 0.95f * m.invScale;
			// the unbent shape: foliage where the body is (once pushed aside, the bent leaves are around it, not in it)
			const auto& rest = m.data->pos;
			for (std::uint32_t v = start; v < m.data->count && v < rest.size(); v += stride) {
				const auto& p = rest[v];
				if (p.z < low || p.z > high || m.data->pieces[m.data->piece[v]].fixed) {
					continue;  // (a trunk isn't foliage: leaning on it doesn't rustle)
				}
				float       dx = p.x - feet.x;
				float       dy = p.y - feet.y;
				const float along = std::clamp(dx * axis.x + dy * axis.y, -half, half);
				dx -= axis.x * along;
				dy -= axis.y * along;
				if (dx * dx + dy * dy <= reach * reach) {
					const auto  at = Skin(m, v, m.shape[v]);
					const auto  w = Frame(MeshWorld(m), *m.data);
					a_out = w.translate + w.rotate * (at * w.scale);
					return true;
				}
			}
		}
		return false;
	}

	Around FoliageAround(const Plant& a_plant, const Contact& a_c, const AroundLevels& a_levels)
	{
		Around      out;
		std::size_t total = 0;
		for (const auto& m : a_plant.meshes) {
			if (m.own && m.active && m.data && m.geometry && m.shape.size() == m.data->count) {
				total += m.data->count;
			}
		}
		if (total == 0) {
			return out;
		}
		// a few thousand vertices are enough; a handful of leaves must be there, not one stray twig
		const auto stride = static_cast<std::uint32_t>(std::max<std::size_t>(1, total / 3000));
		out.need = static_cast<int>(std::clamp<std::size_t>(total / stride / 400, 2, 6));
		for (const auto& m : a_plant.meshes) {
			if (!m.own || !m.active || !m.data || !m.geometry || m.shape.size() != m.data->count) {
				continue;
			}
			const auto  feet = m.toModel * (a_c.feet - m.origin) * m.invScale;
			auto        axis = m.toModel * RE::NiPoint3{ a_c.axis.x, a_c.axis.y, 0.0f };
			const float axisLength = std::sqrt(axis.x * axis.x + axis.y * axis.y);
			axis = axisLength > 1e-4f ? axis / axisLength : RE::NiPoint3{ 0.0f, 1.0f, 0.0f };
			const float reach = a_c.radius * m.invScale;
			const float half = a_c.half * m.invScale;
			const float floor = feet.z + a_levels.floor * m.invScale;
			const float hips = feet.z + a_levels.hips * m.invScale;
			const float face = feet.z + a_levels.face * m.invScale;
			const float head = feet.z + a_levels.head * m.invScale;
			const auto& rest = m.data->pos;
			for (std::uint32_t v = 0; v < m.data->count && v < rest.size(); v += stride) {
				const auto& p = rest[v];
				if (p.z < floor || p.z > head || m.data->pieces[m.data->piece[v]].fixed) {
					continue;  // a trunk isn't foliage
				}
				float       dx = p.x - feet.x;
				float       dy = p.y - feet.y;
				const float along = std::clamp(dx * axis.x + dy * axis.y, -half, half);
				dx -= axis.x * along;
				dy -= axis.y * along;
				if (dx * dx + dy * dy <= reach * reach) {
					++out.all;
					out.hips += p.z >= hips ? 1 : 0;
					out.face += p.z >= face ? 1 : 0;
				}
			}
		}
		return out;
	}

	void Tick()
	{
		++frame;
		DrainLinks();
		if (frame % 120 == 0) {
			// meadows nobody asked for in a while: their cell is gone or far away
			std::erase_if(fields, [](const auto& a_e) { return a_e.second->cuts == 0 && frame - a_e.second->lastUse > 900; });
		}
		for (auto it = retired.begin(); it != retired.end();) {
			if (--it->frames <= 0) {
				Free(*it);
				it = retired.erase(it);
			} else {
				++it;
			}
		}
		// models split in the background for plants that went away before they were ready: dropped after ~10 s
		if (frame % 300 == 0) {
			std::erase_if(pendingData, [](const auto& a_e) { return a_e.second->done.load(std::memory_order_acquire) && frame - a_e.second->posted > 600; });
		}
		if (cache.size() > kCacheKeep && frame % 300 == 0) {
			// forget the models nobody used for the longest, keep the ones plants still use
			std::vector<std::pair<std::uint64_t, const std::uint8_t*>> idle;
			for (const auto& [key, entry] : cache) {
				if (entry.data.use_count() == 1) {
					idle.emplace_back(entry.lastUse, key);
				}
			}
			std::ranges::sort(idle);
			for (std::size_t i = 0; i < idle.size() && cache.size() > kCacheKeep; ++i) {
				cache.erase(idle[i].second);
			}
		}
	}

	bool Waiting() { return attachWaiting; }
	int  Attached() { return attached.load(); }
	bool CpuCopiesMissing() { return cpuMissing.load(); }

	bool ModelBox(RE::NiAVObject* a_root, RE::NiPoint3& a_min, RE::NiPoint3& a_max)
	{
		if (!a_root) {
			return false;
		}
		RE::NiPoint3 lo{ FLT_MAX, FLT_MAX, FLT_MAX };
		RE::NiPoint3 hi{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
		auto add = [&](const RE::NiPoint3& a_p) {
			lo = { std::min(lo.x, a_p.x), std::min(lo.y, a_p.y), std::min(lo.z, a_p.z) };
			hi = { std::max(hi.x, a_p.x), std::max(hi.y, a_p.y), std::max(hi.z, a_p.z) };
		};
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			RE::NiTransform local;
			if (a_geometry->GetFlags().any(RE::NiAVObject::Flag::kHidden) || FarLevel(a_geometry, a_root) || !UnderRoot(a_geometry, a_root, local)) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			// the real vertices where the layout is understood (plain triangle shapes)
			if (a_geometry->GetType() == RE::BSGeometry::Type::kTriShape) {
				auto&       runtime = a_geometry->GetGeometryRuntimeData();
				auto* const tri = runtime.rendererData;
				const auto  count = static_cast<RE::BSTriShape*>(a_geometry)->GetTrishapeRuntimeData().vertexCount;
				if (!runtime.skinInstance && tri && tri->rawVertexData && tri->vertexBuffer && !tri->vertexDesc.HasFlag(Vertex::VF_SKINNED) && count > 0 &&
					count <= kMaxVertices) {
					D3D11_BUFFER_DESC desc{};
					D3D(tri->vertexBuffer)->GetDesc(&desc);
					// the same index list Attach offers: the decoded mesh is cached and shared with the parting
					std::vector<std::vector<std::uint16_t>> indices;
					if (tri->indexBuffer && tri->rawIndexData) {
						D3D11_BUFFER_DESC indexDesc{};
						D3D(tri->indexBuffer)->GetDesc(&indexDesc);
						const std::uint32_t indexCount =
							std::min<std::uint32_t>(static_cast<RE::BSTriShape*>(a_geometry)->GetTrishapeRuntimeData().triangleCount * 3u, indexDesc.ByteWidth / 2u);
						if (indexCount >= 3) {
							indices.emplace_back(tri->rawIndexData, tri->rawIndexData + indexCount);
							if (std::ranges::any_of(indices[0], [&](std::uint16_t a_i) { return a_i >= count; })) {
								indices.clear();
							}
						}
					}
					if (const auto data = DataOf(a_geometry, tri->rawVertexData, tri->vertexDesc, count, desc.ByteWidth, indices, &a_geometry->GetModelData().modelBound,
							Woody(a_geometry), &local.rotate)) {
						const auto placed = Frame(local, *data);
						for (const auto& p : data->pos) {
							add(placed.translate + placed.rotate * (p * placed.scale));
						}
						return RE::BSVisit::BSVisitControl::kContinue;
					}
				}
			}
			// else its bounding sphere
			const auto& bound = a_geometry->GetModelData().modelBound;
			if (bound.radius > 0.0f) {
				const auto  c = local.translate + local.rotate * (bound.center * local.scale);
				const float r = bound.radius * local.scale;
				add(c - RE::NiPoint3{ r, r, r });
				add(c + RE::NiPoint3{ r, r, r });
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		if (lo.x > hi.x) {
			return false;
		}
		a_min = lo;
		a_max = hi;
		return true;
	}
}

namespace Branches
{
	namespace
	{
		// terrain textures: rocks, cliffs, mountains, dirt, mud, riverbeds, landscape blends (streams, trims)
		bool RockTexture(std::string_view a_path)
		{
			std::string file(a_path);
			std::ranges::transform(file, file.begin(), [](unsigned char c) { return static_cast<char>(c == '/' ? '\\' : std::tolower(c)); });
			constexpr std::array<std::string_view, 18> kWords{ "rock", "cliff", "boulder", "stone", "mountains\\", "mountainslab", "dirt", "rivermud", "\\mud",
				"gravel", "pebble", "riverbed", "blend\\", "terrain", "rubble", "dungeons\\", "architecture\\", "ruin" };
			return std::ranges::any_of(kWords, [&](std::string_view a_word) { return file.find(a_word) != std::string::npos; });
		}

		// models left alone wherever they're used, found by their textures so copies under other mesh paths count too
		bool SkippedTexture(std::string_view a_path)
		{
			std::string file(a_path);
			std::ranges::transform(file, file.begin(), [](unsigned char c) { return static_cast<char>(c == '/' ? '\\' : std::tolower(c)); });
			return file.find("witcher_plants_srt\\hedge\\") != std::string::npos;  // Witcherun's (Elrian's) hedges
		}

		// a mesh named like a part of a building (Riverside Treehouse: 'wallR', 'floor', 'frame'; its tree holds
		// 'WRIntCastleFreePillar02' pillars)
		bool BuiltPart(std::string_view a_name)
		{
			std::string name(a_name);
			std::ranges::transform(name, name.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			constexpr std::array<std::string_view, 16> kWords{ "wall", "floor", "roof", "shingle", "pillar", "column", "plank", "board", "railing",
				"balcon", "stair", "ladder", "door", "window", "frame", "beam" };
			return std::ranges::any_of(kWords, [&](std::string_view a_word) { return name.find(a_word) != std::string::npos; });
		}

		// a texture file of sawn wood or roofing (Riverside Treehouse's woodboards.dds); ground textures ("forestfloor")
		// and folders don't count
		bool BuiltTexture(std::string_view a_path)
		{
			std::string file(a_path.substr(a_path.find_last_of("\\/") == std::string_view::npos ? 0 : a_path.find_last_of("\\/") + 1));
			std::ranges::transform(file, file.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			constexpr std::array<std::string_view, 6> kWords{ "plank", "woodboard", "shingle", "pillar", "column", "railing" };
			return std::ranges::any_of(kWords, [&](std::string_view a_word) { return file.find(a_word) != std::string::npos; });
		}

		bool RttiIs(const RE::NiAVObject* a_object, std::string_view a_name)
		{
			const auto* rtti = a_object ? a_object->GetRTTI() : nullptr;
			return rtti && rtti->GetName() && std::string_view(rtti->GetName()) == a_name;
		}
	}

	Look LookOf(RE::NiAVObject* a_root)
	{
		Look look;
		if (!a_root) {
			return look;
		}
		// the game's own foliage nodes: bushes and plants sit under a BSLeafAnimNode, trees under a BSTreeNode
		look.sways = RttiIs(a_root, "BSLeafAnimNode") || RttiIs(a_root, "BSTreeNode");
		if (auto* const asNode = a_root->AsNode()) {
			for (auto& child : asNode->GetChildren()) {
				if (child && (RttiIs(child.get(), "BSLeafAnimNode") || RttiIs(child.get(), "BSTreeNode"))) {
					look.sways = true;
				}
			}
		}
		double total = 0.0;
		double rock = 0.0;
		RE::BSVisit::TraverseScenegraphGeometries(a_root, [&](RE::BSGeometry* a_geometry) {
			auto&       runtime = a_geometry->GetGeometryRuntimeData();
			auto* const property = runtime.shaderProperty.get();
			if (!property) {
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			if (netimmerse_cast<RE::BSWaterShaderProperty*>(property)) {
				look.water = true;
				return RE::BSVisit::BSVisitControl::kContinue;
			}
			const bool windShader = property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim);
			look.sways = look.sways || windShader;
			// leaves, needles and grass blades are cut out of their texture (alpha tested); cloth, ropes and solid
			// props that borrow the wind shader usually aren't
			if (auto* const alpha = runtime.alphaProperty.get(); alpha && alpha->GetAlphaTesting() && (windShader || look.sways)) {
				look.leafCards = true;
			}
			double count = 0.0;
			if (a_geometry->GetType() == RE::BSGeometry::Type::kTriShape) {
				count = static_cast<RE::BSTriShape*>(a_geometry)->GetTrishapeRuntimeData().vertexCount;
			}
			if (count <= 0.0) {
				auto* const skin = runtime.skinInstance.get();
				auto* const partition = skin ? skin->skinPartition.get() : nullptr;
				count = partition && partition->vertexCount > 0 ? partition->vertexCount : 300.0;
			}
			total += count;
			auto* const lighting = netimmerse_cast<RE::BSLightingShaderProperty*>(property);
			auto* const material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
			const char* path = material && material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
			if (path && RockTexture(path)) {
				rock += count;
			}
			if (path && SkippedTexture(path)) {
				look.skipped = true;
			}
			// solid parts only: leaves and blades (cut out, swaying) are foliage whatever their mesh is called
			const bool cutOut = runtime.alphaProperty && runtime.alphaProperty->GetAlphaTesting();
			if (!windShader && !cutOut && (BuiltPart(a_geometry->name.c_str()) || (path && BuiltTexture(path)))) {
				look.built = true;
			}
			if (path) {
				std::string lower(path);
				std::ranges::transform(lower, lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				if (lower.find("leaf") != std::string::npos || lower.find("leaves") != std::string::npos || lower.find("foliage") != std::string::npos) {
					look.leaves = true;
				}
			}
			return RE::BSVisit::BSVisitControl::kContinue;
		});
		look.rockShare = total > 0.0 ? static_cast<float>(rock / total) : 0.0f;
		return look;
	}

	bool Ground(RE::BSGeometry* a_geometry)
	{
		if (!a_geometry) {
			return false;
		}
		auto&       runtime = a_geometry->GetGeometryRuntimeData();
		auto* const property = runtime.shaderProperty.get();
		if (!property || runtime.skinInstance) {
			return false;
		}
		// leaves, moss cards and vines cut out of their texture, or swinging in the wind, are foliage whatever the
		// texture folder says (some ivy lives in architecture\)
		if (property->flags.any(RE::BSShaderProperty::EShaderPropertyFlag::kTreeAnim)) {
			return false;
		}
		if (auto* const alpha = runtime.alphaProperty.get(); alpha && alpha->GetAlphaTesting()) {
			return false;
		}
		auto* const lighting = netimmerse_cast<RE::BSLightingShaderProperty*>(property);
		auto* const material = lighting ? static_cast<RE::BSLightingShaderMaterialBase*>(lighting->material) : nullptr;
		const char* path = material && material->textureSet ? material->textureSet->GetTexturePath(RE::BSTextureSet::Texture::kDiffuse) : nullptr;
		return path && RockTexture(path);
	}
}
