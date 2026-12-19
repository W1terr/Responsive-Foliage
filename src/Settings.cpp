#include "Settings.h"

#include <nlohmann/json.hpp>

namespace Settings
{
	namespace
	{
		using json = nlohmann::json;

		constexpr int kVersion = 1;
		constexpr std::array<const char*, kKinds> kKindKeys{ "bushes", "trees", "plants", "harvestable", "other", "hanging", "ivy" };

		Values                     values;
		Values                     saved;
		std::mutex                 lock;
		std::atomic<std::uint32_t> revision{ 1 };

		template <class T>
		void Read(const json& a_obj, const char* a_key, T& a_value)
		{
			if (const auto it = a_obj.find(a_key); it != a_obj.end()) {
				try {
					a_value = it->get<T>();
				} catch (const std::exception& e) {
					logs::warn("settings: '{}' ignored ({})", a_key, e.what());
				}
			}
		}

		template <class F>
		void Fields(Values& a_v, F&& a_fn)
		{
			a_fn("enabled", a_v.enabled);
			a_fn("parting", a_v.parting);
			a_fn("partingWidth", a_v.partingWidth);
			a_fn("maxBranchPlants", a_v.maxBranchPlants);
			a_fn("particles", a_v.particles);
			a_fn("particleLife", a_v.particleLife);
			a_fn("particleSize", a_v.particleSize);
			a_fn("snow", a_v.snow);
			a_fn("sounds", a_v.sounds);
			a_fn("leafSounds", a_v.leafSounds);
			a_fn("branchSounds", a_v.branchSounds);
			a_fn("reach", a_v.reach);
			a_fn("movement", a_v.movement);
			a_fn("horse", a_v.horse);
			a_fn("npcs", a_v.npcs);
			a_fn("creatures", a_v.creatures);
			a_fn("maxActors", a_v.maxActors);
			a_fn("actorRange", a_v.actorRange);
			a_fn("deadBodies", a_v.deadBodies);
			a_fn("swings", a_v.swings);
			a_fn("shouts", a_v.shouts);
			a_fn("gustStrength", a_v.gustStrength);
			a_fn("spells", a_v.spells);
			a_fn("spellStrength", a_v.spellStrength);
			a_fn("arrows", a_v.arrows);
			a_fn("dragons", a_v.dragons);
			a_fn("pushAnimation", a_v.pushAnimation);
			a_fn("slowdown", a_v.slowdown);
			a_fn("combatSlowdown", a_v.combatSlowdown);
			a_fn("maxTreeHeight", a_v.maxTreeHeight);
			a_fn("bigTrees", a_v.bigTrees);
			a_fn("maxWidth", a_v.maxWidth);
			a_fn("debugLog", a_v.debugLog);
			a_fn("perfMonitor", a_v.perfMonitor);
			a_fn("ignoredRefs", a_v.ignoredRefs);
			a_fn("ignoredBases", a_v.ignoredBases);
			a_fn("language", a_v.language);
		}

		float Step(float a_value, float a_step, float a_min, float a_max)
		{
			return std::clamp(std::round(a_value / a_step) * a_step, a_min, a_max);
		}

		void Clamp(Values& a_v)
		{
			for (auto& k : a_v.kinds) {
				k.strength = Step(k.strength, 0.05f, 0.0f, 2.0f);
			}
			a_v.parting = Step(a_v.parting, 0.05f, 0.0f, 2.0f);
			a_v.partingWidth = Step(a_v.partingWidth, 0.05f, 0.6f, 2.0f);
			a_v.maxBranchPlants = std::clamp(a_v.maxBranchPlants, 1, 60);
			a_v.particles = Step(a_v.particles, 0.05f, 0.0f, 3.0f);
			a_v.particleLife = Step(a_v.particleLife, 0.1f, 1.0f, 8.0f);
			a_v.particleSize = Step(a_v.particleSize, 0.05f, 0.3f, 1.5f);
			a_v.snow = Step(a_v.snow, 0.05f, 0.0f, 3.0f);
			a_v.leafSounds = Step(a_v.leafSounds, 0.05f, 0.0f, 1.0f);
			a_v.branchSounds = Step(a_v.branchSounds, 0.05f, 0.0f, 1.0f);
			a_v.reach = Step(a_v.reach, 0.05f, 0.5f, 2.0f);
			a_v.movement = Step(a_v.movement, 0.05f, 0.0f, 2.0f);
			a_v.maxActors = std::clamp(a_v.maxActors, 0, 30);
			a_v.actorRange = Step(a_v.actorRange, 100.0f, 500.0f, 5000.0f);
			a_v.gustStrength = Step(a_v.gustStrength, 0.05f, 0.0f, 3.0f);
			a_v.spellStrength = Step(a_v.spellStrength, 0.05f, 0.0f, 2.0f);
			a_v.slowdown = Step(a_v.slowdown, 0.01f, 0.0f, 0.5f);
			a_v.combatSlowdown = Step(a_v.combatSlowdown, 0.01f, 0.0f, 0.5f);
			a_v.maxTreeHeight = Step(a_v.maxTreeHeight, 50.0f, 200.0f, 3000.0f);
			a_v.maxWidth = Step(a_v.maxWidth, 10.0f, 100.0f, 1000.0f);
		}

