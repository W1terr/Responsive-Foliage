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
#include "Perf.h"
#include "Settings.h"

namespace Menu
{
	namespace
	{
		using namespace ImGuiMCP;
		using Lang::F;
		using Lang::T;

		constexpr auto kSection = "Responsive Foliage";

		using Render = void(__stdcall*)();
		struct Page
		{
			const char* english;
			Render      render;
			std::string shown;  // the page's name in the sidebar now (it follows the language)
		};
		std::vector<Page> pages;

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

		void RenamePages()
		{
			for (auto& page : pages) {
				const std::string wanted = T(page.english);
				if (!page.shown.empty() && wanted != page.shown && RenameSection() &&
					RenameSection()(std::format("{}/{}", kSection, page.shown).c_str(), wanted.c_str())) {
					page.shown = wanted;
				}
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
					RenamePages();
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

		// ---- what the mod costs

		std::vector<std::string> PerfLines()
		{
			const auto p = Perf::Get();
			const auto s = Flora::GetStatus();
			const float share = p.frame > 0.0f ? 100.0f * p.average / p.frame : 0.0f;
			return {
				F("Responsive Foliage: {:.2f} ms per frame ({} of the frame), slowest {:.2f} ms", p.average, std::format("{:.1f}%", share), p.peak),
				F("Finding plants {:.2f}   Leaning {:.2f}   Branches {:.2f}   Snow and sounds {:.2f}", p.parts[Perf::kScan], p.parts[Perf::kPlants],
					p.parts[Perf::kBranches], p.parts[Perf::kEffects]),
				F("Near you: {}   Moving: {}   Parted: {}   Pushing: {}", s.nearby, s.bending, s.branches, s.movers),
			};
		}

		void PerfText()
		{
			for (const auto& line : PerfLines()) {
				TextDisabled("%s", line.c_str());
			}
		}

		// the readout on the screen while playing
		void __stdcall RenderHud()
		{
			if (!Perf::On()) {
				return;
			}
			auto* const io = GetIO();
			if (!io || io->DisplaySize.x <= 0.0f) {
				return;
			}
			const auto  lines = PerfLines();
			auto* const list = GetForegroundDrawList();
			const float size = GetFontSize();
			const float pad = size * 0.4f;
			float       width = 0.0f;
			for (const auto& line : lines) {
				width = std::max(width, CalcTextSize(line.c_str()).x);
			}
			const ImVec2 at{ io->DisplaySize.x * 0.01f, io->DisplaySize.y * 0.02f };
			ImDrawListManager::AddRectFilled(list, at, { at.x + width + 2.0f * pad, at.y + size * 1.25f * static_cast<float>(lines.size()) + 2.0f * pad },
				IM_COL32(0, 0, 0, 150), size * 0.3f, 0);
			for (std::size_t i = 0; i < lines.size(); ++i) {
				ImDrawListManager::AddText(list, { at.x + pad, at.y + pad + size * 1.25f * static_cast<float>(i) },
					i == 0 ? IM_COL32(255, 255, 255, 235) : IM_COL32(200, 200, 200, 220), lines[i].c_str());
			}
		}

		// ---- the plants around you

		bool Contains(const std::vector<std::string>& a_list, const std::string& a_key)
		{
			return !a_key.empty() && std::ranges::find(a_list, a_key) != a_list.end();
		}

		// what a plant is called: its name, else its Editor ID, else its model's file name
		std::string NameOf(const RE::TESForm* a_base)
		{
			if (!a_base) {
				return T("(not loaded)");
			}
			if (const char* name = a_base->GetName(); name && *name) {
				return name;
			}
			if (const char* edid = a_base->GetFormEditorID(); edid && *edid) {
				return edid;
			}
			if (const auto* model = a_base->As<RE::TESModel>(); model && model->GetModel()) {
				const std::string_view path = model->GetModel();
				return std::string(path.substr(path.find_last_of("\\/") == std::string_view::npos ? 0 : path.find_last_of("\\/") + 1));
			}
			return std::format("{:08X}", a_base->GetFormID());
		}

		// Editor ID, model, plugin: the row's tooltip
		std::string DetailsOf(const RE::TESForm* a_form, const std::string& a_key)
		{
			std::string out;
			if (!a_form) {
				return a_key;
			}
			const auto* base = a_form->As<RE::TESObjectREFR>() ? a_form->As<RE::TESObjectREFR>()->GetBaseObject() : a_form;
			if (const char* edid = base ? base->GetFormEditorID() : nullptr; edid && *edid) {
				out += edid;
			}
			if (const auto* model = base ? base->As<RE::TESModel>() : nullptr; model && model->GetModel()) {
				out += std::format("{}{}", out.empty() ? "" : "\n", model->GetModel());
			}
			out += std::format("{}{:08X}{}{}", out.empty() ? "" : "\n", a_form->GetFormID(), a_key.empty() ? "" : "  ", a_key);
			return out;
		}

		void __stdcall RenderNearby()
		{
			std::scoped_lock guard(Settings::Lock());
			auto&            s = Settings::Get();

			TextWrapped("%s", T("The plants nearest to you that the mod moves, as they were when you opened the menu. Ignore one plant, or every "
								"plant of the same object (the same model and record), and the mod leaves it alone. It takes effect when you "
								"close the menu."));
			Spacing();
			const auto plants = Flora::Nearby();
			if (plants.empty()) {
				TextDisabled("%s", T("No plants near you."));
			} else if (BeginTable("nearby", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_SizingStretchProp)) {
				TableSetupColumn("##plant", ImGuiTableColumnFlags_WidthStretch, 0.45f);
				TableSetupColumn("##distance", ImGuiTableColumnFlags_WidthStretch, 0.12f);
				TableSetupColumn("##buttons", ImGuiTableColumnFlags_WidthStretch, 0.43f);
				for (const auto& plant : plants) {
					const auto* const ref = RE::TESForm::LookupByID(plant.ref);
					const auto* const base = RE::TESForm::LookupByID(plant.base);
					const auto        refKey = Flora::KeyOf(ref);
					const auto        baseKey = Flora::KeyOf(base);
					PushID(static_cast<int>(plant.ref));
					TableNextColumn();
					AlignTextToFramePadding();
					Text("%s", NameOf(base).c_str());
					SetItemTooltip("%s\n%s", T(Settings::kKindNames[plant.kind]), DetailsOf(ref, refKey).c_str());
					TableNextColumn();
					AlignTextToFramePadding();
					TextDisabled("%.0f", plant.distance);
					TableNextColumn();
					const bool refIgnored = Contains(s.ignoredRefs, refKey);
					const bool baseIgnored = Contains(s.ignoredBases, baseKey);
					if (refIgnored || baseIgnored) {
						if (SmallButton(Id("Use again").c_str())) {
							std::erase(s.ignoredRefs, refKey);
							std::erase(s.ignoredBases, baseKey);
						}
						SetItemTooltip("%s", T(baseIgnored ? "Every plant of this object moves again." : "This plant moves again."));
					} else {
						BeginDisabled(refKey.empty());
						if (SmallButton(Id("Ignore this one").c_str())) {
							s.ignoredRefs.push_back(refKey);
						}
						EndDisabled();
						SetItemTooltip("%s", T("The mod leaves this one plant alone."));
						SameLine();
						BeginDisabled(baseKey.empty());
						if (SmallButton(Id("Ignore all like it").c_str())) {
							s.ignoredBases.push_back(baseKey);
						}
						EndDisabled();
						SetItemTooltip("%s", T("The mod leaves every plant of this object alone, everywhere."));
					}
					PopID();
				}
				EndTable();
			}

			// everything ignored, wherever it is
			if ((!s.ignoredRefs.empty() || !s.ignoredBases.empty()) && Section("Ignored plants")) {
				std::string remove;
				bool        isBase = false;
				auto row = [&](const std::string& a_key, bool a_base) {
					const auto* const form = Flora::FormOf(a_key);
					const auto* const ref = form ? form->As<RE::TESObjectREFR>() : nullptr;
					PushID(a_key.c_str());
					AlignTextToFramePadding();
					Text("%s", (a_base ? F("{} (every one)", NameOf(form)) : NameOf(ref ? ref->GetBaseObject() : form)).c_str());
					SetItemTooltip("%s", DetailsOf(form, a_key).c_str());
					SameLine();
					if (SmallButton(Id("Use again").c_str())) {
						remove = a_key;
						isBase = a_base;
					}
					PopID();
				};
				for (const auto& key : s.ignoredBases) {
					row(key, true);
				}
				for (const auto& key : s.ignoredRefs) {
					row(key, false);
				}
				if (!remove.empty()) {
					std::erase(isBase ? s.ignoredBases : s.ignoredRefs, remove);
				}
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

			if (Section("Walking through")) {
				if (BeginGrid("through")) {
					Box("Arms part the leaves", &s.pushAnimation,
						"Walking through tall bushes and low branches with your weapon put away, you hunch forward and part them, in step with your own walk: under branches and in bushes about as tall as you the arm on their side shields your face, in bushes around hip height your hands push them aside, and lower plants play nothing (Meshes\\ResponsiveFoliage\\Animations\\branches.hkx, plants.hkx, upper body only). Not while sneaking or sprinting.");
					float slowdown = s.slowdown * 100.0f;
					Slider("Slowdown", &slowdown, 0.0f, 30.0f, "%.0f%%", "How much slower you walk through tall bushes and low branches. 0: not at all.");
					s.slowdown = slowdown / 100.0f;
					float combat = s.combatSlowdown * 100.0f;
					Slider("Slowdown in a fight", &combat, 0.0f, 30.0f, "%.0f%%", "The same with your weapon or a spell out, or in combat.");
					s.combatSlowdown = combat / 100.0f;
					EndTable();
				}
			}

			if (Section("Swings, shouts, spells and arrows")) {
				if (BeginGrid("gusts")) {
					Box("Weapon swings", &s.swings,
						"Swinging a weapon (or a fist) next to plants makes them sway a little away from the swing and shakes a few leaves off. Yours and the nearest NPCs' and creatures'.");
					Box("Shouts", &s.shouts, "A shout makes the plants in front of the one shouting sway, farther than a swing. Yours, NPCs' and dragons'.");
					BeginDisabled(!s.swings && !s.shouts);
					Slider("Gust strength", &s.gustStrength, 0.0f, 3.0f, "%.2fx", "How far plants sway from a swing or a shout.");
					EndDisabled();
					Box("Spells", &s.spells,
						"A spell flying past or through plants pushes their branches aside for a moment, they whip back and a few leaves fly. Where it bursts or hits, plants around are blown away from it. Anyone's spells.");
					BeginDisabled(!s.spells);
					Slider("Spell strength", &s.spellStrength, 0.0f, 2.0f, "%.2fx", "How strongly spells move plants and branches.");
					EndDisabled();
					Box("Arrows", &s.arrows,
						"An arrow or bolt flying through plants pushes the branches near its flight aside for a moment and knocks a leaf or two off. Where it lands in a plant, a few leaves fly. Exploding bolts blow plants away like a spell. Anyone's arrows.");
					Box("Dragons", &s.dragons,
						"The wind of a dragon's wings blows the plants under it away while it takes off, hovers and lands (more the lower it flies), and a landing presses them down for a moment. Its fire or frost breath holds the branches it pours through pushed aside, and its shouts reach farther, down from the air too.");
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
				if (Checkbox(Id("Performance monitor").c_str(), &s.perfMonitor)) {
					Perf::SetOn(s.perfMonitor);
				}
				Tip("Shows in the top left corner of the screen how much time the mod takes each frame: on average over the last second, "
					"its slowest frame of the last 5 seconds, and what share of the whole frame that is.");
				if (s.perfMonitor) {
					PerfText();
				}
				Spacing();
				if (Button(Id("Reset to defaults").c_str())) {
					const auto language = s.language;
					auto       ignoredRefs = std::move(s.ignoredRefs);
					auto       ignoredBases = std::move(s.ignoredBases);
					s = Settings::Values{};
					s.language = language;  // the language and the ignored plants stay
					s.ignoredRefs = std::move(ignoredRefs);
					s.ignoredBases = std::move(ignoredBases);
					Perf::SetOn(s.perfMonitor);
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
		pages = { { "Settings", RenderSettings, {} }, { "Nearby plants", RenderNearby, {} } };
		for (auto& page : pages) {
			page.shown = T(page.english);
			SKSEMenuFramework::AddSectionItem(page.shown.c_str(), page.render);
		}
		SKSEMenuFramework::AddHudElement(RenderHud);
		SKSEMenuFramework::AddEvent(OnFrameworkEvent, 0.0f);
		logs::info("SKSE Menu Framework {} found, page added", SKSEMenuFramework::GetMenuFrameworkVersion());
	}
}
