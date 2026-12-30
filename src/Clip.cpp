#include "Clip.h"

#include "Settings.h"

// The hkx reader is the one of the author's Kick the Door (Havok 2010 packfiles, 64 bit, spline compressed or
// uncompressed animations), checked there against a Python decoder on the game's own animations.
namespace Clip
{
	namespace
	{
		using RE::NiMatrix3;
		using RE::NiPoint3;

		// the vanilla character skeleton (meshes\actors\character\character assets\skeleton.hkx), in its bone order:
		// animations made on it address bones by these indices
		constexpr std::array<const char*, 99> kVanillaBones{
			"NPC Root [Root]",
			"x_NPC LookNode [Look]",
			"x_NPC Translate [Pos ]",
			"x_NPC Rotate [Rot ]",
			"NPC COM [COM ]",
			"NPC Pelvis [Pelv]",
			"NPC L Thigh [LThg]",
			"NPC L Calf [LClf]",
			"NPC L Foot [Lft ]",
			"NPC R Thigh [RThg]",
			"NPC R Calf [RClf]",
			"NPC R Foot [Rft ]",
			"SkirtRBone01",
			"SkirtRBone02",
			"SkirtRBone03",
			"SkirtLBone01",
			"SkirtLBone02",
			"SkirtLBone03",
			"SkirtBBone01",
			"SkirtBBone02",
			"SkirtBBone03",
			"SkirtFBone01",
			"SkirtFBone02",
			"SkirtFBone03",
			"NPC Spine [Spn0]",
			"NPC Spine1 [Spn1]",
			"NPC Spine2 [Spn2]",
			"NPC L Clavicle [LClv]",
			"NPC L UpperArm [LUar]",
			"NPC L Forearm [LLar]",
			"NPC R Clavicle [RClv]",
			"NPC R UpperArm [RUar]",
			"NPC R Forearm [RLar]",
			"AnimObjectA",
			"AnimObjectB",
			"NPC Neck [Neck]",
			"NPC Head [Head]",
			"NPCEyeBone",
			"NPC L Hand [LHnd]",
			"NPC R Hand [RHnd]",
			"AnimObjectL",
			"AnimObjectR",
			"Shield",
			"Weapon",
			"NPC L Pauldron",
			"NPC R Pauldron",
			"MagicEffectsNode",
			"NPC L MagicNode [LMag]",
			"NPC R MagicNode [RMag]",
			"NPC Head MagicNode [Hmag]",
			"NPC L Toe0 [LToe]",
			"NPC R Toe0 [RToe]",
			"NPC L ForearmTwist1 [LLt1]",
			"NPC L ForearmTwist2 [LLt2]",
			"NPC L UpperarmTwist1 [LUt1]",
			"NPC L UpperarmTwist2 [LUt2]",
			"NPC R ForearmTwist1 [RLt1]",
			"NPC R ForearmTwist2 [RLt2]",
			"NPC R UpperarmTwist1 [RUt1]",
			"NPC R UpperarmTwist2 [RUt2]",
			"Quiver",
			"WeaponAxe",
			"WeaponBack",
			"WeaponBow",
			"WeaponDagger",
			"WeaponMace",
			"WeaponSword",
			"NPC L Finger00 [LF00]",
			"NPC L Finger01 [LF01]",
			"NPC L Finger02 [LF02]",
			"NPC L Finger10 [LF10]",
			"NPC L Finger11 [LF11]",
			"NPC L Finger12 [LF12]",
			"NPC L Finger20 [LF20]",
			"NPC L Finger21 [LF21]",
			"NPC L Finger22 [LF22]",
			"NPC L Finger30 [LF30]",
			"NPC L Finger31 [LF31]",
			"NPC L Finger32 [LF32]",
			"NPC L Finger40 [LF40]",
			"NPC L Finger41 [LF41]",
			"NPC L Finger42 [LF42]",
			"NPC R Finger00 [RF00]",
			"NPC R Finger01 [RF01]",
			"NPC R Finger02 [RF02]",
			"NPC R Finger10 [RF10]",
			"NPC R Finger11 [RF11]",
			"NPC R Finger12 [RF12]",
			"NPC R Finger20 [RF20]",
			"NPC R Finger21 [RF21]",
			"NPC R Finger22 [RF22]",
			"NPC R Finger30 [RF30]",
			"NPC R Finger31 [RF31]",
			"NPC R Finger32 [RF32]",
			"NPC R Finger40 [RF40]",
			"NPC R Finger41 [RF41]",
			"NPC R Finger42 [RF42]",
			"Camera3rd [Cam3]",
			"Camera Control"
		};

		struct Key
		{
			NiPoint3 t;
			float    x{ 0.0f }, y{ 0.0f }, z{ 0.0f }, w{ 1.0f };
		};

		struct Data
		{
			std::vector<std::string>      bones;   // per track, empty = not applied
			std::vector<std::vector<Key>> frames;  // [frame][track]
			float                         frameDuration{ 1.0f / 30.0f };
		};
		struct Error : std::runtime_error
		{
			using std::runtime_error::runtime_error;
		};

		// ---- Havok packfile (hk_2010, 64 bit) ----------------------------------------------------------------------

		class Pack
		{
		public:
			explicit Pack(std::vector<std::uint8_t> a_bytes) :
				bytes(std::move(a_bytes))
			{
				if (bytes.size() < 0x40 || Raw<std::uint32_t>(0) != 0x57E0E057 || Raw<std::uint32_t>(4) != 0x10C0C010) {
					throw Error("not a Havok packfile");
				}
				if (bytes[0x10] != 8) {
					throw Error("32 bit (Skyrim LE) file: export it as Skyrim SE");
				}
				if (const auto version = Raw<std::int32_t>(0x0C); version != 8) {
					throw Error(std::format("packfile version {} (Skyrim SE files are version 8)", version));
				}
				const auto sections = Raw<std::int32_t>(0x14);
				std::size_t classes = 0;
				bool        found = false;
				for (std::int32_t i = 0; i < sections; ++i) {
					const std::size_t header = 0x40 + 0x30 * static_cast<std::size_t>(i);
					const std::string name(reinterpret_cast<const char*>(&At(header, 20)), strnlen(reinterpret_cast<const char*>(&At(header, 20)), 19));
					if (name == "__classnames__") {
						classes = static_cast<std::size_t>(Raw<std::int32_t>(header + 0x14));
					} else if (name == "__data__") {
						data = static_cast<std::size_t>(Raw<std::int32_t>(header + 0x14));
						for (int k = 0; k < 6; ++k) {
							offsets[k] = Raw<std::int32_t>(header + 0x18 + 4 * k);
						}
						found = true;
					}
				}
				if (!found) {
					throw Error("no data section");
				}
				for (auto p = offsets[0]; p + 8 <= offsets[1]; p += 8) {
					const auto src = Raw<std::int32_t>(data + p);
					if (src != -1) {
						local[src] = Raw<std::int32_t>(data + p + 4);
					}
				}
				for (auto p = offsets[1]; p + 12 <= offsets[2]; p += 12) {
					const auto src = Raw<std::int32_t>(data + p);
					if (src != -1) {
						global[src] = Raw<std::int32_t>(data + p + 8);
					}
				}
				for (auto p = offsets[2]; p + 12 <= offsets[3]; p += 12) {
					const auto object = Raw<std::int32_t>(data + p);
					if (object != -1) {
						const auto nameAt = classes + static_cast<std::size_t>(Raw<std::int32_t>(data + p + 8));
						objects.emplace_back(object, CString(nameAt));
					}
				}
			}

			std::optional<std::int32_t> Find(std::string_view a_class) const
			{
				for (const auto& [object, name] : objects) {
					if (name == a_class) {
						return object;
					}
				}
				return std::nullopt;
			}

			template <class T>
			T Get(std::int32_t a_offset) const
			{
				return Raw<T>(data + static_cast<std::size_t>(a_offset));
			}

			// where a pointer member points to (-1: null)
			std::int32_t Pointer(std::int32_t a_member) const
			{
				if (const auto it = local.find(a_member); it != local.end()) {
					return it->second;
				}
				if (const auto it = global.find(a_member); it != global.end()) {
					return it->second;
				}
				return -1;
			}

			std::string String(std::int32_t a_member) const
			{
				const auto at = Pointer(a_member);
				return at < 0 ? std::string() : CString(data + static_cast<std::size_t>(at));
			}

			// hkArray member: data offset and element count
			std::pair<std::int32_t, std::int32_t> Array(std::int32_t a_member) const
			{
				return { Pointer(a_member), Get<std::int32_t>(a_member + 8) };
			}

			std::span<const std::uint8_t> Bytes(std::int32_t a_offset, std::size_t a_count) const
			{
				return { &At(data + static_cast<std::size_t>(a_offset), a_count), a_count };
			}

		private:
			const std::uint8_t& At(std::size_t a_offset, std::size_t a_count) const
			{
				if (a_offset + a_count > bytes.size() || a_offset + a_count < a_offset) {
					throw Error("file is cut short or damaged");
				}
				return bytes[a_offset];
			}

			template <class T>
			T Raw(std::size_t a_offset) const
			{
				T value;
				std::memcpy(&value, &At(a_offset, sizeof(T)), sizeof(T));
				return value;
			}