		// floats written as the menu shows them (0.35, not 0.3499999940395355)
		double Rounded(float a_value)
		{
			return std::round(static_cast<double>(a_value) * 1000.0) / 1000.0;
		}

		void ApplyLogLevel()
		{
			spdlog::set_level(values.debugLog ? spdlog::level::debug : spdlog::level::info);
			spdlog::flush_on(values.debugLog ? spdlog::level::debug : spdlog::level::info);
		}
	}

	// Data\SKSE\Plugins as the game sees it: from the game's own folder, not our DLL's path (under Mod Organizer the
	// DLL's path is its real mod folder, and a file written there would bypass the virtual Data folder and overwrite).
	std::filesystem::path Path()
	{
		static const std::filesystem::path path = [] {
			wchar_t    buffer[MAX_PATH]{};
			const auto game = GetModuleFileNameW(nullptr, buffer, MAX_PATH) > 0 ? std::filesystem::path(buffer).parent_path() :
			                                                                       std::filesystem::current_path();
			return game / "Data" / "SKSE" / "Plugins" / "ResponsiveFoliage_User.json";
		}();
		return path;
	}

	void Load()
	{
		std::scoped_lock guard(lock);
		const auto       path = Path();
		std::ifstream    file(path);
		if (!file) {
			logs::info("no settings file at {}, using defaults", path.string());
		} else {
			try {
				const auto root = json::parse(file);
				Fields(values, [&](const char* a_key, auto& a_value) { Read(root, a_key, a_value); });
				if (const auto kinds = root.find("kinds"); kinds != root.end() && kinds->is_object()) {
					for (std::size_t i = 0; i < kKinds; ++i) {
						if (const auto it = kinds->find(kKindKeys[i]); it != kinds->end() && it->is_object()) {
							Read(*it, "enabled", values.kinds[i].enabled);
							Read(*it, "strength", values.kinds[i].strength);
						}
					}
				}
				Clamp(values);
				logs::info("settings loaded from {}", path.string());
			} catch (const std::exception& e) {
				logs::error("settings file {} is broken ({}), using defaults", path.string(), e.what());
				values = {};
			}
		}
		saved = values;
		ApplyLogLevel();
		++revision;
	}

	void Save()
	{
		Clamp(values);
		ApplyLogLevel();
		if (values == saved) {
			return;
		}
		++revision;
		json root{ { "version", kVersion } };
		Fields(values, [&](const char* a_key, auto& a_value) {
			if constexpr (std::is_same_v<std::remove_cvref_t<decltype(a_value)>, float>) {
				root[a_key] = Rounded(a_value);
			} else {
				root[a_key] = a_value;
			}
		});
		auto kinds = json::object();
		for (std::size_t i = 0; i < kKinds; ++i) {
			kinds[kKindKeys[i]] = { { "enabled", values.kinds[i].enabled }, { "strength", Rounded(values.kinds[i].strength) } };
		}
		root["kinds"] = std::move(kinds);
		const auto      path = Path();
		std::error_code error;
		std::filesystem::create_directories(path.parent_path(), error);
		std::ofstream file(path, std::ios::trunc);
		if (!file) {
			logs::error("can't write {}", path.string());
			return;
		}
		file << root.dump(2);
		saved = values;
		logs::info("settings saved");
	}

	Values&       Get() { return values; }
	std::mutex&   Lock() { return lock; }
	std::uint32_t Revision() { return revision.load(); }

	Values Copy()
	{
		std::scoped_lock guard(lock);
		return values;
	}
}
