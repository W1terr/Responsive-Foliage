// SKSE Menu Framework 3 API (https://github.com/QTR-Modding/SKSE-Menu-Framework-3-API, LGPL-2.1).
// It pulls in windows.h, so only this file includes it.
#define _SILENCE_CXX17_CODECVT_HEADER_DEPRECATION_WARNING
#pragma warning(push, 0)
#include "SKSEMenuFramework.h"
#pragma warning(pop)
#undef GetObject
#undef PlaySound

#include "Menu.h"

#include "Flora.h"
#include "Lang.h"
#include "Settings.h"

namespace Menu
{
	namespace
	{
		using namespace ImGuiMCP;
		using Lang::F;
		using Lang::T;

		constexpr auto kSection = "Responsive Foliage";
		constexpr auto kPage = "Settings";

		std::string pageShown;  // the page's name in the sidebar now (it follows the language)

		constexpr std::array<const char*, Settings::kKinds> kKindHints{
			"Shrubs, bushes, thickets, juniper and snowberry bushes.",
			"Saplings and small trees (up to Tallest tree under Limits). They bend only a little, and only near the trunk.",
			"Ferns, flowers, reeds, tall weeds and other small plants.",
			"Plants you can pick: alchemy plants, wheat, crops.",
			"Flora the game files call trees that no word above names (modded plants with unusual names).",
			"Hanging moss, vines and roots. They swing from where they hang, away from whoever brushes past, and sway back.",
			"Ivy and flat vines growing on walls. Their leaves lift off the wall where someone brushes past and settle back.",
		};

		// translated label with a fixed ImGui id (it must not change with the language)
		std::string Id(const char* a_english)
		{
			return std::format("{}###{}", T(a_english), a_english);
		}

		void Tip(const char* a_english)
		{
			if (a_english && *a_english) {
				SetItemTooltip("%s", T(a_english));
			}
		}

		// one setting per row: label | control, the labels line up
		bool BeginGrid(const char* a_id)
		{
			if (!BeginTable(a_id, 2, ImGuiTableFlags_SizingStretchProp)) {
				return false;
			}
			TableSetupColumn("##label", ImGuiTableColumnFlags_WidthStretch, 0.45f);
			TableSetupColumn("##control", ImGuiTableColumnFlags_WidthStretch, 0.55f);
			return true;
		}

		void Label(const char* a_label, const char* a_hint)
		{
			TableNextColumn();
			AlignTextToFramePadding();
			Text("%s", T(a_label));
			Tip(a_hint);
			TableNextColumn();
			SetNextItemWidth(-FLT_MIN);
		}

		void Slider(const char* a_label, float* a_value, float a_min, float a_max, const char* a_format, const char* a_hint)
		{
			Label(a_label, a_hint);
			SliderFloat(std::format("##{}", a_label).c_str(), a_value, a_min, a_max, a_format);
			Tip(a_hint);
		}

		void Slider(const char* a_label, int* a_value, int a_min, int a_max, const char* a_hint)
		{
			Label(a_label, a_hint);
			SliderInt(std::format("##{}", a_label).c_str(), a_value, a_min, a_max);
			Tip(a_hint);
		}

		void Box(const char* a_label, bool* a_value, const char* a_hint)
		{
			Label(a_label, a_hint);
			Checkbox(std::format("##{}", a_label).c_str(), a_value);
			Tip(a_hint);
		}

		bool Section(const char* a_title, bool a_open = true)
		{
			Spacing();
			return CollapsingHeader(Id(a_title).c_str(), a_open ? ImGuiTreeNodeFlags_DefaultOpen : 0);
		}

		void Status()
		{
			const auto s = Flora::GetStatus();
			SameLine();
			TextDisabled("%s", F("Near you: {}   Moving: {}   Parted: {}   Pushing: {}", s.nearby, s.bending, s.branches, s.movers).c_str());
			std::string details = T("Plants someone could touch now, plants moving or springing back, plants with parted branches, "
									"and you, your horse, NPCs, creatures and bodies that push plants.");
			for (std::size_t i = 0; i < Settings::kKinds; ++i) {
				if (s.kinds[i] > 0) {
					details += std::format("\n{} x {}", s.kinds[i], T(Settings::kKindNames[i]));
				}
			}
			if (s.noCpuCopies) {
				details += '\n';
				details += T("Some plant meshes can't part their branches (no vertex copy in memory): they only lean.");
			}
			SetItemTooltip("%s", details.c_str());
		}

		// ---- the language

		using RenameSectionFunction = bool (*)(const char* a_path, const char* a_newName);