			std::string CString(std::size_t a_offset) const
			{
				std::string text;
				for (std::size_t i = a_offset; i < bytes.size() && bytes[i]; ++i) {
					text.push_back(static_cast<char>(bytes[i]));
				}
				return text;
			}

			std::vector<std::uint8_t>                       bytes;
			std::size_t                                     data{ 0 };
			std::array<std::int32_t, 6>                     offsets{};
			std::unordered_map<std::int32_t, std::int32_t>  local;
			std::unordered_map<std::int32_t, std::int32_t>  global;
			std::vector<std::pair<std::int32_t, std::string>> objects;
		};

		// ---- hkaSplineCompressedAnimation ----------------------------------------------------------------------------

		class Reader
		{
		public:
			explicit Reader(std::span<const std::uint8_t> a_buffer, std::size_t a_pos) :
				buffer(a_buffer), pos(a_pos) {}

			void Align(std::size_t a_n) { pos = (pos + a_n - 1) / a_n * a_n; }

			const std::uint8_t* Take(std::size_t a_count)
			{
				if (pos + a_count > buffer.size()) {
					throw Error("animation data is cut short");
				}
				const auto* at = buffer.data() + pos;
				pos += a_count;
				return at;
			}

			std::uint8_t  U8() { return *Take(1); }
			std::uint16_t U16()
			{
				std::uint16_t v;
				std::memcpy(&v, Take(2), 2);
				return v;
			}
			float F32()
			{
				float v;
				std::memcpy(&v, Take(4), 4);
				return v;
			}

		private:
			std::span<const std::uint8_t> buffer;
			std::size_t                   pos;
		};

		constexpr std::array<std::size_t, 6> kRotationSize{ 4, 5, 6, 3, 2, 16 };
		constexpr std::array<std::size_t, 6> kRotationAlign{ 4, 1, 2, 1, 2, 4 };

		int FindSpan(int a_degree, float a_value, int a_count, const std::uint8_t* a_knots)
		{
			if (a_value >= a_knots[a_count]) {
				return a_count - 1;
			}
			int low = a_degree;
			int high = a_count;
			int mid = (low + high) / 2;
			for (int guard = 0; guard < 64 && (a_value < a_knots[mid] || a_value >= a_knots[mid + 1]); ++guard) {
				if (a_value < a_knots[mid]) {
					high = mid;
				} else {
					low = mid;
				}
				mid = (low + high) / 2;
			}
			return mid;
		}

		// point of the B-spline at a_frame (The NURBS Book A2.2 basis, as Havok's decompressor)
		template <std::size_t N>
		std::array<float, N> Spline(int a_span, int a_degree, float a_frame, const std::uint8_t* a_knots, const std::vector<std::array<float, N>>& a_points)
		{
			std::array<float, 5> basis{ 1.0f };
			std::array<float, 5> left{};
			std::array<float, 5> right{};
			for (int j = 1; j <= a_degree; ++j) {
				left[j] = a_frame - a_knots[a_span + 1 - j];
				right[j] = a_knots[a_span + j] - a_frame;
				float saved = 0.0f;
				for (int r = 0; r < j; ++r) {
					const float denominator = right[r + 1] + left[j - r];
					const float temp = denominator != 0.0f ? basis[r] / denominator : 0.0f;
					basis[r] = saved + right[r + 1] * temp;
					saved = left[j - r] * temp;
				}
				basis[j] = saved;
			}
			std::array<float, N> result{};
			for (int k = 0; k <= a_degree; ++k) {
				const auto index = static_cast<std::size_t>(std::clamp(a_span - a_degree + k, 0, static_cast<int>(a_points.size()) - 1));
				for (std::size_t c = 0; c < N; ++c) {
					result[c] += a_points[index][c] * basis[k];
				}
			}
			return result;
		}

		std::array<float, 4> Quaternion(const std::uint8_t* a_raw, int a_type)
		{
			std::array<float, 3> values{};
			int                  shift = 0;
			bool                 invert = false;
			if (a_type == 1) {  // THREECOMP40
				std::uint64_t c = 0;
				for (int i = 0; i < 5; ++i) {
					c |= static_cast<std::uint64_t>(a_raw[i]) << (8 * i);
				}
				for (int i = 0; i < 3; ++i) {
					values[i] = (static_cast<int>((c >> (12 * i)) & 0xFFF) - 2047) * 0.000345436f;
				}
				shift = static_cast<int>((c >> 36) & 3);
				invert = ((c >> 38) & 1) != 0;
			} else if (a_type == 2) {  // THREECOMP48
				std::uint16_t v[3];
				std::memcpy(v, a_raw, 6);
				for (int i = 0; i < 3; ++i) {
					values[i] = (static_cast<int>(v[i] & 0x7FFF) - 0x3FFF) * 0.000043161f;
				}
				shift = ((v[1] >> 14) & 2) | ((v[0] >> 15) & 1);
				invert = ((v[2] >> 15) & 1) != 0;
			} else if (a_type == 5) {  // uncompressed
				std::array<float, 4> q;
				std::memcpy(q.data(), a_raw, 16);
				return q;
			} else {
				throw Error(std::format("rotation quantization {} is not supported (use THREECOMP40 / 48 or uncompressed)", a_type));
			}
			float w = std::sqrt(std::max(0.0f, 1.0f - values[0] * values[0] - values[1] * values[1] - values[2] * values[2]));
			if (invert) {
				w = -w;
			}
			std::array<float, 4> q{};
			for (int i = 0, k = 0; i < 4; ++i) {
				q[i] = i == shift ? w : values[k++];
			}
			return q;
		}

		void ReadVector(Reader& a_reader, std::uint8_t a_types, int a_quantization, float a_frame, std::array<float, 3>& a_value)
		{
			if (a_types & 0xF0) {
				const int  items = a_reader.U16();
				const int  degree = a_reader.U8();
				const auto knots = a_reader.Take(static_cast<std::size_t>(items + degree + 2));
				a_reader.Align(4);
				struct Range
				{
					int   component;
					float low, high;
				};
				std::vector<Range> ranges;
				for (int i = 0; i < 3; ++i) {
					if (a_types & (0x10 << i)) {
						const float low = a_reader.F32();
						const float high = a_reader.F32();
						ranges.push_back({ i, low, high });
					} else if (a_types & (0x01 << i)) {
						a_value[i] = a_reader.F32();
					}
				}
				const std::size_t size = a_quantization == 0 ? 1 : 2;
				if (size == 2) {
					a_reader.Align(2);
				}
				std::vector<std::array<float, 3>> points(static_cast<std::size_t>(items + 1));
				for (auto& point : points) {
					for (std::size_t r = 0; r < ranges.size(); ++r) {
						const float q = size == 1 ? a_reader.U8() / 255.0f : a_reader.U16() / 65535.0f;
						point[r] = ranges[r].low + (ranges[r].high - ranges[r].low) * q;
					}
				}
				a_reader.Align(4);
				if (!ranges.empty()) {
					const auto v = Spline<3>(FindSpan(degree, a_frame, items + 1, knots), degree, a_frame, knots, points);
					for (std::size_t r = 0; r < ranges.size(); ++r) {
						a_value[static_cast<std::size_t>(ranges[r].component)] = v[r];
					}
				}
			} else if (a_types & 0x0F) {
				for (int i = 0; i < 3; ++i) {
					if (a_types & (0x01 << i)) {
						a_value[i] = a_reader.F32();
					}
				}
			}
		}

		std::array<float, 4> ReadRotation(Reader& a_reader, std::uint8_t a_types, int a_quantization, float a_frame)
		{
			if (a_quantization < 0 || a_quantization > 5) {
				throw Error("bad rotation quantization");
			}
			const auto type = static_cast<std::size_t>(a_quantization);
			if (a_types & 0xF0) {
				const int  items = a_reader.U16();
				const int  degree = a_reader.U8();
				const auto knots = a_reader.Take(static_cast<std::size_t>(items + degree + 2));
				a_reader.Align(kRotationAlign[type]);
				std::vector<std::array<float, 4>> points;
				for (int k = 0; k <= items; ++k) {
					auto q = Quaternion(a_reader.Take(kRotationSize[type]), a_quantization);
					if (!points.empty()) {
						const auto& prev = points.back();
						if (q[0] * prev[0] + q[1] * prev[1] + q[2] * prev[2] + q[3] * prev[3] < 0.0f) {
							for (auto& c : q) {
								c = -c;
							}
						}
					}
					points.push_back(q);
				}
				auto        q = Spline<4>(FindSpan(degree, a_frame, items + 1, knots), degree, a_frame, knots, points);
				const float length = std::sqrt(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3]);
				for (auto& c : q) {
					c /= length > 1e-8f ? length : 1.0f;
				}
				return q;
			}
			if (a_types & 0x0F) {
				a_reader.Align(kRotationAlign[type]);
				return Quaternion(a_reader.Take(kRotationSize[type]), a_quantization);
			}
			return { 0.0f, 0.0f, 0.0f, 1.0f };
		}

		// the spline is read between its frames too (4 samples per frame): played at 60+ fps, straight lines between
		// 30 fps keys would show as small kinks in the motion
		constexpr int kSubFrames = 4;

