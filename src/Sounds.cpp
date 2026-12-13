#include "Sounds.h"

namespace Sounds
{
	namespace
	{
		constexpr RE::FormID kTemplate = 0x3F3A1;  // PHYGenericGrassLightLSD: physics sound category, small 3D falloff
		constexpr std::size_t kSoundCount = 2;

		struct SoundInfo
		{
			const char* files;      // Sound\fx\ResponsiveFoliage\<files>01.wav ...
			int         count;
			float       perSecond;  // all of this kind together, at most
		};
		constexpr std::array<SoundInfo, kSoundCount> kSounds{ {
			{ "Leaves", 6, 6.0f },
			{ "Branch", 2, 3.0f },
		} };
		constexpr float kHearing = 2500.0f;  // farther from the player: not played at all

		// one descriptor per file: we pick the file ourselves, never the same one twice in a row
		std::array<std::vector<RE::BSISoundDescriptor*>, kSoundCount> descriptors{};
		std::array<std::size_t, kSoundCount>                          last{ SIZE_MAX, SIZE_MAX };
		std::array<float, kSoundCount>                                tokens{ 2.0f, 2.0f };
		std::minstd_rand                                              rng{ 0x50ED };

		bool Same(const RE::BSResource::ID& a_a, const RE::BSResource::ID& a_b)
		{
			return a_a.file == a_b.file && a_a.dir == a_b.dir && std::memcmp(a_a.ext, a_b.ext, sizeof(a_a.ext)) == 0;
		}

		// How the game names a sound file in a resource id: the template's files were loaded from "fx\phy\...", so
		// try the prefixes the loader may have put before them and keep the one that gives the same id.
		std::string Prefix(const RE::BGSStandardSoundDef* a_template)
		{
			static constexpr std::array<const char*, 2> kFiles{ "fx\\phy\\generic\\grass\\light\\l\\PHY_Grass_Light_L_02.wav",
				"fx\\phy\\generic\\grass\\light\\l\\PHY_Grass_Light_L_01.wav" };
			static constexpr std::array<const char*, 4> kPrefixes{ "Sound\\", "Data\\Sound\\", "", "Data\\" };
			for (const auto& known : a_template->soundFiles) {
				for (const auto prefix : kPrefixes) {
					for (const auto file : kFiles) {
						RE::BSResource::ID id;
						id.GenerateFromPath(std::format("{}{}", prefix, file).c_str());
						if (Same(id, known)) {
							return prefix;
						}
					}
				}
			}
			logs::warn("sounds: couldn't tell how the game names sound files (trying 'Sound\\...')");
			return "Sound\\";
		}

		// a copy of the template's descriptor playing one of our files
		RE::BGSStandardSoundDef* MakeDefinition(const RE::BGSStandardSoundDef* a_template, const SoundInfo& a_kind, int a_file, const std::string& a_prefix)
		{
			const auto definition = static_cast<RE::BGSStandardSoundDef*>(RE::malloc(sizeof(RE::BGSStandardSoundDef)));
			if (!definition) {
				return nullptr;
			}
			std::memcpy(static_cast<void*>(definition), a_template, sizeof(RE::BGSStandardSoundDef));
			std::construct_at(&definition->soundFiles);  // its own list (the template keeps its files)
			definition->conditions = nullptr;
			definition->alternateSoundFormID = 0;
			definition->soundCharacteristics.staticAttenuation = 0;  // the template is turned down (grass steps): ours at full level
			definition->soundCharacteristics.frequencyVariance = std::max<std::uint8_t>(definition->soundCharacteristics.frequencyVariance, 10);
			RE::BSResource::ID id;
			id.GenerateFromPath(std::format("{}fx\\ResponsiveFoliage\\{}{:02}.wav", a_prefix, a_kind.files, a_file).c_str());
			definition->soundFiles.push_back(id);
			return definition;
		}
	}

	void Init()
	{
		const auto source = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(kTemplate);
		const auto templ = source ? skyrim_cast<RE::BGSStandardSoundDef*>(source->soundDescriptor) : nullptr;
		if (!templ) {
			logs::error("sounds: the vanilla sound to copy ({:08X}) isn't there: no sounds", kTemplate);
			return;
		}
		const auto prefix = Prefix(templ);
		const auto factory = RE::IFormFactory::GetConcreteFormFactoryByType<RE::BGSSoundDescriptorForm>();
		for (std::size_t k = 0; k < kSoundCount; ++k) {
			for (int file = 1; file <= kSounds[k].count; ++file) {
				const auto definition = MakeDefinition(templ, kSounds[k], file, prefix);
				if (!definition) {
					continue;
				}
				// a form of its own around it, like the game's own sounds (else the descriptor alone)
				const auto form = factory ? factory->Create() : nullptr;
				if (form) {
					form->soundDescriptor = definition;
					descriptors[k].push_back(form);
				} else {
					descriptors[k].push_back(definition);
				}
			}
		}
		logs::info("sounds: {} leaf and {} branch sounds ready (files named '{}fx\\ResponsiveFoliage\\...')", descriptors[0].size(), descriptors[1].size(), prefix);
	}

	void Play(Sound a_sound, const RE::NiPoint3& a_position, float a_volume)
	{
		const auto  k = static_cast<std::size_t>(a_sound);
		auto* const audio = RE::BSAudioManager::GetSingleton();
		auto* const player = RE::PlayerCharacter::GetSingleton();
		if (!audio || !player || descriptors[k].empty()) {
			return;
		}
		if (a_volume <= 0.01f || tokens[k] < 1.0f) {
			return;  // silent or too many at once
		}
		if (player->GetPosition().GetSquaredDistance(a_position) > kHearing * kHearing) {
			return;
		}
		// a random file, not the one played last
		const auto count = descriptors[k].size();
		auto       pick = std::uniform_int_distribution<std::size_t>(0, count - 1)(rng);
		if (count > 1 && pick == last[k]) {
			pick = (pick + 1 + std::uniform_int_distribution<std::size_t>(0, count - 2)(rng)) % count;
		}
		RE::BSSoundHandle handle;
		if (!audio->GetSoundHandle(handle, descriptors[k][pick]) || !handle.IsValid()) {
			return;
		}
		last[k] = pick;
		handle.SetPosition(a_position);
		handle.SetVolume(std::min(a_volume, 1.0f));
		if (handle.Play()) {
			tokens[k] -= 1.0f;
		}
	}

	void Update(float a_delta)
	{
		for (std::size_t k = 0; k < kSoundCount; ++k) {
			tokens[k] = std::min(tokens[k] + kSounds[k].perSecond * a_delta, 2.0f);
		}
	}
}