		// SKSE Menu Framework 3.8 renames sidebar entries (not in the API header)
		RenameSectionFunction RenameSection()
		{
			static const auto func = SKSEMenuFramework::Model::Internal::GetFunction<RenameSectionFunction>("RenameSection");
			return func;
		}

		void RenamePage()
		{
			const std::string wanted = T(kPage);
			if (!pageShown.empty() && wanted != pageShown && RenameSection() &&
				RenameSection()(std::format("{}/{}", kSection, pageShown).c_str(), wanted.c_str())) {
				pageShown = wanted;
			}
		}

		void LanguagePicker(Settings::Values& a_s)
		{
			if (!BeginGrid("language")) {
				return;
			}
			Label("Language", nullptr);
			const auto* current = a_s.language == "auto" ? T("Same as the game") : Lang::Current().name;
			if (BeginCombo("##Language", current)) {
				bool changed = false;
				if (Selectable(Id("Same as the game").c_str(), a_s.language == "auto")) {
					a_s.language = "auto";
					changed = true;
				}
				for (const auto& language : Lang::All()) {
					if (Selectable(language.name, a_s.language == language.id)) {
						a_s.language = language.id;
						changed = true;
					}
				}
				EndCombo();
				if (changed) {
					Lang::Set(a_s.language);
					RenamePage();
				}
			}
			EndTable();
			// without the right glyphs the framework draws "?" for every letter, so this is also shown in English
			if (const auto glyphs = Lang::Current().glyphs) {
				constexpr auto kGlyphHint = "If you see ? instead of letters: in SKSE Menu Framework open Options > Open Settings and set Character Glyphs to {}.";
				TextWrapped("%s", F(kGlyphHint, glyphs).c_str());
				TextDisabled("%s", std::vformat(kGlyphHint, std::make_format_args(glyphs)).c_str());
			}
		}

		// ---- the page