		void DecodeSpline(const Pack& a_pack, std::int32_t a_anim, int a_tracks, Data& a_out)
		{
			const auto frames = a_pack.Get<std::int32_t>(a_anim + 0x38);
			const auto blocks = a_pack.Get<std::int32_t>(a_anim + 0x3C);
			const auto perBlock = a_pack.Get<std::int32_t>(a_anim + 0x40);
			const auto maskSize = a_pack.Get<std::int32_t>(a_anim + 0x44);
			a_out.frameDuration = a_pack.Get<float>(a_anim + 0x50) / static_cast<float>(kSubFrames);
			const auto [blockAt, blockCount] = a_pack.Array(a_anim + 0x58);
			const auto [dataAt, dataSize] = a_pack.Array(a_anim + 0x98);
			if (frames < 2 || blocks < 1 || perBlock < 2 || blockAt < 0 || blockCount < blocks || dataAt < 0 || dataSize <= 0) {
				throw Error("empty or damaged animation");
			}
			const auto buffer = a_pack.Bytes(dataAt, static_cast<std::size_t>(dataSize));
			std::vector<std::uint32_t> blockOffsets;
			for (int b = 0; b < blocks; ++b) {
				blockOffsets.push_back(a_pack.Get<std::uint32_t>(blockAt + 4 * b));
			}
			const int samples = (frames - 1) * kSubFrames + 1;
			a_out.frames.assign(static_cast<std::size_t>(samples), std::vector<Key>(static_cast<std::size_t>(a_tracks)));
			for (int s = 0; s < samples; ++s) {
				const int   f = s / kSubFrames;
				const int   block = std::min(f / (perBlock - 1), blocks - 1);
				const float local = static_cast<float>(f - block * (perBlock - 1)) + static_cast<float>(s % kSubFrames) / static_cast<float>(kSubFrames);
				const auto  start = static_cast<std::size_t>(blockOffsets[static_cast<std::size_t>(block)]);
				Reader      masks(buffer, start);
				Reader      reader(buffer, start + (static_cast<std::size_t>(maskSize) + 3) / 4 * 4);
				for (int t = 0; t < a_tracks; ++t) {
					const auto* mask = masks.Take(4);
					const int   quantization = mask[0];
					std::array<float, 3> position{ 0.0f, 0.0f, 0.0f };
					ReadVector(reader, mask[1], quantization & 3, local, position);
					reader.Align(4);
					const auto rotation = ReadRotation(reader, mask[2], (quantization >> 2) & 0xF, local);
					reader.Align(4);
					std::array<float, 3> scale{ 1.0f, 1.0f, 1.0f };
					ReadVector(reader, mask[3], (quantization >> 6) & 3, local, scale);
					reader.Align(4);
					auto& key = a_out.frames[static_cast<std::size_t>(s)][static_cast<std::size_t>(t)];
					key.t = { position[0], position[1], position[2] };
					key.x = rotation[0];
					key.y = rotation[1];
					key.z = rotation[2];
					key.w = rotation[3];
				}
			}
		}

		void DecodeUncompressed(const Pack& a_pack, std::int32_t a_anim, int a_tracks, float a_duration, Data& a_out)
		{
			const auto [at, count] = a_pack.Array(a_anim + 0x38);
			if (at < 0 || a_tracks <= 0 || count < a_tracks * 2) {
				throw Error("empty or damaged animation");
			}
			const int frames = count / a_tracks;
			a_out.frameDuration = a_duration / static_cast<float>(frames - 1);
			a_out.frames.assign(static_cast<std::size_t>(frames), std::vector<Key>(static_cast<std::size_t>(a_tracks)));
			for (int f = 0; f < frames; ++f) {
				for (int t = 0; t < a_tracks; ++t) {
					const auto base = at + 0x30 * (f * a_tracks + t);
					auto&      key = a_out.frames[static_cast<std::size_t>(f)][static_cast<std::size_t>(t)];
					key.t = { a_pack.Get<float>(base), a_pack.Get<float>(base + 4), a_pack.Get<float>(base + 8) };
					key.x = a_pack.Get<float>(base + 0x10);
					key.y = a_pack.Get<float>(base + 0x14);
					key.z = a_pack.Get<float>(base + 0x18);
					key.w = a_pack.Get<float>(base + 0x1C);
				}
			}
		}

		bool Same(std::string_view a, std::string_view b)
		{
			return a.size() == b.size() && std::ranges::equal(a, b, [](char x, char y) { return std::tolower(static_cast<unsigned char>(x)) == std::tolower(static_cast<unsigned char>(y)); });
		}

		struct Info
		{
			std::string format;  // "spline compressed" / "uncompressed"
			float       duration{ 0.0f };
			int         tracks{ 0 };
			int         bones{ 0 };  // tracks the layer takes
			float       loopStart{ 0.0f };
			float       loopEnd{ 0.0f };
			bool        marked{ false };  // both LoopStart and LoopEnd
		};

		void Read(const std::filesystem::path& a_path, Data& a_out, Info& a_info)
		{
			std::ifstream file(a_path, std::ios::binary);
			if (!file) {
				throw Error("can't be opened (not installed?)");
			}
			Pack pack(std::vector<std::uint8_t>(std::istreambuf_iterator<char>(file), {}));

			auto anim = pack.Find("hkaSplineCompressedAnimation");
			bool spline = anim.has_value();
			if (!anim) {
				anim = pack.Find("hkaInterleavedUncompressedAnimation");
			}
			if (!anim) {
				throw Error("no animation in it (spline compressed or uncompressed expected)");
			}
			const float duration = pack.Get<float>(*anim + 0x14);
			const int   tracks = pack.Get<std::int32_t>(*anim + 0x18);
			if (tracks <= 0 || tracks > 1024 || !(duration > 0.0f)) {
				throw Error("empty animation");
			}

			// track -> bone: the binding's indices into the vanilla skeleton (none = in order); track names win if the
			// file has them
			std::vector<int> boneIndex(static_cast<std::size_t>(tracks));
			for (int t = 0; t < tracks; ++t) {
				boneIndex[static_cast<std::size_t>(t)] = t;
			}
			if (const auto binding = pack.Find("hkaAnimationBinding")) {
				const auto [at, count] = pack.Array(*binding + 0x20);
				if (at >= 0 && count == tracks) {
					for (int t = 0; t < tracks; ++t) {
						boneIndex[static_cast<std::size_t>(t)] = pack.Get<std::int16_t>(at + 2 * t);
					}
				}
			}
			a_out.bones.assign(static_cast<std::size_t>(tracks), {});
			const auto [annotationsAt, annotationTracks] = pack.Array(*anim + 0x28);
			for (int t = 0; t < tracks; ++t) {
				std::string name;
				if (annotationsAt >= 0 && annotationTracks == tracks) {
					name = pack.String(annotationsAt + 0x18 * t);
				}
				const int index = boneIndex[static_cast<std::size_t>(t)];
				if (name.empty() && index >= 0 && index < static_cast<int>(kVanillaBones.size())) {
					name = kVanillaBones[static_cast<std::size_t>(index)];
				}
				a_out.bones[static_cast<std::size_t>(t)] = name;
			}

			// markers "LoopStart" / "LoopEnd" on any track
			int marks = 0;
			for (int t = 0; annotationsAt >= 0 && t < annotationTracks; ++t) {
				const auto [notesAt, notes] = pack.Array(annotationsAt + 0x18 * t + 8);
				for (int n = 0; notesAt >= 0 && n < notes; ++n) {
					const float time = pack.Get<float>(notesAt + 0x10 * n);
					const auto  text = pack.String(notesAt + 0x10 * n + 8);
					if (Same(text, "loopstart")) {
						a_info.loopStart = time;
						marks |= 1;
					} else if (Same(text, "loopend")) {
						a_info.loopEnd = time;
						marks |= 2;
					}
				}
			}

			if (spline) {
				DecodeSpline(pack, *anim, tracks, a_out);
			} else {
				DecodeUncompressed(pack, *anim, tracks, duration, a_out);
			}
			a_info.format = spline ? "spline compressed" : "uncompressed";
			a_info.duration = duration;
			a_info.tracks = tracks;
			a_info.marked = marks == 3 && a_info.loopEnd > a_info.loopStart + 0.05f;
			if (!a_info.marked) {
				a_info.loopStart = 0.0f;
				a_info.loopEnd = duration;
			}
			a_info.loopStart = std::clamp(a_info.loopStart, 0.0f, duration);
			a_info.loopEnd = std::clamp(a_info.loopEnd, a_info.loopStart, duration);
		}

		// ---- the layer -------------------------------------------------------------------------------------------------

		struct Quat
		{
			float x{ 0.0f }, y{ 0.0f }, z{ 0.0f }, w{ 1.0f };
		};

		Quat Mul(const Quat& a, const Quat& b)
		{
			return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
				a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
		}

		Quat Conjugate(const Quat& a) { return { -a.x, -a.y, -a.z, a.w }; }

