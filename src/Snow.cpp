#include "Snow.h"

namespace Snow
{
	namespace
	{
		constexpr auto        kModel = "ResponsiveFoliage\\Snow.nif";  // SnowFlake0-3
		constexpr std::size_t kCapacity = 160;
		constexpr float       kMaxAir = 6.0f;     // seconds in the air at most
		constexpr float       kAppear = 0.15f;    // seconds to grow in
		constexpr float       kMelt = 0.4f;       // seconds to shrink away
		constexpr float       kMaxSpin = 14.0f;   // rad/s

		// the powder a branch sheds (Responsive Grounds' branch powder): drag across the face and along it, gravity,
		// how hard the air turns the face, random tumbling, spin damping. Falls at ~85 units/s.
		constexpr float kDragFace = 3.5f;
		constexpr float kDragEdge = 1.5f;
		constexpr float kGravity = 300.0f;
		constexpr float kTurn = 0.03f;
		constexpr float kTumble = 0.06f;
		constexpr float kSpinDamping = 1.2f;

		struct Quat
		{
			float w{ 1.0f }, x{ 0.0f }, y{ 0.0f }, z{ 0.0f };
		};

		Quat Mul(const Quat& a, const Quat& b)
		{
			return { a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z, a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
				a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x, a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w };
		}

		Quat Normalized(const Quat& q)
		{
			const float len = std::sqrt(q.w * q.w + q.x * q.x + q.y * q.y + q.z * q.z);
			return len > 1e-6f ? Quat{ q.w / len, q.x / len, q.y / len, q.z / len } : Quat{};
		}

		Quat AxisAngle(const RE::NiPoint3& a_axis, float a_angle)
		{
			const float s = std::sin(a_angle * 0.5f);
			return { std::cos(a_angle * 0.5f), a_axis.x * s, a_axis.y * s, a_axis.z * s };
		}

		RE::NiMatrix3 ToMatrix(const Quat& q)
		{
			RE::NiMatrix3 m;
			const float   xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
			const float   xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
			const float   wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
			m.entry[0][0] = 1 - 2 * (yy + zz);
			m.entry[0][1] = 2 * (xy - wz);
			m.entry[0][2] = 2 * (xz + wy);
			m.entry[1][0] = 2 * (xy + wz);
			m.entry[1][1] = 1 - 2 * (xx + zz);
			m.entry[1][2] = 2 * (yz - wx);
			m.entry[2][0] = 2 * (xz - wy);
			m.entry[2][1] = 2 * (yz + wx);
			m.entry[2][2] = 1 - 2 * (xx + yy);
			return m;
		}

		std::minstd_rand rng{ 0x5A0F };

		float Random(float a_min, float a_max)
		{
			return std::uniform_real_distribution<float>(a_min, a_max)(rng);
		}

		RE::NiPoint3 RandomUnit()
		{
			for (int i = 0; i < 8; ++i) {
				RE::NiPoint3 v{ Random(-1.0f, 1.0f), Random(-1.0f, 1.0f), Random(-1.0f, 1.0f) };
				if (const float l = v.Length(); l > 0.1f && l <= 1.0f) {
					return v / l;
				}
			}
			return { 0.0f, 0.0f, 1.0f };
		}

		float Smooth(float a_edge0, float a_edge1, float a_x)
		{
			const float t = std::clamp((a_x - a_edge0) / (a_edge1 - a_edge0), 0.0f, 1.0f);
			return t * t * (3.0f - 2.0f * t);
		}

		enum class Phase : std::uint8_t
		{
			kFree,
			kAir,
			kMelt
		};

		struct Flake
		{
			RE::NiPointer<RE::NiAVObject> node;
			Phase                         phase{ Phase::kFree };
			RE::NiPoint3                  pos;
			RE::NiPoint3                  vel;
			RE::NiPoint3                  spin;
			Quat                          rot;
			float                         size{ 1.0f };
			float                         ground{ 0.0f };
			float                         timer{ 0.0f };
			float                         rest{ 0.5f };  // seconds lying on the ground before melting
		};