		void __stdcall RenderSettings()
		{
			std::scoped_lock guard(Settings::Lock());
			auto&            s = Settings::Get();

			LanguagePicker(s);
			Spacing();
			Checkbox(Id("Enabled").c_str(), &s.enabled);
			Tip("Bushes, young trees and small plants move away from you and others walking through them. Off: every plant stands as before.");
			Status();
			BeginDisabled(!s.enabled);

			if (Section("Plants")) {
				if (BeginGrid("plants")) {
					const auto leanFormat = std::format("{} %.2fx", T("Lean"));
					for (std::size_t i = 0; i < Settings::kKinds; ++i) {
						auto& kind = s.kinds[i];
						PushID(static_cast<int>(i));
						TableNextColumn();
						Checkbox(Id(Settings::kKindNames[i]).c_str(), &kind.enabled);
						Tip(kKindHints[i]);
						TableNextColumn();
						BeginDisabled(!kind.enabled);
						SetNextItemWidth(-FLT_MIN);
						SliderFloat("##lean", &kind.strength, 0.0f, 2.0f, leanFormat.c_str());
						Tip("How far this kind leans as a whole when someone stands in it.");
						EndDisabled();
						PopID();
					}
					Slider("Walking direction", &s.movement, 0.0f, 2.0f, "%.2fx", "How much plants are dragged along the way you walk. 0: they only move away from the body.");
					Slider("Detection size", &s.reach, 0.5f, 2.0f, "%.2fx", "How big the area around each plant is that someone has to step into (times the plant's size).");
					EndTable();
				}
			}

			if (Section("Branches")) {
				if (BeginGrid("branches")) {
					Slider("Branch parting", &s.parting, 0.0f, 2.0f, "%.2fx",
						"Branches and leaves near a body are pushed aside around it, in every direction at once, so a bush parts around your legs and closes behind you. 0: off (plants only lean).");
					BeginDisabled(s.parting <= 0.0f);
					Slider("Parted area", &s.partingWidth, 0.6f, 2.0f, "%.2fx", "How far around a body branches move aside (times the body's size).");
					Slider("Falling bits", &s.particles, 0.0f, 3.0f, "%.2fx",
						"Walking through a plant (or a swing or shout near it) knocks off small bits of it: copies of its own leaves, petals or needles, carried by the wind. 0: off.");
					BeginDisabled(s.particles <= 0.0f);
					const auto seconds = std::format("%.1f {}", T("s"));
					Slider("Bit lifetime", &s.particleLife, 1.0f, 8.0f, seconds.c_str(), "How long a knocked-off bit drifts before it is gone.");
					Slider("Bit size", &s.particleSize, 0.3f, 1.5f, "%.2fx", "Size of a bit, times the leaf or petal it comes from.");
					EndDisabled();
					Slider("Snow", &s.snow, 0.0f, 3.0f, "%.2fx", "Walking through snowy bushes and trees shakes a little snow powder off the branches you touch. 0: off.");
					Slider("Plants at once", &s.maxBranchPlants, 1, 60,
						"Plants whose branches part at the same time. Each gets its own copy of its mesh while it moves: more plants, more memory and CPU time. Plants over the limit still lean.");
					EndDisabled();
					EndTable();
				}
			}

			if (Section("Swings and shouts")) {
				if (BeginGrid("gusts")) {
					Box("Weapon swings", &s.swings,
						"Swinging a weapon (or a fist) next to plants makes them sway a little away from the swing and shakes a few leaves off. Yours and the nearest NPCs' and creatures'.");
					Box("Shouts", &s.shouts, "A shout makes the plants in front of the one shouting sway, farther than a swing. Yours, NPCs' and dragons'.");
					BeginDisabled(!s.swings && !s.shouts);
					Slider("Gust strength", &s.gustStrength, 0.0f, 3.0f, "%.2fx", "How far plants sway from a swing or a shout.");
					EndDisabled();
					EndTable();
				}
			}

			if (Section("Sounds")) {
				if (BeginGrid("sounds")) {
					Box("Play sounds", &s.sounds, "Leaf rustles and branch cracks when someone walks through plants. Off: the mod makes no sound at all.");
					Slider("Leaf rustle", &s.leafSounds, 0.0f, 1.0f, "%.2f",
						"Volume of the leaves rustling when someone walks through a plant (only while leaves really touch the body). 0: off.");
					Slider("Branch cracks", &s.branchSounds, 0.0f, 1.0f, "%.2f", "Volume of the twigs cracking now and then in bushes and young trees. 0: off.");
					EndTable();
				}
			}

			if (Section("Who pushes plants")) {
				if (BeginGrid("movers")) {
					Box("Your horse", &s.horse, "While you ride, your horse pushes plants (you on its back don't). You always do on foot.");
					Box("Dead bodies", &s.deadBodies, "Bodies lying in plants keep the branches under them pressed down (the nearest 8 within the NPC range).");
					Box("NPCs", &s.npcs, "People near you push plants.");
					Box("Creatures", &s.creatures, "Animals and monsters near you push plants.");
					BeginDisabled(!s.npcs && !s.creatures && !s.deadBodies);
					Slider("Most at once", &s.maxActors, 0, 30, "Only this many of the nearest NPCs and creatures push plants.");
					Slider("NPC range", &s.actorRange, 500.0f, 5000.0f, "%.0f", "NPCs, creatures and bodies farther than this from you (in game units) don't push plants.");
					EndDisabled();
					EndTable();
				}
			}

			if (Section("Limits", false)) {
				if (BeginGrid("limits")) {
					Slider("Tallest tree", &s.maxTreeHeight, 200.0f, 3000.0f, "%.0f", "Trees taller than this (in game units, a person is about 128) don't lean.");
					Slider("Widest plant", &s.maxWidth, 100.0f, 1000.0f, "%.0f", "Bushes and plants wider than this don't lean, they only part the branches you walk through (needs Branch parting).");
					Box("Big trees part low branches", &s.bigTrees, "Trees taller than the limit still move the branches you walk through, without leaning (needs Branch parting).");
					EndTable();
				}
			}

			EndDisabled();

			if (Section("Troubleshooting", false)) {
				Checkbox(Id("Detailed log").c_str(), &s.debugLog);
				Tip("Every object checked and what it was taken for, and the first plants bent, in Documents\\My Games\\Skyrim Special Edition\\SKSE\\ResponsiveFoliage.log.");
				SameLine(0.0f, 30.0f);
				if (Button(Id("Reset to defaults").c_str())) {
					const auto language = s.language;
					s = Settings::Values{};
					s.language = language;  // the language stays
				}
			}
		}

		void __stdcall OnFrameworkEvent(SKSEMenuFramework::Model::EventType a_type)
		{
			if (a_type == SKSEMenuFramework::Model::EventType::kCloseMenu) {
				std::scoped_lock guard(Settings::Lock());
				Settings::Save();
			}
		}
	}

	void Register()
	{
		Lang::Set(Settings::Copy().language);
		if (!SKSEMenuFramework::IsInstalled() || !GetMenuFrameworkModule()) {
			logs::info("SKSE Menu Framework is not installed: no menu (defaults are used, {} still works)", Settings::Path().filename().string());
			return;
		}
		SKSEMenuFramework::SetSection(kSection);
		pageShown = T(kPage);
		SKSEMenuFramework::AddSectionItem(pageShown.c_str(), RenderSettings);
		SKSEMenuFramework::AddEvent(OnFrameworkEvent, 0.0f);
		logs::info("SKSE Menu Framework {} found, page added", SKSEMenuFramework::GetMenuFrameworkVersion());
	}
}