		Quat Normalized(Quat a)
		{
			const float length = std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z + a.w * a.w);
			if (length < 1e-8f) {
				return {};
			}
			return { a.x / length, a.y / length, a.z / length, a.w / length };
		}

		Quat Slerp(const Quat& a, Quat b, float t)
		{
			float dot = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
			if (dot < 0.0f) {
				b = { -b.x, -b.y, -b.z, -b.w };
				dot = -dot;
			}
			if (dot > 0.9995f) {
				return Normalized({ a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t, a.w + (b.w - a.w) * t });
			}
			const float angle = std::acos(std::clamp(dot, -1.0f, 1.0f));
			const float s = std::sin(angle);
			const float wa = std::sin((1.0f - t) * angle) / s;
			const float wb = std::sin(t * angle) / s;
			return { a.x * wa + b.x * wb, a.y * wa + b.y * wb, a.z * wa + b.z * wb, a.w * wa + b.w * wb };
		}

		Quat FromKey(const Key& a_key) { return { a_key.x, a_key.y, a_key.z, a_key.w }; }

		void SetKey(Key& a_key, const Quat& a_q)
		{
			a_key.x = a_q.x;
			a_key.y = a_q.y;
			a_key.z = a_q.z;
			a_key.w = a_q.w;
		}

		// the game's NiMatrix3 holds Havok's rotation as is (checked in Kick the Door against the animated pose)
		NiMatrix3 ToMatrix(const Quat& q)
		{
			const float x = q.x, y = q.y, z = q.z, w = q.w;
			NiMatrix3   m;
			m.entry[0][0] = 1 - 2 * (y * y + z * z);
			m.entry[0][1] = 2 * (x * y - z * w);
			m.entry[0][2] = 2 * (x * z + y * w);
			m.entry[1][0] = 2 * (x * y + z * w);
			m.entry[1][1] = 1 - 2 * (x * x + z * z);
			m.entry[1][2] = 2 * (y * z - x * w);
			m.entry[2][0] = 2 * (x * z - y * w);
			m.entry[2][1] = 2 * (y * z + x * w);
			m.entry[2][2] = 1 - 2 * (x * x + y * y);
			return m;
		}

		Quat FromMatrix(const NiMatrix3& m)
		{
			const auto& e = m.entry;
			Quat        q;
			const float trace = e[0][0] + e[1][1] + e[2][2];
			if (trace > 0.0f) {
				const float s = std::sqrt(trace + 1.0f) * 2.0f;
				q = { (e[2][1] - e[1][2]) / s, (e[0][2] - e[2][0]) / s, (e[1][0] - e[0][1]) / s, 0.25f * s };
			} else if (e[0][0] > e[1][1] && e[0][0] > e[2][2]) {
				const float s = std::sqrt(1.0f + e[0][0] - e[1][1] - e[2][2]) * 2.0f;
				q = { 0.25f * s, (e[0][1] + e[1][0]) / s, (e[0][2] + e[2][0]) / s, (e[2][1] - e[1][2]) / s };
			} else if (e[1][1] > e[2][2]) {
				const float s = std::sqrt(1.0f + e[1][1] - e[0][0] - e[2][2]) * 2.0f;
				q = { (e[0][1] + e[1][0]) / s, 0.25f * s, (e[1][2] + e[2][1]) / s, (e[0][2] - e[2][0]) / s };
			} else {
				const float s = std::sqrt(1.0f + e[2][2] - e[0][0] - e[1][1]) * 2.0f;
				q = { (e[0][2] + e[2][0]) / s, (e[1][2] + e[2][1]) / s, 0.25f * s, (e[1][0] - e[0][1]) / s };
			}
			return Normalized(q);
		}

		Quat Sample(const Data& a_data, float a_time, std::size_t a_track)
		{
			const auto  last = a_data.frames.size() - 1;
			const float f = std::clamp(a_time / a_data.frameDuration, 0.0f, static_cast<float>(last));
			const auto  i = std::min(static_cast<std::size_t>(f), last);
			const auto  j = std::min(i + 1, last);
			return Slerp(FromKey(a_data.frames[i][a_track]), FromKey(a_data.frames[j][a_track]), f - static_cast<float>(i));
		}

		// the upper body: the spine up, the shoulders, arms, hands and fingers (no helper, weapon or magic nodes)
		bool Upper(std::string_view a_bone)
		{
			if (!a_bone.starts_with("NPC ") || a_bone.find("Magic") != std::string_view::npos) {
				return false;
			}
			for (const auto part : { "Spine"sv, "Neck"sv, "Head"sv, "Clavicle"sv, "UpperArm"sv, "Upperarm"sv, "Forearm"sv, "Hand"sv, "Finger"sv }) {
				if (a_bone.find(part) != std::string_view::npos) {
					return true;
				}
			}
			return false;
		}

		// ---- the clips ---------------------------------------------------------------------------------------------------

		struct Gait
		{
			bool  known{ false };
			float up{ 0.0f };      // share of the loop where the left foot gets ahead
			float down{ 0.0f };    // and where the right one does
			float widest{ 0.0f };  // units
		};

		struct Anim
		{
			Data data;
			Data mirrored;  // left and right swapped (the branches clip): the other arm up
			Info info;
			Gait gait;

			bool  Loaded() const { return !data.frames.empty(); }
			float Loop() const { return std::max(info.loopEnd - info.loopStart, 0.05f); }
			// the mirrored clip steps with the other foot: where the left foot got ahead, the right one does now
			Gait MirroredGait() const { return { gait.known, gait.down, gait.up, gait.widest }; }
		};
		std::array<Anim, kKinds> anims;

		// the clip your steps are read against (the others are matched to it): the branches one, else the plants one
		const Anim* Master()
		{
			for (const auto& anim : anims) {
				if (anim.Loaded()) {
					return &anim;
				}
			}
			return nullptr;
		}

		const char* Name(std::size_t a_kind) { return a_kind == kBranches ? "branches" : "plants"; }

		std::size_t FrameAt(const Data& a_data, float a_time)
		{
			const auto last = static_cast<float>(a_data.frames.size() - 1);
			return static_cast<std::size_t>(std::clamp(std::round(a_time / a_data.frameDuration), 0.0f, last));
		}

		std::optional<std::size_t> TrackOf(const Data& a_data, std::string_view a_bone)
		{
			for (std::size_t t = 0; t < a_data.bones.size(); ++t) {
				if (a_data.bones[t] == a_bone) {
					return t;
				}
			}
			return std::nullopt;
		}

		NiPoint3 Rotate(const Quat& q, const NiPoint3& v)
		{
			// v + 2w (u x v) + 2 u x (u x v)
			const NiPoint3 u{ q.x, q.y, q.z };
			const NiPoint3 c = u.Cross(v) * 2.0f;
			return v + c * q.w + u.Cross(c);
		}

		// ---- the clip's steps: where its left foot passes the right one -------------------------------------------------

		constexpr float kBand = 0.2f;      // a foot has passed the other once it is this far ahead (share of the widest gap)
		constexpr float kMinGap = 10.0f;   // feet at least this far apart (units, at their widest) to read a step
		constexpr float kCatchUp = 0.45f;  // seconds the clip takes to come back in step after a correction
		constexpr float kMinPace = 0.35f;  // clip speed limits (x its own pace)
		constexpr float kMaxPace = 2.2f;

		constexpr std::array<const char*, 5> kLeftLeg{ "NPC COM [COM ]", "NPC Pelvis [Pelv]", "NPC L Thigh [LThg]", "NPC L Calf [LClf]", "NPC L Foot [Lft ]" };
		constexpr std::array<const char*, 5> kRightLeg{ "NPC COM [COM ]", "NPC Pelvis [Pelv]", "NPC R Thigh [RThg]", "NPC R Calf [RClf]", "NPC R Foot [Rft ]" };

		struct Steps
		{
			float phase{ 0.0f };      // share of the loop the clip is at (the master clip's loop)
			float period{ 0.0f };     // seconds per pair of your steps (0: not known)
			float sinceUp{ 1e3f };    // seconds since your left foot got ahead
			float sinceDown{ 1e3f };  // and your right one
			float widest{ 0.0f };     // your feet's widest gap lately
			float pending{ 0.0f };    // correction still to make (share of the loop)
			float pace{ 1.0f };       // x the clip's own speed, last frame
			int   side{ 0 };          // which foot is ahead now: 1 left, -1 right, 0 passing
			bool  locked{ false };    // in step with you
		};
		Steps steps;

		float Wrap(float a_x) { return a_x - std::round(a_x); }
		float Frac(float a_x) { return a_x - std::floor(a_x); }

		// how far the left foot is ahead of the right one in the clip (NPC Root space, along the facing)
		std::optional<float> ClipGap(const Data& a_data, std::size_t a_frame)
		{
			float ahead[2]{};
			for (int side = 0; side < 2; ++side) {
				NiPoint3 p{};
				Quat     r{};
				for (const auto* bone : side == 0 ? kLeftLeg : kRightLeg) {
					const auto track = TrackOf(a_data, bone);
					if (!track) {
						return std::nullopt;
					}
					const auto& key = a_data.frames[a_frame][*track];
					p += Rotate(r, key.t);
					r = Normalized(Mul(r, FromKey(key)));
				}
				ahead[side] = p.y;
			}
			return ahead[0] - ahead[1];
		}

		// the loop's last frame is made to meet its first: each bone's leftover turn (fingers up to a few degrees) is
		// spread over the loop, so it wraps around without a jump
		float CloseLoop(Anim& a_anim)
		{
			auto&      clip = a_anim.data;
			const auto i0 = FrameAt(clip, a_anim.info.loopStart);
			const auto i1 = FrameAt(clip, a_anim.info.loopEnd);
			if (i1 < i0 + 2) {
				return 0.0f;
			}
			float worst = 0.0f;
			for (std::size_t t = 0; t < clip.bones.size(); ++t) {
				const auto first = clip.frames[i0][t];
				const auto last = clip.frames[i1][t];
				const auto rest = Normalized(Mul(Conjugate(FromKey(last)), FromKey(first)));
				const auto move = first.t - last.t;
				if (Upper(clip.bones[t])) {
					worst = std::max(worst, 2.0f * std::acos(std::clamp(std::abs(rest.w), 0.0f, 1.0f)));
				}
				for (auto f = i0; f <= i1; ++f) {
					const float s = static_cast<float>(f - i0) / static_cast<float>(i1 - i0);
					auto&       key = clip.frames[f][t];
					SetKey(key, Normalized(Mul(FromKey(key), Slerp(Quat{}, rest, s))));
					key.t += move * s;
				}
			}
			return worst * 57.29578f;
		}

		// where in the loop the clip's left foot gets ahead of the right one, and the right one of the left
		void ReadGait(Anim& a_anim, const char* a_name)
		{
			auto& gait = a_anim.gait;
			gait = {};
			const auto i0 = FrameAt(a_anim.data, a_anim.info.loopStart);
			const auto i1 = FrameAt(a_anim.data, a_anim.info.loopEnd);
			std::vector<float> gaps;
			for (auto f = i0; f < i1; ++f) {
				const auto gap = ClipGap(a_anim.data, f);
				if (!gap) {
					logs::info("{} animation: no leg bones in it - it plays at your speed, not in step", a_name);
					return;
				}
				gaps.push_back(*gap);
			}
			const auto n = gaps.size();
			if (n < 8) {
				return;
			}
			float widest = 0.0f;
			for (const float g : gaps) {
				widest = std::max(widest, std::abs(g));
			}
			const float band = kBand * widest;
			int         ups = 0;
			int         downs = 0;
			for (std::size_t k = 0; k < n; ++k) {
				const float a = gaps[k];
				const float b = gaps[(k + 1) % n];
				if (a < band && b >= band) {
					++ups;
					gait.up = (static_cast<float>(k) + (band - a) / (b - a)) / static_cast<float>(n);
				}
				if (a > -band && b <= -band) {
					++downs;
					gait.down = (static_cast<float>(k) + (-band - a) / (b - a)) / static_cast<float>(n);
				}
			}
			gait.widest = widest;
			gait.known = widest >= kMinGap && ups == 1 && downs == 1;
			if (gait.known) {
				logs::info("{} animation: one pair of steps per loop (left foot ahead at {:.0f}%, right at {:.0f}%, feet up to {:.0f} apart): it plays in step with you",
					a_name, gait.up * 100.0f, gait.down * 100.0f, gait.widest);
			} else {
				logs::info("{} animation: its feet don't make one pair of steps per loop ({} / {}) - it plays at your speed, not in step", a_name, ups, downs);
			}
		}

		// where a clip is in its loop when the master clip is at steps.phase: the steps of both line up (left foot ahead
		// at the same moment, right foot ahead at the same moment)
		float PhaseOf(const Gait& a_gait)
		{
			const auto* master = Master();
			if (!master || !master->gait.known || !a_gait.known) {
				return steps.phase;
			}
			const auto& m = master->gait;
			const float half = Frac(m.down - m.up);
			const float own = Frac(a_gait.down - a_gait.up);
			if (half < 0.05f || half > 0.95f || own < 0.05f || own > 0.95f) {
				return Frac(steps.phase - m.up + a_gait.up);
			}
			const float s = Frac(steps.phase - m.up);
			const float c = s < half ? s / half * own : own + (s - half) / (1.0f - half) * (1.0f - own);
			return Frac(a_gait.up + c);
		}

		// ---- mirroring: left and right swapped ----------------------------------------------------------------------------

		// the vanilla skeleton's bind pose (from its skeleton.hkx): per bone the parent (-1: none) and the rotation from it (x, y, z, w)
		struct Rest
		{
			int   parent;
			float x, y, z, w;
		};
		constexpr std::array<Rest, 99> kVanillaRest{ {
			{ -1, 1.132469e-07f, -1.421086e-14f, 4.967385e-08f, 0.9999999f },  // NPC Root [Root]
			{ 0, -2.384186e-07f, 8.585452e-15f, 0.0f, 1.0f },  // x_NPC LookNode [Look]
			{ 0, -2.384186e-07f, 8.585452e-15f, 0.0f, 1.0f },  // x_NPC Translate [Pos ]
			{ 0, -2.384186e-07f, 8.585452e-15f, 0.0f, 1.0f },  // x_NPC Rotate [Rot ]
			{ 0, 0.0f, -1.694066e-21f, 0.0f, 1.0f },  // NPC COM [COM ]
			{ 4, -1.132469e-07f, 1.509904e-14f, -4.967385e-08f, 1.0f },  // NPC Pelvis [Pelv]
			{ 5, -0.01985251f, 0.9984142f, -0.0174705f, -0.04969761f },  // NPC L Thigh [LThg]
			{ 6, 0.06498091f, 0.0001896434f, 0.007631686f, 0.9978573f },  // NPC L Calf [LClf]
			{ 7, -0.528101f, 0.004659165f, -0.1333729f, 0.8386294f },  // NPC L Foot [Lft ]
			{ 5, 0.01985331f, 0.9984151f, -0.01746533f, 0.04968119f },  // NPC R Thigh [RThg]
			{ 9, 0.0649774f, -0.0001792126f, -0.007643745f, 0.9978575f },  // NPC R Calf [RClf]
			{ 10, -0.528097f, -0.00468953f, 0.1333709f, 0.8386321f },  // NPC R Foot [Rft ]
			{ 5, 0.704416f, 0.7044159f, 0.06162914f, 0.06162778f },  // SkirtRBone01
			{ 12, 0.04378117f, 2.235175e-07f, 6.193297e-08f, 0.9990411f },  // SkirtRBone02
			{ 13, 0.04345787f, -2.748607e-06f, -4.259464e-07f, 0.9990553f },  // SkirtRBone03
			{ 5, -0.704416f, 0.704416f, 0.0616291f, -0.06162782f },  // SkirtLBone01
			{ 15, -0.04378103f, 6.500632e-07f, 2.162997e-07f, -0.9990411f },  // SkirtLBone02
			{ 16, -0.04345774f, -2.508505e-06f, -1.603302e-07f, -0.9990552f },  // SkirtLBone03
			{ 5, 0.9973062f, 2.906457e-07f, -1.21781e-06f, 0.07335164f },  // SkirtBBone01
			{ 18, -1.78814e-07f, -1.75496e-08f, 1.996518e-08f, 1.0f },  // SkirtBBone02
			{ 19, -1.341105e-07f, -1.754935e-08f, 1.996511e-08f, 0.9999999f },  // SkirtBBone03
			{ 5, 3.311476e-06f, 0.9999076f, 0.01359391f, -9.239764e-06f },  // SkirtFBone01
			{ 21, 4.777689e-07f, -1.813533e-09f, -3.926558e-08f, 1.0f },  // SkirtFBone02
			{ 22, 4.833569e-07f, -1.814442e-09f, -3.926576e-08f, 1.0f },  // SkirtFBone03
			{ 4, -0.02179901f, -4.584524e-08f, -6.624228e-07f, 0.9997624f },  // NPC Spine [Spn0]
			{ 24, 0.07537398f, 2.651276e-08f, -4.536924e-08f, 0.9971554f },  // NPC Spine1 [Spn1]
			{ 25, -0.1203597f, -3.589855e-07f, -6.353001e-07f, 0.9927303f },  // NPC Spine2 [Spn2]
			{ 26, 0.062893f, -0.8039877f, 0.2794785f, 0.521095f },  // NPC L Clavicle [LClv]
			{ 27, 0.3181664f, 0.3607633f, 0.08238692f, -0.87283f },  // NPC L UpperArm [LUar]
			{ 28, -0.2177429f, -5.960466e-08f, -2.514571e-08f, 0.9760062f },  // NPC L Forearm [LLar]
			{ 26, 0.06288788f, 0.8039878f, -0.2794763f, 0.5210966f },  // NPC R Clavicle [RClv]
			{ 30, -0.318165f, 0.3607648f, 0.08238935f, 0.8728297f },  // NPC R UpperArm [RUar]
			{ 31, -0.2178958f, -2.577902e-06f, 7.250278e-05f, 0.9759721f },  // NPC R Forearm [RLar]
			{ 0, 0.0f, 0.0f, 0.0f, 1.0f },  // AnimObjectA
			{ 0, 0.0f, 0.0f, 0.0f, 1.0f },  // AnimObjectB
			{ 26, -0.02913255f, -0.0001701271f, -0.005292647f, 0.9995615f },  // NPC Neck [Neck]
			{ 35, 0.09552343f, 0.000445992f, -6.299233e-05f, 0.995427f },  // NPC Head [Head]
			{ 36, 0.0004727267f, 0.0005875741f, 0.005301991f, 0.9999856f },  // NPCEyeBone
			{ 29, 0.03178246f, -0.04282107f, -0.6814374f, 0.7299311f },  // NPC L Hand [LHnd]
			{ 32, 0.03178237f, 0.04282104f, 0.6814373f, 0.7299311f },  // NPC R Hand [RHnd]
			{ 38, 0.5792278f, -0.5792279f, 0.4055799f, 0.4055799f },  // AnimObjectL
			{ 39, -0.4999999f, -0.4999999f, 0.5f, -0.5f },  // AnimObjectR
			{ 38, 0.5792279f, -0.5792279f, 0.4055798f, 0.4055797f },  // Shield
			{ 39, -0.5f, -0.5000001f, 0.5f, -0.5f },  // Weapon
			{ 27, -0.08998515f, 0.6759853f, -0.3260154f, 0.6547216f },  // NPC L Pauldron
			{ 30, -0.08997959f, -0.6759855f, 0.3260141f, 0.6547228f },  // NPC R Pauldron
			{ 24, 0.02179889f, 4.681164e-08f, 6.127582e-07f, 0.9997624f },  // MagicEffectsNode
			{ 38, -1.303852e-08f, 5.587936e-09f, 6.705523e-08f, 1.0f },  // NPC L MagicNode [LMag]
			{ 39, -3.911556e-08f, -9.313228e-09f, 5.494805e-08f, 1.0f },  // NPC R MagicNode [RMag]
			{ 36, 7.566997e-10f, 0.0f, 4.656613e-10f, 1.0f },  // NPC Head MagicNode [Hmag]
			{ 8, -0.2949466f, -0.001667753f, -0.0005148911f, 0.9555122f },  // NPC L Toe0 [LToe]
			{ 11, -0.2949466f, 0.001667753f, 0.0005149245f, 0.9555121f },  // NPC R Toe0 [RToe]
			{ 29, -0.7067027f, -0.02392428f, -0.7067011f, 0.02392525f },  // NPC L ForearmTwist1 [LLt1]
			{ 29, -0.7064207f, -0.0311688f, -0.7064183f, 0.03116944f },  // NPC L ForearmTwist2 [LLt2]
			{ 28, -0.7071066f, -5.774201e-08f, -0.7071069f, 8.242207e-08f },  // NPC L UpperarmTwist1 [LUt1]
			{ 54, -2.719462e-07f, -1.498265e-07f, -5.587936e-09f, 0.9999999f },  // NPC L UpperarmTwist2 [LUt2]
			{ 32, -0.02392727f, -0.7066945f, -0.02392309f, 0.7067092f },  // NPC R ForearmTwist1 [RLt1]
			{ 32, -0.02937733f, -0.7064966f, -0.02937495f, 0.706496f },  // NPC R ForearmTwist2 [RLt2]
			{ 31, -0.004212196f, -0.707094f, -0.00421225f, 0.7070946f },  // NPC R UpperarmTwist1 [RUt1]
			{ 58, 3.564358e-05f, -8.940698e-08f, 8.381904e-09f, 1.0f },  // NPC R UpperarmTwist2 [RUt2]
			{ 26, 0.1481973f, -0.7253567f, 0.6550218f, 0.1511338f },  // Quiver
			{ 5, 0.5903675f, -0.4359518f, -0.1895025f, 0.6523044f },  // WeaponAxe
			{ 26, -0.6770583f, 0.1266984f, 0.1304044f, 0.7131158f },  // WeaponBack
			{ 26, 0.09755662f, -0.6875465f, 0.6794568f, 0.2368562f },  // WeaponBow
			{ 5, 0.3952891f, -0.6237217f, 0.6515477f, -0.1737907f },  // WeaponDagger
			{ 5, 0.5968861f, 0.4364643f, -0.5526814f, -0.3844075f },  // WeaponMace
			{ 5, 0.6827374f, -0.3728385f, 0.5715958f, -0.2610351f },  // WeaponSword
			{ 38, 0.06051923f, -0.3903558f, 0.5313962f, 0.749385f },  // NPC L Finger00 [LF00]
			{ 67, 0.1649663f, 0.07737752f, -0.01298301f, 0.9831735f },  // NPC L Finger01 [LF01]
			{ 68, 0.04364473f, 0.02440887f, -0.001066687f, 0.9987484f },  // NPC L Finger02 [LF02]
			{ 38, 0.2290974f, -0.009852425f, -0.05582659f, 0.9717513f },  // NPC L Finger10 [LF10]
			{ 70, 0.1330158f, -1.043082e-07f, -1.005829e-07f, 0.9911138f },  // NPC L Finger11 [LF11]
			{ 71, 0.1281235f, 2.980233e-08f, -2.421439e-08f, 0.9917582f },  // NPC L Finger12 [LF12]
			{ 38, 0.251772f, 0.01508923f, -0.09250493f, 0.9632372f },  // NPC L Finger20 [LF20]
			{ 73, 0.1469669f, -1.490116e-08f, -5.215408e-08f, 0.9891415f },  // NPC L Finger21 [LF21]
			{ 74, 0.1468934f, 0.0f, 5.774201e-08f, 0.9891523f },  // NPC L Finger22 [LF22]
			{ 38, -0.2713769f, -0.0560535f, 0.1707024f, -0.9455544f },  // NPC L Finger30 [LF30]
			{ 76, 0.1625794f, -4.470349e-08f, 2.04891e-08f, 0.9866954f },  // NPC L Finger31 [LF31]
			{ 77, 0.1091153f, 0.0f, -2.607704e-08f, 0.994029f },  // NPC L Finger32 [LF32]
			{ 38, -0.2322021f, -0.08831584f, 0.2138377f, -0.9447517f },  // NPC L Finger40 [LF40]
			{ 79, 0.1538413f, -2.980233e-08f, 1.21072e-08f, 0.9880955f },  // NPC L Finger41 [LF41]
			{ 80, 0.2196699f, 5.960466e-08f, 6.891788e-08f, 0.9755742f },  // NPC L Finger42 [LF42]
			{ 39, 0.06051922f, 0.3903558f, -0.5313962f, 0.749385f },  // NPC R Finger00 [RF00]
			{ 82, 0.1649662f, -0.0773775f, 0.01298309f, 0.9831736f },  // NPC R Finger01 [RF01]
			{ 83, 0.04364485f, -0.0244089f, 0.001066696f, 0.9987483f },  // NPC R Finger02 [RF02]
			{ 39, 0.2290974f, 0.009852442f, 0.0558266f, 0.9717513f },  // NPC R Finger10 [RF10]
			{ 85, 0.1330158f, 8.940699e-08f, 1.266599e-07f, 0.9911139f },  // NPC R Finger11 [RF11]
			{ 86, 0.1281234f, -8.940699e-08f, -3.119931e-08f, 0.9917582f },  // NPC R Finger12 [RF12]
			{ 39, 0.251772f, -0.01508929f, 0.09250505f, 0.9632372f },  // NPC R Finger20 [RF20]
			{ 88, 0.1469668f, 0.0f, 1.862646e-08f, 0.9891414f },  // NPC R Finger21 [RF21]
			{ 89, 0.1468934f, 0.0f, -6.984921e-08f, 0.9891524f },  // NPC R Finger22 [RF22]
			{ 39, 0.2713769f, -0.05605353f, 0.1707026f, 0.9455545f },  // NPC R Finger30 [RF30]
			{ 91, 0.1625795f, 4.470349e-08f, -8.661301e-08f, 0.9866955f },  // NPC R Finger31 [RF31]
			{ 92, 0.1091153f, 2.980233e-08f, 1.080334e-07f, 0.994029f },  // NPC R Finger32 [RF32]
			{ 39, 0.2322022f, -0.08831582f, 0.2138378f, 0.9447517f },  // NPC R Finger40 [RF40]
			{ 94, 0.1538412f, 1.490116e-08f, -1.396984e-08f, 0.9880956f },  // NPC R Finger41 [RF41]
			{ 95, 0.21967f, 2.980233e-08f, -5.587937e-08f, 0.9755743f },  // NPC R Finger42 [RF42]
			{ -1, 1.13505e-07f, -9.313227e-10f, 4.968206e-08f, 0.9999999f },  // Camera3rd [Cam3]
			{ 0, 0.0f, 8.585445e-15f, 0.0f, 1.0f },  // Camera Control
		} };

		// the bone on the other side ("NPC L Hand [LHnd]" <-> "NPC R Hand [RHnd]"); the middle ones are their own
		std::size_t MateOf(std::size_t a_bone)
		{
			constexpr std::array<std::pair<std::string_view, std::string_view>, 4> kSides{ { { "NPC L ", "NPC R " }, { "[L", "[R" }, { "SkirtL", "SkirtR" }, { "AnimObjectL", "AnimObjectR" } } };
			std::string name = kVanillaBones[a_bone];
			for (const auto& [l, r] : kSides) {
				if (const auto at = name.find(l); at != std::string::npos) {
					name.replace(at, l.size(), r);
				} else if (const auto at2 = name.find(r); at2 != std::string::npos) {
					name.replace(at2, r.size(), l);
				}
			}
			for (std::size_t b = 0; b < kVanillaBones.size(); ++b) {
				if (name == kVanillaBones[b]) {
					return b;
				}
			}
			return a_bone;
		}

		// the clip seen in a mirror at the body's middle (x -> -x in NPC Root space). Each bone takes the turn its mate
		// on the other side makes away from the bind pose (in NPC Root space), mirrored, on its own bind rotation:
		// G'(b) = S D(b') S G0(b), D(b') = G(b') G0(b')^-1; for a quaternion S D S is (x, -y, -z, w). Bones outside
		// the vanilla 99 keep their keys. Checked offline on the vanilla skeleton: the mirrored hands land on the
		// mirror image of the original ones (within 0.01 units).
		bool Mirror(Anim& a_anim)
		{
			constexpr std::size_t n = kVanillaBones.size();
			const auto&           clip = a_anim.data;
			std::array<int, n>         trackOf;
			std::array<std::size_t, n> mate;
			std::array<Quat, n>        rest;  // bind pose, NPC Root space
			trackOf.fill(-1);
			for (std::size_t b = 0; b < n; ++b) {
				const auto& r = kVanillaRest[b];
				if (r.parent >= static_cast<int>(b)) {
					return false;
				}
				const Quat local{ r.x, r.y, r.z, r.w };
				rest[b] = r.parent < 0 ? local : Normalized(Mul(rest[static_cast<std::size_t>(r.parent)], local));
				mate[b] = MateOf(b);
				if (const auto track = TrackOf(clip, kVanillaBones[b])) {
					trackOf[b] = static_cast<int>(*track);
				}
			}
			a_anim.mirrored = clip;
			std::array<Quat, n> pose;
			std::array<Quat, n> flipped;
			for (std::size_t f = 0; f < clip.frames.size(); ++f) {
				const auto& keys = clip.frames[f];
				for (std::size_t b = 0; b < n; ++b) {
					const auto& r = kVanillaRest[b];
					const Quat  local = trackOf[b] >= 0 ? FromKey(keys[static_cast<std::size_t>(trackOf[b])]) : Quat{ r.x, r.y, r.z, r.w };
					pose[b] = r.parent < 0 ? local : Normalized(Mul(pose[static_cast<std::size_t>(r.parent)], local));
				}
				for (std::size_t b = 0; b < n; ++b) {
					const auto d = Mul(pose[mate[b]], Conjugate(rest[mate[b]]));
					flipped[b] = Normalized(Mul(Quat{ d.x, -d.y, -d.z, d.w }, rest[b]));
				}
				auto& out = a_anim.mirrored.frames[f];
				for (std::size_t b = 0; b < n; ++b) {
					if (trackOf[b] < 0) {
						continue;
					}
					const int parent = kVanillaRest[b].parent;
					SetKey(out[static_cast<std::size_t>(trackOf[b])],
						parent < 0 ? flipped[b] : Normalized(Mul(Conjugate(flipped[static_cast<std::size_t>(parent)]), flipped[b])));
				}
			}
			return true;
		}

		// ---- the pose on the player ------------------------------------------------------------------------------------

		struct Joint
		{
			RE::NiPointer<RE::NiAVObject> node;
			std::array<int, kKinds>       track{ -1, -1 };  // its track in each clip (-1: not in it, the game's pose)
			bool                          left{ false };    // the left arm (a torch in that hand: left to the game)
			NiMatrix3                     base;             // what the game animated this frame
			NiMatrix3                     written;          // what we put there
			bool                          wrote{ false };
		};

		RE::NiPointer<RE::NiAVObject> root;
		RE::NiPointer<RE::NiAVObject> spine;  // NPC Spine [Spn0]: updated after posing (everything posed is below it)
		RE::NiPointer<RE::NiAVObject> npcRoot;
		RE::NiPointer<RE::NiAVObject> leftFoot;
		RE::NiPointer<RE::NiAVObject> rightFoot;
		std::vector<Joint>            joints;  // the upper body bones of all clips

		// The skeleton keeps its bones twice: as nodes, made only when something asks for them (as Bind does), and in a
		// flat list with a world transform of its own. Clothes and body parts put on before a bone had its node read the
		// list for as long as they are worn, so a pose set on the nodes alone never reaches them (twisted forearms, hands
		// left behind by the arms).
		RE::NiPointer<RE::BSFlattenedBoneTree> tree;
		std::vector<std::uint32_t>             treeBones;  // its entries from the spine up, parents first

		void BindTree(RE::NiAVObject* a_root)
		{
			for (auto* at = spine.get(); at && !tree; at = at->parent) {
				tree.reset(netimmerse_cast<RE::BSFlattenedBoneTree*>(at));
			}
			if (!tree) {
				RE::BSVisit::TraverseScenegraphObjects(a_root, [](RE::NiAVObject* a_object) {
					tree.reset(netimmerse_cast<RE::BSFlattenedBoneTree*>(a_object));
					return tree ? RE::BSVisit::BSVisitControl::kStop : RE::BSVisit::BSVisitControl::kContinue;
				});
			}
			if (!tree) {
				logs::debug("walk-through animation: the skeleton has no bone list, only nodes");
				return;
			}
			const auto& data = tree->GetRuntimeData();
			if (!data.boneEntries || !spine) {
				return;
			}
			std::vector<bool> posed(data.numBones, false);
			for (std::uint32_t i = 0; i < data.numBones; ++i) {
				const auto& bone = data.boneEntries[i];
				const auto  parent = static_cast<std::uint32_t>(std::max<int>(bone.parentIndex, 0));
				const bool  below = bone.parentIndex >= 0 && parent < i && posed[parent];
				if (below || bone.node == spine.get() || bone.nodeName == spine->name) {
					posed[i] = true;
					treeBones.push_back(i);
				}
			}
			logs::debug("walk-through animation: {} of the {} bones in the skeleton's list follow the pose", treeBones.size(), data.numBones);
		}

		// the pose on the nodes, into the skeleton's own list
		void SyncTree()
		{
			if (!tree) {
				return;
			}
			const auto& data = tree->GetRuntimeData();
			for (const auto i : treeBones) {
				if (!data.boneEntries || i >= data.numBones) {
					return;
				}
				auto& bone = data.boneEntries[i];
				if (bone.node) {
					bone.world = bone.node->world;
				} else if (bone.parentIndex >= 0) {
					bone.world = data.boneEntries[bone.parentIndex].world * bone.local;
				}
			}
		}

		bool Same(const NiMatrix3& a, const NiMatrix3& b)
		{
			for (int r = 0; r < 3; ++r) {
				for (int c = 0; c < 3; ++c) {
					if (std::abs(a.entry[r][c] - b.entry[r][c]) > 1e-5f) {
						return false;
					}
				}
			}
			return true;
		}

		void Bind(RE::NiAVObject* a_root)
		{
			Release();
			root.reset(a_root);
			spine.reset(a_root->GetObjectByName("NPC Spine [Spn0]"));
			npcRoot.reset(a_root->GetObjectByName("NPC Root [Root]"));
			leftFoot.reset(a_root->GetObjectByName("NPC L Foot [Lft ]"));
			rightFoot.reset(a_root->GetObjectByName("NPC R Foot [Rft ]"));
			std::vector<std::string> names;
			for (std::size_t k = 0; k < anims.size(); ++k) {
				const auto& bones = anims[k].data.bones;
				for (std::size_t t = 0; t < bones.size(); ++t) {
					if (!Upper(bones[t])) {
						continue;
					}
					auto at = std::ranges::find(names, bones[t]);
					if (at == names.end()) {
						names.push_back(bones[t]);
						joints.emplace_back();
						at = names.end() - 1;
					}
					joints[static_cast<std::size_t>(at - names.begin())].track[k] = static_cast<int>(t);
				}
			}
			int found = 0;
			for (std::size_t j = 0; j < joints.size(); ++j) {
				if (auto* node = a_root->GetObjectByName(RE::BSFixedString(names[j].c_str()))) {
					joints[j].node.reset(node);
					joints[j].left = names[j].starts_with("NPC L ");  // every left upper body bone is the left arm
					++found;
				}
			}
			std::erase_if(joints, [](const Joint& a_joint) { return !a_joint.node; });
			BindTree(a_root);
			logs::debug("walk-through animation: {} of {} upper body bones found on the skeleton; feet {}", found, names.size(),
				npcRoot && leftFoot && rightFoot ? "found" : "NOT found (plays at your speed)");
		}

		// a_node's position in NPC Root space, from the local transforms (the pose the game gave it this frame)
		std::optional<NiPoint3> InRoot(RE::NiAVObject* a_node)
		{
			NiPoint3 p = a_node->local.translate;
			for (auto* q = a_node->parent; q != npcRoot.get(); q = q->parent) {
				if (!q) {
					return std::nullopt;
				}
				p = q->local.rotate * (p * q->local.scale) + q->local.translate;
			}
			return p;
		}
	}

	void Load()
	{
		Release();
		steps = {};
		for (std::size_t k = 0; k < anims.size(); ++k) {
			auto&      anim = anims[k];
			const auto path = kPaths[k];
			anim = {};
			try {
				Read(path, anim.data, anim.info);
				anim.info.bones = static_cast<int>(std::ranges::count_if(anim.data.bones, [](const std::string& a_name) { return Upper(a_name); }));
				if (anim.data.frames.size() < 2) {
					throw Error("fewer than 2 frames");
				}
				logs::info("{} animation {}: {}, {:.2f} s, {} tracks ({} upper body bones), loop {:.2f}-{:.2f} s{}", Name(k), path,
					anim.info.format, anim.info.duration, anim.info.tracks, anim.info.bones, anim.info.loopStart, anim.info.loopEnd,
					anim.info.marked ? "" : " (no LoopStart / LoopEnd markers: the whole clip)");
				const float seam = CloseLoop(anim);
				logs::info("{} animation: loop end met its start (largest leftover turn {:.1f} deg, spread over the loop)", Name(k), seam);
				ReadGait(anim, Name(k));
				if (k == kBranches) {
					if (Mirror(anim)) {
						logs::info("branches animation: mirrored copy made (the other arm up, for branches on your right)");
					} else {
						logs::warn("branches animation: no mirrored copy (bind pose table out of order) - the same arm always goes up");
					}
				}
			} catch (const std::exception& e) {
				anim = {};
				logs::warn("{} animation {}: {}", Name(k), path, e.what());
			}
		}
		if (!Ready()) {
			logs::warn("no walk-through animation loaded - walking through bushes plays no animation");
		} else if (!anims[kBranches].Loaded() || !anims[kPlants].Loaded()) {
			logs::info("only the {} animation loaded: it plays for all foliage", anims[kBranches].Loaded() ? "branches" : "plants");
		}
	}

	bool Ready() { return Master() != nullptr; }

	float LoopLength()
	{
		const auto* master = Master();
		return master ? master->Loop() : 1.0f;
	}

	void Step(RE::NiAVObject* a_root, float a_dt, float a_paceFallback, float a_shown)
	{
		const auto* master = Master();
		if (!a_root || !master) {
			return;
		}
		const auto& gait = master->gait;
		if (a_root != root.get()) {
			Bind(a_root);
		}
		const float dt = std::clamp(a_dt, 0.0f, 0.1f);
		if (dt <= 0.0f) {
			return;
		}
		steps.sinceUp += dt;
		steps.sinceDown += dt;

		// your step now: how far your left foot is ahead of the right one. Each time one gets clearly ahead, the clip
		// should be where its own foot does the same; the time between two such moments is how fast you step.
		if (gait.known && npcRoot && leftFoot && rightFoot) {
			const auto l = InRoot(leftFoot.get());
			const auto r = InRoot(rightFoot.get());
			if (l && r) {
				const float gap = l->y - r->y;
				steps.widest = std::max(std::abs(gap), steps.widest * std::exp(-dt / 2.0f));
				const float band = std::max(2.0f, kBand * steps.widest);
				const int   side = gap > band ? 1 : gap < -band ? -1 : 0;
				if (side != 0 && side != steps.side) {
					if (steps.side != 0 && steps.widest >= kMinGap) {
						const bool up = side > 0;
						float&     since = up ? steps.sinceUp : steps.sinceDown;
						if (since >= 0.25f && since <= 3.0f) {
							steps.period = steps.period > 0.0f ? steps.period + (since - steps.period) * 0.5f : since;
						}
						since = 0.0f;
						const float target = up ? gait.up : gait.down;
						if (a_shown < 0.05f) {
							steps.phase = target;  // nothing on the body yet: straight into step
							steps.pending = 0.0f;
						} else {
							steps.pending = Wrap(target - steps.phase);  // caught up over the next moments
						}
						steps.locked = true;
					}
					steps.side = side;
				}
			}
		}
		if (steps.locked && std::min(steps.sinceUp, steps.sinceDown) > std::max(1.5f, steps.period * 1.25f)) {
			steps.locked = false;  // no steps lately (stopped, strafing, turning on the spot)
			steps.period = 0.0f;
			steps.pending = 0.0f;
		}

		const float loop = master->Loop();
		const float pace = std::clamp(steps.locked && steps.period > 0.0f ? loop / steps.period : a_paceFallback, kMinPace, kMaxPace);
		const float base = pace * dt / loop;
		const float want = base + steps.pending * (1.0f - std::exp(-dt / kCatchUp));
		const float advance = std::clamp(want, base * 0.6f, base * 1.5f);  // never backwards, never a hurry
		steps.pending -= advance - base;
		steps.phase = Frac(steps.phase + advance);
		steps.pace = pace;
	}

	void ResetSteps()
	{
		steps = {};
	}

	void Apply(RE::NiAVObject* a_root, float a_weight, bool a_leftArm, const Mix& a_mix)
	{
		if (!a_root || !Ready()) {
			return;
		}
		if (a_root != root.get()) {
			Bind(a_root);
		}

		// the shares, a missing clip's going to the other one
		const auto& branches = anims[kBranches];
		const auto& plants = anims[kPlants];
		float       asMade = std::max(a_mix.branches, 0.0f);
		float       mirrored = std::max(a_mix.mirrored, 0.0f);
		float       bushes = std::max(a_mix.plants, 0.0f);
		if (!branches.Loaded()) {
			bushes += asMade + mirrored;
			asMade = mirrored = 0.0f;
		} else if (branches.mirrored.frames.empty()) {
			asMade += mirrored;
			mirrored = 0.0f;
		}
		if (!plants.Loaded()) {
			asMade += bushes;
			bushes = 0.0f;
		}
		const float total = asMade + mirrored + bushes;
		if (total <= 1e-4f) {
			(plants.Loaded() ? bushes : asMade) = 1.0f;
		}
		struct Source
		{
			const Data* data;
			std::size_t kind;
			float       share;
			float       time;
		};
		const float                 sum = std::max(total, 1e-4f);
		const std::array<Source, 3> sources{ {
			{ &branches.mirrored, kBranches, total > 1e-4f ? mirrored / sum : 0.0f, branches.info.loopStart + PhaseOf(branches.MirroredGait()) * branches.Loop() },
			{ &branches.data, kBranches, total > 1e-4f ? asMade / sum : asMade, branches.info.loopStart + PhaseOf(branches.gait) * branches.Loop() },
			{ &plants.data, kPlants, total > 1e-4f ? bushes / sum : bushes, plants.info.loopStart + PhaseOf(plants.gait) * plants.Loop() },
		} };

		const float weight = std::clamp(a_weight, 0.0f, 1.0f);
		bool        changed = false;
		for (auto& joint : joints) {
			// the game animates every frame; a bone it left as we wrote it goes back to its own pose first
			if (joint.wrote && Same(joint.node->local.rotate, joint.written)) {
				joint.node->local.rotate = joint.base;
			} else {
				joint.base = joint.node->local.rotate;
			}
			joint.wrote = false;
			if (weight <= 0.0f || (joint.left && !a_leftArm)) {
				continue;
			}
			const auto game = FromMatrix(joint.base);
			Quat       pose = game;
			float      taken = 0.0f;
			for (const auto& source : sources) {
				if (source.share <= 1e-4f) {
					continue;
				}
				const int  track = joint.track[source.kind];
				const auto q = track >= 0 ? Sample(*source.data, source.time, static_cast<std::size_t>(track)) : game;
				taken += source.share;
				pose = taken <= source.share ? q : Slerp(pose, q, source.share / taken);
			}
			joint.node->local.rotate = ToMatrix(weight >= 1.0f ? pose : Slerp(game, pose, weight));
			joint.written = joint.node->local.rotate;
			joint.wrote = true;
			changed = true;
		}
		if (changed) {
			RE::NiUpdateData context{};
			(spine ? spine.get() : a_root)->Update(context);
			SyncTree();
		}
	}

	void Release()
	{
		bool changed = false;
		for (auto& joint : joints) {
			if (joint.node && joint.wrote && Same(joint.node->local.rotate, joint.written)) {
				joint.node->local.rotate = joint.base;
				changed = true;
			}
		}
		if (changed && root) {
			RE::NiUpdateData context{};
			(spine ? spine.get() : root.get())->Update(context);
			SyncTree();
		}
		tree.reset();
		treeBones.clear();
		joints.clear();
		spine.reset();
		npcRoot.reset();
		leftFoot.reset();
		rightFoot.reset();
		root.reset();
	}

	std::string StepInfo()
	{
		const auto* master = Master();
		if (!master || !master->gait.known) {
			return std::format("clip at {:.0f}%, x{:.2f} (by your speed)", steps.phase * 100.0f, steps.pace);
		}
		if (!steps.locked) {
			return std::format("clip at {:.0f}%, x{:.2f} (your steps not read yet)", steps.phase * 100.0f, steps.pace);
		}
		return std::format("in step (a pair of steps every {:.2f} s), clip at {:.0f}%, x{:.2f}, catching up {:.0f}%", steps.period,
			steps.phase * 100.0f, steps.pace, steps.pending * 100.0f);
	}
}