		std::vector<RE::NiPointer<RE::NiAVObject>> templates;
		RE::NiPointer<RE::NiNode>                  model;  // kept, so the templates keep their parent
		RE::NiPointer<RE::NiNode>                  container;
		std::vector<Flake>                         flakes;
		int                                        active{ 0 };
		RE::NiPoint3                               wind;
		float                                      windTimer{ 0.0f };
		bool                                       reported{ false };

		RE::NiPoint3 SkyWind()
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
			speed = 15.0f + 90.0f * std::clamp(speed, 0.0f, 1.0f);
			return { std::sin(angle) * speed, std::cos(angle) * speed, 0.0f };
		}

		// under the node the player's 3D hangs from (the cell's: always drawn and lit, doesn't move with you); the
		// container undoes that node's transform so flakes are placed in world space
		bool Attach()
		{
			auto* const player = RE::PlayerCharacter::GetSingleton();
			auto* const root = player ? player->Get3D(false) : nullptr;
			auto* const parent = root ? root->parent : nullptr;
			if (!parent || !container) {
				return false;
			}
			if (container->parent != parent) {
				if (container->parent) {
					container->parent->DetachChild(container.get());
				}
				parent->AttachChild(container.get(), true);
				if (!reported) {
					reported = true;
					logs::info("snow: flakes hang from '{}'", parent->name.c_str());
				}
			}
			container->local = parent->world.Invert();
			return true;
		}

		void Hide(Flake& a_f)
		{
			if (a_f.phase != Phase::kFree) {
				--active;
			}
			a_f.phase = Phase::kFree;
			if (a_f.node) {
				a_f.node->SetAppCulled(true);
			}
		}

		void Fly(Flake& a_f, float a_dt)
		{
			const auto  normal = ToMatrix(a_f.rot) * RE::NiPoint3{ 0.0f, 0.0f, 1.0f };
			const auto  rel = wind - a_f.vel;
			const float relLength = rel.Length();
			// strong drag across the face, weak along it: a flat flake floats, an edge-on one drops
			const auto across = normal * rel.Dot(normal);
			auto       accel = across * kDragFace + (rel - across) * kDragEdge;
			accel.z -= kGravity;
			a_f.vel += accel * a_dt;
			a_f.pos += a_f.vel * a_dt;
			if (relLength > 1.0f) {
				const auto  dir = rel / relLength;
				const float sign = normal.Dot(dir) >= 0.0f ? 1.0f : -1.0f;
				a_f.spin += (normal * sign).Cross(dir) * (kTurn * std::min(relLength, 300.0f) * a_dt * 10.0f);
				a_f.spin += RandomUnit() * (std::min(relLength, 400.0f) * kTumble * a_dt * 10.0f);
			}
			a_f.spin *= std::exp(-kSpinDamping * a_dt);
			if (const float spin = a_f.spin.Length(); spin > kMaxSpin) {
				a_f.spin *= kMaxSpin / spin;
			}
			if (const float spin = a_f.spin.Length(); spin > 1e-4f) {
				a_f.rot = Normalized(Mul(AxisAngle(a_f.spin / spin, spin * a_dt), a_f.rot));
			}
			if (a_f.pos.z <= a_f.ground + 0.3f && a_f.vel.z <= 0.0f) {
				a_f.pos.z = a_f.ground + 0.3f;
				a_f.phase = Phase::kMelt;
				a_f.timer = 0.0f;
				a_f.rest = Random(0.3f, 0.9f);  // melts into the snow
			} else if (a_f.timer > kMaxAir) {
				a_f.phase = Phase::kMelt;
				a_f.timer = 0.0f;
				a_f.rest = 0.0f;
			}
		}
	}

	void Init()
	{
		RE::NiPointer<RE::NiNode> loaded;
		if (RE::BSModelDB::Demand(kModel, loaded, RE::BSModelDB::DBTraits::ArgsType{}) != RE::BSResource::ErrorCode::kNone || !loaded) {
			logs::error("snow: couldn't load meshes\\{} (is the whole mod installed?): no snow off snowy branches", kModel);
			return;
		}
		model = loaded;
		for (const auto& child : model->GetChildren()) {
			if (child && std::string_view(child->name.c_str()).starts_with("SnowFlake")) {
				templates.emplace_back(child);
			}
		}
		container.reset(RE::NiNode::Create(0));
		flakes.resize(kCapacity);
		logs::info("snow: {} flake shapes loaded", templates.size());
	}

	void Clear()
	{
		for (auto& f : flakes) {
			Hide(f);
		}
		active = 0;
		if (container && container->parent) {
			container->parent->DetachChild(container.get());  // the cell it hung in goes away with the old game
		}
	}

	void Spawn(const RE::NiPoint3& a_at, const RE::NiPoint3& a_vel, float a_ground)
	{
		if (templates.empty() || !container) {
			return;
		}
		// a free flake, else the one that has lain on the ground the longest
		Flake* slot = nullptr;
		for (auto& f : flakes) {
			if (f.phase == Phase::kFree) {
				slot = &f;
				break;
			}
			if (f.phase == Phase::kMelt && (!slot || f.timer > slot->timer)) {
				slot = &f;
			}
		}
		if (!slot) {
			return;
		}
		auto& f = *slot;
		if (!f.node) {
			const auto& source = templates[std::uniform_int_distribution<std::size_t>(0, templates.size() - 1)(rng)];
			auto* const clone = source->Clone();
			auto* const object = clone ? netimmerse_cast<RE::NiAVObject*>(clone) : nullptr;
			if (!object) {
				return;
			}
			f.node.reset(object);
		}
		if (!f.node->parent) {
			container->AttachChild(f.node.get(), true);
		}
		if (f.phase == Phase::kFree) {
			++active;
		}
		f.phase = Phase::kAir;
		f.pos = a_at;
		f.vel = a_vel;
		f.spin = RandomUnit() * Random(2.0f, 8.0f);
		f.rot = Normalized(AxisAngle(RandomUnit(), Random(0.0f, 6.2832f)));
		f.size = Random(0.6f, 1.5f);
		f.ground = std::min(a_ground, a_at.z - 1.0f);
		f.timer = 0.0f;
		f.node->SetAppCulled(false);
	}

	void Update(float a_frameDt)
	{
		const float a_dt = std::clamp(a_frameDt, 0.0f, 0.1f);
		if (active <= 0 || !container) {
			if (container && container->parent && active <= 0) {
				container->parent->DetachChild(container.get());
			}
			return;
		}
		if (!Attach()) {
			return;
		}
		if ((windTimer -= a_dt) <= 0.0f) {
			windTimer = 0.5f;
			wind = SkyWind();
		}
		for (auto& f : flakes) {
			if (f.phase == Phase::kFree) {
				continue;
			}
			f.timer += a_dt;
			float scale = f.size;
			if (f.phase == Phase::kAir) {
				Fly(f, a_dt);
				scale *= 0.15f + 0.85f * Smooth(0.0f, kAppear, f.timer);
			}
			if (f.phase == Phase::kMelt) {
				const float t = (f.timer - f.rest) / kMelt;
				if (t >= 1.0f) {
					Hide(f);
					continue;
				}
				scale *= 1.0f - Smooth(0.0f, 1.0f, t);
			}
			auto& local = f.node->local;
			local.translate = f.pos;
			local.rotate = ToMatrix(f.rot);
			local.scale = std::max(scale, 0.01f);
		}
		RE::NiUpdateData update{};
		container->Update(update);
	}
}
