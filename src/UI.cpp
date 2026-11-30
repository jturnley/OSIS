// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "UI.h"

#include "Arousal.h"
#include "Exclusions.h"
#include "Experience.h"
#include "Openers.h"
#include "Body.h"
#include "Compat.h"
#include "Debug.h"
#include "Face/Engine.h"
#include "Face/PPA.h"
#include "Face/Output.h"
#include "LipSync.h"
#include "MoanVolume.h"
#include "OStimData.h"
#include "Hooks.h"
#include "Papyrus.h"
#include "SceneLimits.h"
#include "Scenes.h"
#include "Scheduler.h"
#include "Settings.h"
#include "Skin.h"
#if !OSIS_LITE
#	include "SceneLock.h"
#	include "Moans.h"
#	include "Voice.h"
#	include "VoiceModel.h"
#endif

namespace
{
	namespace ig = ImGuiMCP;

	// Widgets mark the page dirty; one Save button writes the files.
	bool g_dirty = false;
	bool g_saveFailed = false;  // the last Save could not be written back and verified
	std::vector<std::string> s_languageNames;    // per-frame scratch for the language combo
	std::vector<std::string> s_languageCodes;
	std::vector<const char*> s_languageItems;
	char g_newName[96] = {};
	char g_newRace[64] = {};

	const ig::ImVec4 kGood{ 0.4f, 0.9f, 0.4f, 1.0f };
	const ig::ImVec4 kBad{ 0.9f, 0.4f, 0.4f, 1.0f };
	const ig::ImVec4 kWarn{ 1.0f, 0.75f, 0.2f, 1.0f };

	// ---- widget helpers (call with Settings::lock held)
	void Tip(const char* tip)
	{
		if (tip && *tip) ig::SetItemTooltip("%s", tip);
	}

	void Check(const char* label, bool& v, const char* tip = nullptr)
	{
		if (ig::Checkbox(label, &v)) g_dirty = true;
		Tip(tip);
	}

	void SliderF(const char* label, float& v, float lo, float hi, const char* fmt = "%.2f", const char* tip = nullptr)
	{
		if (ig::SliderFloat(label, &v, lo, hi, fmt)) g_dirty = true;
		Tip(tip);
	}

	void SliderI(const char* label, int& v, int lo, int hi, const char* tip = nullptr)
	{
		if (ig::SliderInt(label, &v, lo, hi)) g_dirty = true;
		Tip(tip);
	}

	void ComboI(const char* label, int& v, const char* const items[], int count, const char* tip = nullptr)
	{
		if (ig::Combo(label, &v, items, count)) g_dirty = true;
		Tip(tip);
	}

	void Path(const char* label, std::string& v, const char* tip = nullptr)
	{
		char buf[260];
		strncpy_s(buf, v.c_str(), _TRUNCATE);
		if (ig::InputText(label, buf, sizeof(buf))) {
			v = buf;
			g_dirty = true;
		}
		Tip(tip);
	}

	// Translated view of a combo-item array; valid for the frame (the menu renders on one thread).
	const char* const* TrItems(const char* const* a_items, int a_count)
	{
		static std::vector<const char*> s_view;
		s_view.resize(static_cast<std::size_t>(a_count));
		for (int i = 0; i < a_count; ++i) s_view[i] = Tr(a_items[i]);
		return s_view.data();
	}

	// Label/value rows go in a two-column table sized to its contents, so the values start after
	// the widest label at any font size. (A fixed SameLine offset let long labels run into the
	// values at the in-game font size.)
	bool BeginRows(const char* id)
	{
		return ig::BeginTable(id, 2, ig::ImGuiTableFlags_SizingFixedFit);
	}

	void Row(const char* name, bool ok, const char* good = Tr("detected"), const char* bad = Tr("not found"))
	{
		ig::TableNextRow();
		ig::TableNextColumn();
		ig::Text("%s", name);
		ig::TableNextColumn();
		if (ok) ig::TextColored(kGood, "%s", good);
		else ig::TextColored(kBad, "%s", bad);
	}

	// Anything that touches the game runs as a task on the main thread.
	void OnGame(std::function<void()> fn) { SKSE::GetTaskInterface()->AddTask(std::move(fn)); }

	RE::Actor* CrosshairActor()
	{
		if (auto* pick = RE::CrosshairPickData::GetSingleton()) {
			if (auto ref = pick->GetActiveTarget().get()) {
				if (auto* a = ref->As<RE::Actor>()) return a;
			}
		}
		if (auto ref = RE::Console::GetSelectedRef()) return ref->As<RE::Actor>();
		return nullptr;
	}

	// What the test buttons act on. During a scene the crosshair is useless - OStim hides the HUD
	// and takes the camera - so fall back to the player's own scene. The partner is preferred over
	// the player, whose face you cannot see in third person anyway.
	RE::Actor* TestTarget()
	{
		if (auto* a = CrosshairActor()) return a;
		std::scoped_lock l(Scenes::Lock());
		auto* t = Scenes::PlayerThread();
		if (!t) return nullptr;
		auto* player = RE::PlayerCharacter::GetSingleton();
		RE::Actor* first = nullptr;
		for (auto& slot : t->slots) {
			auto* a = slot.Get();
			if (!a) continue;
			if (!first) first = a;
			if (a != player) return a;
		}
		return first;
	}

	// Every actor a test should touch. With a crosshair or console pick, just that one. In a
	// scene, everybody in it: the single-target version preferred the partner, so a test fired by
	// a male player landed on the female every time and looked like it did not work on males.
	std::vector<RE::Actor*> TestTargets()
	{
		std::vector<RE::Actor*> out;
		if (auto* a = CrosshairActor()) {
			out.push_back(a);
			return out;
		}
		std::scoped_lock l(Scenes::Lock());
		auto* t = Scenes::PlayerThread();
		if (!t) return out;
		for (auto& slot : t->slots) {
			if (auto* a = slot.Get()) out.push_back(a);
		}
		return out;
	}

	void SaveBar()
	{
		ig::Separator();
		if (g_saveFailed) {
			ig::TextColored(kBad, "%s", Tr("Save FAILED - the settings file could not be written or verified (see OSIS.log). Under MO2 the write may be going to a shadow copy, in which case the choice will not survive a restart."));
		}
		if (g_dirty) {
			ig::TextColored(kWarn, "%s", Tr("Unsaved changes"));
			ig::SameLine();
		}
		if (ig::Button(Tr("Save"))) {
			g_saveFailed = !Settings::Save();
			if (!g_saveFailed) g_dirty = false;
		}
		ig::SameLine();
		if (ig::Button(Tr("Reload from disk"))) {
			Settings::Load();
			Arousal::RequestClearAll();
			g_saveFailed = false;
			g_dirty = false;
		}
		ig::SameLine();
		ig::TextDisabled("%s", Tr("Changes apply immediately; Save makes them persist."));
	}

	// Auto, then every personality by id (kPersonalityIds). Submissive is in the full edition only.
#if OSIS_LITE
	constexpr const char* kPersonalities[] = { "Auto", "Balanced", "Stoic", "Vocal", "Shy", "Dominant", "Timid", "Wild", "Crazed" };
	constexpr int kPersonalityIds[] = { -1, 0, 1, 2, 3, 4, 5, 7, 8 };
#else
	constexpr const char* kPersonalities[] = { "Auto", "Balanced", "Stoic", "Vocal", "Shy", "Dominant", "Timid", "Submissive", "Wild", "Crazed" };
	constexpr int kPersonalityIds[] = { -1, 0, 1, 2, 3, 4, 5, 6, 7, 8 };
#endif
	constexpr int kPersonalityCount = static_cast<int>(sizeof(kPersonalities) / sizeof(kPersonalities[0]));

	int PersonalityIndex(int id)
	{
		id = Face::Engine::EditionPersonality(id);  // the lite edition shows a submissive as the timid it plays as
		for (int i = 0; i < kPersonalityCount; ++i) {
			if (kPersonalityIds[i] == id) return i;
		}
		return 0;
	}
	constexpr const char* kModes[] = { "Assist (OStim paints, OSED layers)", "Enhanced (stronger layer + headflow)", "Director (OSED owns the face)" };
	constexpr const char* kProfiles[] = { "Subtle", "Normal", "Expressive" };
	constexpr const char* kPresets[] = { "Recommended", "Subtle", "Cinematic", "Performance", "Minimal" };
	constexpr const char* kSources[] = { "Auto (OSL first)", "OSL Aroused", "SLO Aroused NG", "OStim excitement only" };
	constexpr const char* kAxes[] = { "X", "Y", "Z" };
	// A module's switch and whether it is running (or stood down for another mod). Settings::lock held.
	void ModuleRow(const char* name, bool& on, int compat, const char* tip)
	{
		ig::TableNextRow();
		ig::TableNextColumn();
		Check(name, on, tip);
		ig::TableNextColumn();
		const auto reason = compat >= 0 ? Compat::Reason(static_cast<Compat::Module>(compat)) : std::string{};
		if (!on) ig::TextDisabled(Tr("off"));
		else if (!reason.empty()) ig::TextColored(kWarn, "%s", reason.c_str());
		else ig::TextColored(kGood, Tr("on"));
	}

	constexpr const char* kBodySexes[] = { "Any body", "Female only", "Male only" };
	constexpr const char* kBodyTypes[] = { "Any body type", "CBBE / 3BA", "UBE" };
	constexpr const char* kTongueModes[] = { "Hold the jaw open, stop lip-sync", "Hold the jaw open, keep lip-syncing", "Ignore" };
	constexpr const char* kVoiceModes[] = { "Silent", "Breathing only", "Full (help, lines, scream)" };
	constexpr const char* kResponderModes[] = { "Nobody", "Guards", "Guards and allies" };
	constexpr const char* kDoms[] = { "Anticipation", "Pleasure", "Plateau", "Distress", "Climax", "Afterglow" };

	// ================================================================ pages
	void __stdcall RenderStatus()
	{
		ig::SeparatorText(Tr("Requirements"));
		if (BeginRows("requirements")) {
			Row("OStim Standalone", Face::Engine::OStimPresent());
			Row(Tr("OStim scene files"), OStimData::SceneCount() > 0, I18n::FmtTr("{} indexed", OStimData::SceneCount()).c_str(), Tr("none found"));
			Row("OSL Aroused", Arousal::HasOSL());
			Row("SLO Aroused NG", Arousal::HasSLO());
			Row(Tr("OBlush (face blush yields to it)"), Face::Engine::OBlushPresent());
			Row(Tr("Devious Devices (gag/blindfold faces)"), Face::Engine::DevicesPresent());
			Row(Tr("Ahegao Expressions (Faces stands down, face blush yields to it)"), Face::Engine::AhegaoPresent());
			Row(Tr("Dynamic Dialogue Framework (Lip-Sync leaves its spoken lines alone)"), Compat::DDFActive(), Tr("installed"), Tr("not installed"));
			Row("Overlay Distribution Framework", Compat::ODFActive(), Tr("installed (shares overlay slots)"), Tr("not installed"));
			ig::EndTable();
		}
		ig::TextDisabled("%s", Face::Engine::AhegaoStatus().c_str());

		const auto conflicts = Compat::Conflicts();
		if (!conflicts.empty()) {
			ig::SeparatorText(Tr("Old mods still active"));
			for (const auto& c : conflicts) ig::TextColored(kWarn, "%s", c.c_str());
			ig::TextWrapped(Tr("Disable these in your mod manager: the original OSED mods are replaced by this one, and the OSED Reborn <x> plugins are its Papyrus fallback, not an add-on."));
		}

		ig::SeparatorText(Tr("Scenes"));
		const auto threads = Scenes::Snapshot();
		if (threads.empty()) ig::TextDisabled(Tr("No OStim scene running."));
		for (const auto& t : threads) {
#if OSIS_LITE
			const char* tone = t.rough ? Tr("  [rough]") : "";
#else
			const char* tone = t.accepted ? Tr("  [rough, accepted by a submissive]")
			                              : (t.consent ? (t.rough ? Tr("  [rough, consensual]") : "") : (t.spell ? Tr("  [non-consent: spell]") : Tr("  [non-consent]")));
#endif
			ig::Text(Tr("Thread %d%s  scene %s  speed %d/%d  %.0fs%s%s%s"), t.id, t.player ? Tr(" (player)") : "", t.scene.empty() ? Tr("<starting>") : t.scene.c_str(),
				t.speed, t.maxSpeed, t.time, tone, t.orgasm ? Tr("  [climax]") : "", t.normal ? Tr("  [pre-animation]") : "");
			if (ig::BeginTable(std::format("actors{}", t.id).c_str(), 7, ig::ImGuiTableFlags_Borders | ig::ImGuiTableFlags_RowBg)) {
				for (const char* h : { Tr("Actor"), Tr("Excite"), Tr("State"), Tr("Personality"), Tr("Face"), Tr("Mouth"), Tr("Head") }) ig::TableSetupColumn(h);
				ig::TableHeadersRow();
				for (const auto& s : t.slots) {
					ig::TableNextRow();
					ig::TableNextColumn();
					ig::Text("%s%s", s.name.c_str(), s.painted ? "" : Tr(" (skipped)"));
					ig::TableNextColumn();
					ig::Text("%d (%d)", s.raw, s.enj);
					ig::TableNextColumn();
					ig::Text("%s", s.dom >= 0 && s.dom < 6 ? Tr(kDoms[s.dom]) : "?");
					ig::TableNextColumn();
					ig::Text("%s (%s)", Tr(s.arch), s.archSource.c_str());
					ig::TableNextColumn();
					ig::Text("%s", s.face.c_str());
					ig::TableNextColumn();
					ig::Text("%s", s.mouth.c_str());
					ig::TableNextColumn();
					ig::Text("%s", s.head.c_str());
				}
				ig::EndTable();
			}
		}

		ig::SeparatorText(Tr("Add-ons"));
		ig::Text(Tr("Body: %s"), Body::Status().c_str());
		ig::Text(Tr("Living Skin: %s"), Skin::Status().c_str());
		ig::TextWrapped(Tr("Lip-Sync: %s"), LipSync::Status().c_str());
		ig::TextWrapped(Tr("Scene limits: %s"), SceneLimits::Status().c_str());
#if !OSIS_LITE
		ig::TextWrapped(Tr("Scene lock: %s"), SceneLock::Status().c_str());
#endif
		ig::Text(Tr("Watcher: %s"), Face::Engine::WatcherStatus().c_str());
		ig::Text(Tr("Faces being written: %zu"), Face::Output::PaintedCount());

		ig::Spacing();
		if (ig::Button(Tr("Release all faces now"))) OnGame([]() {
			Face::Output::ReleaseAll(0.3f);
			Face::Engine::ClearStrayTongues();
			Face::Engine::RestorePersistedTakeovers();
		});
		ig::SetItemTooltip(Tr("Emergency reset: neutral faces, any tongue we put out taken back, and OStim's own face writer "
		                   "back on for everyone."));
		ig::SameLine();
		if (ig::Button(Tr("Clear body + skin effects"))) OnGame([]() {
			Body::ClearAll();
			Skin::ClearAll();
			Arousal::RequestClearAll();
		});
		ig::TextDisabled(Tr("Log: Documents/My Games/Skyrim Special Edition/SKSE/OSIS.log"));
	}

	void __stdcall RenderGeneral()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::General;
			ig::SeparatorText("OStim Standalone Immersive Sex");
			// Languages are discovered from Data/SKSE/Plugins/OSIS/lang/*.json (dropping a file in
			// adds one, no code change) and each shows in its own words via its "$name" entry.
			{
				const auto langs = I18n::AvailableLanguages();
				s_languageNames.clear();
				s_languageNames.push_back(Tr("Auto (follow the game's language)"));
				s_languageCodes.clear();
				s_languageCodes.push_back("auto");
				int lang = 0;
				for (std::size_t i = 0; i < langs.size(); ++i) {
					s_languageNames.push_back(langs[i].name);
					s_languageCodes.push_back(langs[i].code);
					if (sLanguage == langs[i].code) lang = static_cast<int>(i) + 1;
				}
				s_languageItems.clear();
				for (const auto& n : s_languageNames) s_languageItems.push_back(n.c_str());
				if (ig::Combo("Language / 语言", &lang, s_languageItems.data(), static_cast<int>(s_languageItems.size()))) {
					sLanguage = s_languageCodes[static_cast<std::size_t>(lang)];
					I18n::SetLanguage(sLanguage);
					g_dirty = true;
				}
				ig::SetItemTooltip("%s", Tr("Switches the interface language. Auto follows the game's language. Dictionaries load from Data/SKSE/Plugins/OSIS/lang/<code>.json - drop a new file in to add a language; untranslated text stays English. Switching applies immediately."));
			}
			bool was = bEnabled;
			Check(Tr("Enabled"), bEnabled, Tr("Master switch. Turning it off ends OSED's control of every scene immediately."));
			if (was && !bEnabled) OnGame([]() { Scenes::OnDisabled(); });
			Check(Tr("Paint NPCs in the player's scene"), bIncludeNPCs,
				Tr("Off: only the player's own face is driven, and their partners keep whatever OStim or another mod gives them."));
			Check(Tr("Direct NPC-only scenes too"), bNPCOnlyScenes, Tr("OStim NPCs and similar mods start scenes without the player. OSED 2.0 ignored them."));
			SliderF(Tr("NPC-only scene radius"), fNPCSceneRadius, 500.0f, 10000.0f, "%.0f",
				Tr("Scenes without the player that start farther away than this are left alone: too far to watch, and every "
				"painted actor costs a little work each frame."));
			if (ig::Checkbox(Tr("Debug logging"), &bDebug)) {
				Debug::SetEnabled(bDebug);
				g_dirty = true;
			}
			if (ig::IsItemHovered()) {
				ig::SetTooltip(Tr("Writes OSIS-Debug.log next to OSIS.log: everything OSIS does or decides, a line each, and every second a line per actor with their personality, phase, "
				               "excitement, who owns the face, what the game is rendering and whether anything else changed the face between OSIS's writes (frame by frame). The last session's file is kept as OSIS-Debug.previous.log. Costs a little disk and a little time."));
			}
			if (bDebug) {
				SliderF(Tr("Debug: seconds between actor snapshots"), fDebugSnapshotSeconds, 0.25f, 10.0f, "%.2f", Tr("How often the debug log says where every actor in a scene stands."));
				ig::TextDisabled("%s", Debug::Path().c_str());
			}

			ig::SeparatorText(Tr("Modules"));
			ig::TextWrapped(Tr("Every part can be switched off on its own, for when another mod already does that job. A module that is off "
			                "stops writing and hands back what it held; the others keep running."));
			if (ig::BeginTable("modules", 2, ig::ImGuiTableFlags_SizingFixedFit)) {
				ModuleRow(Tr("Faces"), Settings::Face::bEnabled, Compat::kFace,
					Tr("Expressions during scenes. Off: OStim, or another expression mod, keeps the face."));
				ModuleRow(Tr("Body (toe curl, hand grip)"), Settings::Body::bEnabled, Compat::kBody,
					Tr("Off for a mod that also poses toes or fingers at climax."));
				ModuleRow(Tr("Living Skin (face blush, saliva)"), Settings::Skin::bEnabled, Compat::kSkin,
					Tr("RaceMenu face overlays. Off for a mod that uses the same overlay slots or blushes the face."));
				ModuleRow(Tr("Lip-Sync"), Settings::LipSync::bEnabled, Compat::kLipSync,
					Tr("Moves the mouth with OStim's moans. Off for a mod that also drives the mouth. Dynamic Dialogue Framework speaks lines with their own lip movement, "
					"so Lip-Sync leaves an actor's mouth to a line while it plays and syncs the moans between lines (see the Lip-Sync page)."));
				ModuleRow(Tr("Arousal (body morphs)"), Settings::Arousal::bEnabled, Compat::kArousal,
					Tr("Arousal body morphs and body blush. Off for another arousal-morph mod."));
				ModuleRow(Tr("Scene limits (by personality)"), Settings::SceneLimits::bEnabled, -1,
					Tr("Passive personalities (shy, timid, submissive) play only scenes that do not put them on top until their own first orgasm, and aggressive ones (dominant, crazed) only scenes that do. "
					"Trims the scene menu and redirects other scenes that do not fit. Off for a mod that picks the scenes itself."));
#if !OSIS_LITE
				ModuleRow(Tr("Victim Voice"), Settings::Voice::bEnabled, -1,
					Tr("Mutes OStim's moans on a victim and speaks their lines. Off for another mod that voices the scene."));
				ModuleRow(Tr("Scene lock (non-consensual scenes only)"), Settings::Face::bNCSceneLock, -1,
					Tr("Takes over OStim's auto mode and trims the scene menu on non-consensual threads. Off for a mod that picks those scenes itself."));
				ModuleRow(Tr("Non-consent from scene tags"), Settings::Face::bAggressorGrammar, -1,
					Tr("Forced/rape/aggressive tags make a scene non-consensual. Off: every scene is consensual."));
				ModuleRow(Tr("Non-consent from the player's spells"), Settings::Face::bSpellNonConsent, -1,
					Tr("Scenes started by the player's spell (Matchmaker...) are non-consensual."));
#endif
				ModuleRow(Tr("Mod events (SLED_*, OSED_*)"), bPulseBus, -1, Tr("For third-party mods that listened to OSED's events."));
				ig::TableNextRow();
				ig::TableNextColumn();
				Check(Tr("Animation hooks (restart)"), bAnimationHooks,
					Tr("Writes faces and toe curl right after each frame's animation so nothing overwrites them. Off only if another mod's "
					"hook on the same calls crashes or fights it: faces then update 20 times a second from the main thread and toe/finger "
					"curl stops. Takes effect the next time the game starts."));
				ig::TableNextColumn();
				if (Hooks::PlayerHooked()) ig::TextColored(kGood, Tr("installed%s"), Hooks::NPCHooked() ? "" : Tr(" (player only)"));
				else ig::TextDisabled(Tr("not installed"));
				ig::EndTable();
			}
		}
		{
			ig::SeparatorText(Tr("Actors OSIS leaves alone"));
			ig::TextWrapped(Tr("An actor left alone gets nothing from OSIS: no face, lip-sync, personality (so no rate, limit or control of climax), moan rules, blush or body effects. "
			                "For an NPC whose voice or face another mod made, which OSIS would otherwise shut out (a unique voice with its own OStim voice set, say). The scene and everyone else in it carry on as usual. "
			                "The player is never left alone. A change takes effect from the next scene."));
			{
				std::scoped_lock l(Settings::lock);
				using namespace Settings::Exclude;
				Check(Tr("Leave NPCs with a unique voice type alone"), bSkipUniqueVoice,
					Tr("Every NPC whose voice type is a unique one of the base game: Delphine, Maven, Astrid, Karliah, Brynjolf, Vex, Elenwen, Mirabelle... (a voice type whose editor ID has \"Unique\" in it; it needs the editor IDs "
					"that most installs have). Off by default: the people on that list play fine with OSIS unless a mod gives them something of its own."));
				Check(Tr("Leave NPCs with a voice type from another mod alone"), bSkipModVoice,
					Tr("Every NPC whose voice type is defined by a plugin other than the base game's (Creation Club included). Off by default."));
			}
			const auto status = Exclusions::Status();
			ig::TextDisabled("%s: %s", Exclusions::FilePath(), status.c_str());
			if (auto* a = TestTarget(); a && !a->IsPlayerRef()) {
				const auto why = Exclusions::Why(a);
				ig::Text("%s (%08X)", a->GetDisplayFullName(), a->GetFormID());
				if (!why.empty()) ig::TextColored(kWarn, "Left alone: %s.", why.c_str());
				else ig::TextDisabled("Not left alone.");
				if (ig::Button("Leave this actor alone")) OnGame([]() {
					auto* t = TestTarget();
					if (!t || t->IsPlayerRef()) return Papyrus::Notify(Tr("OSIS: aim at an NPC, select one in the console, or start a scene"));
					Papyrus::Notify(Exclusions::Add(t) ? std::string("OSIS: leaving ") + t->GetDisplayFullName() + " alone from the next scene" : std::string("OSIS: ") + t->GetDisplayFullName() + Tr(" is already on the list"));
				});
				ig::SameLine();
				if (ig::Button(Tr("Include this actor again"))) OnGame([]() {
					auto* t = TestTarget();
					if (!t) return;
					const int n = Exclusions::Remove(t);
					Papyrus::Notify(n ? std::string("OSIS: ") + t->GetDisplayFullName() + Tr(" is taken off the list") : std::string("OSIS: ") + t->GetDisplayFullName() + Tr(" was not on the list (a voice type setting above may still apply)"));
				});
			} else {
				ig::TextDisabled(Tr("Aim at an NPC (or select one in the console, or start a scene) to leave them alone or to take them off the list."));
			}
			const auto entries = Exclusions::List();
			if (!entries.empty() && ig::CollapsingHeader((std::string(Tr("The list")) + "###osis.general.exclusions").c_str())) {
				int removeAt = -1;
				for (size_t i = 0; i < entries.size(); ++i) {
					ig::PushID(static_cast<int>(i) + 3000);
					if (entries[i].resolved) ig::Text("%s", entries[i].text.c_str());
					else ig::TextColored(kWarn, Tr("%s (not in your load order)"), entries[i].text.c_str());
					ig::SameLine();
					if (ig::Button(Tr("Remove"))) removeAt = static_cast<int>(i);
					ig::PopID();
				}
				if (removeAt >= 0) Exclusions::RemoveAt(static_cast<std::size_t>(removeAt));
			}
		}
		SaveBar();
	}

	void __stdcall RenderFaces()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Face;
			ig::SeparatorText(Tr("Face engine"));
			Check(Tr("Enabled"), bEnabled, Tr("Off: OSED paints no faces and hands back any it holds. Body, skin, lip-sync and arousal keep running."));
			ComboI(Tr("Mode"), iMode, TrItems(kModes, 3), 3,
				Tr("Director computes the whole face every frame and switches OStim's face writer off for painted actors (oral mouth overrides still work). "
				"Assist/Enhanced keep OStim's faces and layer OSED on top."));
			if (iMode != kDirector) Check(Tr("Take over OStim's face writer"), bTakeOverFace, Tr("Stops OStim overwriting OSED's eye/brow layer. Restored on scene end and load."));

			static int preset = 0;
			ig::Combo("##preset", &preset, TrItems(kPresets, 5), 5);
			ig::SameLine();
			if (ig::Button(Tr("Apply preset"))) {
				Settings::ApplyPreset(preset);
				g_dirty = true;
			}

			SliderF(Tr("Strength"), fGlobalStrength, 0.0f, 2.0f, "%.2f", Tr("How large every expression comes out. 1.00 is the authored size."));
			if (iMode == kDirector) {
				Check(Tr("Play OStim's expression pools (Director)"), bDirectorLibrary,
					Tr("Director only. In the pleasure and anticipation phases the face is built from the expression pool OStim itself has for what "
					"the actor is doing (the same files, so installed expression packs apply), not from the built-in templates. Off: the old templates."));
				SliderF(Tr("Pleasure intensity (Director)"), fDirectorGain, 0.0f, 2.0f, "%.2f",
					Tr("Director only. The expression grammar was tuned as an overlay on OStim's own face, which makes it about half as strong "
					"when it is the whole face: mood, brows and mouth during the pleasure phase come out smaller than OStim's would. 0 leaves them "
					"as authored, 1.00 brings them up to OStim's amplitude at the same excitement, 2.00 well past it. Eyelids are not changed, "
					"and climax, plateau, afterglow and distress faces are left as they are."));
				Check(Tr("Own build-up faces (Director)"), bBuildupFaces,
					Tr("Director only. Faces of its own for the build-up to an orgasm - 22 in each of five stages (anticipation, warm, rising, heightened, "
					"the edge) - picked now and then beside OStim's expression pool for what the actor is doing, so nothing looks like it is "
					"repeating. Each is a combination of eyes (including slow blinks and closed eyes), brows, mouth and mood, weighted by the "
					"actor's personality and never one of the last eight. Consensual scenes only."));
				if (bBuildupFaces) {
					SliderF(Tr("Share of picks from the own faces"), fBuildupShare, 0.0f, 1.0f, "%.2f",
						Tr("How often a build-up pick is one of the Director's own faces and not one from OStim's pool. 0 is OStim's only, 1 is the "
						"Director's only. Where the scene gives no OStim pool, the own faces are always used."));
				}
				Check(Tr("Vary the climax face (Director)"), bClimaxPool,
					Tr("Director only. Each orgasm gets its own face from a pool of fifteen (open-mouthed gasp, clenched, lip bitten, wide-eyed, rolled up, smiling, "
					"snarl and so on), picked by the actor's personality and avoiding the one before; a run of rapid orgasms leans to the overwhelmed ones. "
					"Off: the one built-in climax face. Consensual scenes only."));
				SliderF(Tr("Climax face length (s)"), fClimaxSeconds, 4.0f, 30.0f, "%.0f",
					Tr("Director only. How long an actor's face stays on the climax after their own orgasm. A partner's face is not held by it."));
				SliderF(Tr("Rapid orgasm window (s)"), fRapidOrgasmSeconds, 10.0f, 120.0f, "%.0f",
					Tr("Director only. When an actor orgasms again within this many seconds of their last one, the climax face is cut shorter (never "
					"most of the gap), the afterglow is skipped or cut short, and the face between orgasms carries a tension that grows with each "
					"one and fades over this window. Orgasms further apart than this are treated as separate."));
			}
			SliderF(Tr("Style (realistic > cinematic > anime)"), fStyle, 0.0f, 2.0f, "%.2f", Tr("1.5 or more turns on the anime accents and the tongue options (the Anime section further down this page)."));
			SliderF(Tr("Eye strength"), fEyeStrength, 0.0f, 1.5f, "%.2f",
				Tr("The share of an expression that goes to the eyes: lids, squint and brow. Style raises it a little on its own."));
			ComboI(Tr("Profile"), iProfile, TrItems(kProfiles, 3), 3, Tr("A size preset on top of Strength: Subtle 70%, Normal 100%, Expressive 130%."));
			SliderF(Tr("Openness (less pinched)"), fOpenness, 0.0f, 1.0f, "%.2f",
				Tr("Takes the effort out of the faces, which some find pinched: at 0 the lids narrow with excitement, the brows knit, the lips press and the mouth is small, as they were; at 1 the lids stay more open, the brows softer, "
				"the climax squeeze is lighter and the mouth opens wider (the breath clock, Lip-Sync and the climax). It moves the picks and the strength of those signs, not the personalities."));
			SliderF(Tr("Beat interval (s)"), fBaseInterval, 1.0f, 8.0f, "%.1f", Tr("How often the grammar picks a new face. Output is smoothed every frame in between."));
			SliderF(Tr("Interval jitter (s)"), fIntervalJitter, 0.0f, 3.0f, "%.1f",
				Tr("Random variation either way on the beat interval, so the face does not change on a metronome."));
			SliderF(Tr("Transition (s)"), fTransition, 0.05f, 2.0f, "%.2f",
				Tr("How long a new face takes to blend in. Short is snappy, long is dreamy."));

			ig::SeparatorText(Tr("Mouth"));
			Check(Tr("Yield mouth to oral actions"), bYieldOralMouth,
				Tr("During an oral action the mouth belongs to the act, so the grammar stops writing it and only the eyes and "
				"brow keep going."));
			Check(Tr("Yield mouth to PPA in blowjobs"), bYieldMouthToPPA,
				Tr("While PPA (Procedural Penis Animations) is playing its mouth preset on whoever is giving a blowjob, leave their mouth "
				"and where they look to it: the Director stops writing the phonemes and stops turning the head, so nothing moves the "
				"mouth away from the penis. If PPA turns out not to be driving the mouth, OSIS takes it back after a few seconds. "
				"Director mode with the expression library on; the other modes already leave oral mouths to OStim."));
			ig::TextDisabled("PPA: %s", Face::PPA::Status().c_str());
			static std::string ppaResult;  // what the last button did; the page is drawn on one thread
			static bool ppaResultOk = true;
			if (const auto warn = Face::PPA::FaceWarning(); !warn.empty()) {
				ig::TextColored(kWarn, Tr("PPA takes the eyes and brows on a blowjob:"));
				ig::TextWrapped("%s", warn.c_str());
				if (ig::Button(Tr("Keep OSIS's eyes and brows"))) {
					const auto r = Face::PPA::KeepFace();
					ppaResult = r.message;
					ppaResultOk = r.ok;
				}
				if (ig::IsItemHovered())
					ig::SetTooltip(Tr("Writes a small override file for PPA (%s in ppa-override-configs): a copy of the mouth preset that plays, "
						"with OverrideModifiers and OverrideExpressions off. PPA keeps the mouth and its morphs; OSIS keeps the eyes, brows and mood. "
						"No other mod's file is changed. PPA reads it at startup or on its reload key."), Face::PPA::OsisOverrideName());
			}
			if (Face::PPA::OsisOverrideInPlace()) {
				ig::TextDisabled(Tr("OSIS's PPA override is in place (%s)."), Face::PPA::OsisOverrideName());
				if (ig::Button(Tr("Restore PPA's own setting"))) {
					const auto r = Face::PPA::RestoreDefault();
					ppaResult = r.message;
					ppaResultOk = r.ok;
				}
				if (ig::IsItemHovered())
					ig::SetTooltip(Tr("Deletes OSIS's override file. PPA goes back to exactly what your other mods configure; OSIS's own file is the only thing removed."));
			}
			if (!ppaResult.empty()) {
				ig::TextColored(ppaResultOk ? kGood : kWarn, ppaResultOk ? Tr("Done:") : Tr("Not done:"));
				ig::TextWrapped("%s", ppaResult.c_str());
			}
			Check(Tr("Yield mouth to dialogue"), bDialogueMouthYield,
				Tr("While a dialogue menu is open or an actor is speaking lines, leave their mouth alone so the talking reads right."));
			Check(Tr("Breathing clock"), bBreathing, Tr("Moan/breath mouth cycle between beats. Off by default: Lip-Sync drives the mouth from the real moans."));
			Check(Tr("Mouth variety"), bMouthVariety,
				Tr("Varies the mouth shape from beat to beat above excitement 70, instead of holding one open mouth. Consensual "
				"scenes only."));

			ig::SeparatorText(Tr("Anime"));
			// Everything in this section waits on the Style slider near the top of the page; say so here, where the options are, with its value and a way to set it.
			if (fStyle < 1.5f) {
				const bool tongue = bAnimeTongue || bTongueLife || bAnimeTongueFull;
				const char* msg = Tr("Off until \"Style (realistic > cinematic > anime)\", at the top of this page, is 1.5 or more. It is %.2f now%s.");
				if (tongue) ig::TextColored(kWarn, msg, fStyle, Tr(", so no tongue will come out"));
				else ig::TextDisabled(msg, fStyle, "");
				ig::SameLine();
				if (ig::Button(Tr("Set Style to 1.6"))) {
					fStyle = 1.6f;
					g_dirty = true;
				}
				ig::SetItemTooltip(Tr("Style 1.5 and above turns on the anime accents and the tongue: stronger eyes and a fuller mouth as well. "
					"The tongue is for female actors in a consensual scene, with nothing else holding the mouth."));
			}
			SliderF(Tr("Anime accent starts at excitement"), fAnimeStart, 50.0f, 100.0f, "%.0f",
				Tr("Where the anime accents begin. A climax starts them whatever this says. Needs \"Style (realistic > cinematic > anime)\", at the top of this page, at 1.5 or more."));
			SliderF(Tr("Anime accent ends below"), fAnimeEnd, 40.0f, 100.0f, "%.0f",
				Tr("Once started they hold until excitement falls below this. Keep it under the start value, or the face flickers "
				"on and off at the boundary."));
			Check(Tr("Tongue at the peak (anime style)"), bAnimeTongue,
				Tr("The tongue comes out at the peak of a consensual scene, for female actors. Needs \"Style (realistic > cinematic > anime)\" at 1.5 or more, and nothing else holding the mouth."));
			Check(Tr("Full tongue mode"), bAnimeTongueFull,
				Tr("Out sooner and for longer: from excitement 90 rather than 95, held about twice as long, and able to happen "
				"again after half the wait."));
			Check(Tr("Tongue life (rare small pulses)"), bTongueLife,
				Tr("Occasional small tongue flashes between the peaks, not only at them. Needs the peak tongue above, and runs "
				"the face on a faster tick."));
			Check(Tr("Switch the Faces module off while Ahegao Expressions is installed"), bAhegaoAutoYield,
				Tr("On by default. Ahegao Expressions drives the whole face on its own schedule - its tongue can come out at half "
				"arousal - so sharing a face with it only produces a fight. It also paints its own face blush, "
				"which competes for the same RaceMenu face overlay slots. While it is installed the Faces module is off (General page, Modules) and "
				"this mod writes no faces and no face blush; it keeps to the body: arousal morphs, body blush, climax. Untick to drive faces anyway."));
			Check(Tr("Repair a face that is reset while the game reads it"), bResetGuard,
				Tr("On by default. Something besides this mod - another mod's script, or the game itself when an NPC starts a line or an animation changes - can wipe a whole face for one frame, which shows as a flicker: the eyes and brows let go and come back, as though the expression were about to change and did not. This notices it just after the game reads the face and, when it happened, puts the face back and lets the game read it again in the same frame. It also skips the game's face reset on a face this mod owns alone, which otherwise zeroes it between two frames. Only a face this mod owns is touched. With debug logging on, the snapshot says how many resets were repaired, and each skipped reset is logged with its caller."));
			Check(Tr("Always yield to an ahegao mod"), bAhegaoModYield,
				Tr("The same stand-down, forced on whether or not Ahegao Expressions is detected. For any other mod that drives "
				"faces and fights with this one."));
		}
		ig::Spacing();
		// Equipping OStim's tongue by hand is exactly what an ahegao mod does, so this exercises
		// the hand-over without waiting for one to fire.
		if (ig::Button(Tr("Test: tongue out for 8s"))) OnGame([]() {
			auto* a = TestTarget();
			if (!a) {
				Papyrus::Notify(Tr("OSIS: aim at an actor, select one in the console, or start a scene"));
				return;
			}
			Papyrus::EquipObject(a, "tongue");
			Papyrus::Notify(Tr("OSIS: tongue out for 8 s"));
			Scheduler::After(8.0f, [h = a->GetHandle()]() {
				if (auto actor = h.get()) Papyrus::UnequipObject(actor.get(), "tongue");
			});
		});
		ig::SetItemTooltip(Tr("Puts OStim's tongue on the actor the way an ahegao mod does. In a scene, watch the Status page: the "
		                   "owner columns should switch to \"Ahegao mod\" while it is out, then switch back."));
		if (ig::Button(Tr("Test face"))) OnGame([]() {
			if (auto* a = TestTarget()) {
				Face::Engine::TestOnActor(a);
				const auto h = a->GetHandle();
				Scheduler::After(6.0f, [h]() {
					if (auto p = h.get()) Face::Output::Release(p.get(), 0.6f);
				});
			} else {
				Papyrus::Notify(Tr("OSIS: aim at an actor, select one in the console, or start a scene"));
			}
		});
		SaveBar();
	}

	void __stdcall RenderDirector()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Face;
			ig::TextWrapped(Tr("The Director's grammar layers. Defaults match the OSED 2.0 recommended preset."));
			if (ig::CollapsingHeader((std::string(Tr("Emotion")) + "###osis.director.emotion").c_str(), ig::ImGuiTreeNodeFlags_DefaultOpen)) {
				Check(Tr("Rich emotions (tender / lust / playful / surrender / detached)"), bRichEmotions,
					Tr("Pleasure takes a colour of its own, chosen from personality, role and partner, and actors react to each "
					"other's climax. Off: pleasure is one face."));
				Check(Tr("Role aware (loving / rough tags)"), bRoleAware, Tr("The scene's loving and rough tags tint every expression in it."));
				Check(Tr("Act-type aware (oral / kissing / penetration)"), bActTypeAware,
					Tr("Oral, kissing and penetration each get their own mouth and timing. Needs scene metadata, under Head and gaze."));
				Check(Tr("Positional dominance flavor"), bPositionalDomSub,
					Tr("Who is over whom in this position shapes the face, not just the scene's tags."));
				Check(Tr("Natural detail (asymmetry, micro-tics, relationship)"), bNaturalDetail,
					Tr("Uneven sides, small tics, and a plateau the face can settle into, so repeated beats stop looking identical."));
				Check(Tr("Climax choreography"), bClimaxChoreo, Tr("A built sequence through the orgasm instead of one held face."));
				Check(Tr("Cinematic afterglow"), bCinematic, Tr("A held breath just before the climax, and a few beats of afterglow after it."));
				Check(Tr("Exposure awareness (bashful when nude)"), bExposureAware,
					Tr("A nude actor who is not yet worked up is bashful about it. Consensual scenes only."));
				Check(Tr("Device awareness (gags, blindfolds)"), bDeviceAware,
					Tr("A gag changes the mouth (closed, or held open by a ring) and a blindfold the eyes. Reads Devious Devices."));
				Check(Tr("Close the eyes of a sleeping actor"), bSleepingEyesClosed,
					Tr("In a scene where OStim says an actor is asleep (its \"sleeping\" action, or a scene tagged sleeping, where the sleeper is the one most things are "
					"done to) that actor's eyes are shut and their face slack: brows and gaze at rest, the mouth a little parted, whatever the excitement. "
					"Director and Enhanced modes."));
			}
			if (ig::CollapsingHeader((std::string(Tr("Timing")) + "###osis.director.timing").c_str(), ig::ImGuiTreeNodeFlags_DefaultOpen)) {
				Check(Tr("Pace boost (stage changes + speed raise intensity)"), bPaceBoost,
					Tr("Changing scene and raising the animation speed push the face harder for a while."));
				Check(Tr("Speed sync"), bSpeedSync, Tr("The animation speed shows in the face: a fast scene reads faster."));
				Check(Tr("Excitement gradient"), bExcitementGradient,
					Tr("The face follows how fast excitement is climbing, not only how high it has got."));
				Check(Tr("Phrase grammar (five-beat phrase envelope)"), bPhraseGrammar,
					Tr("Beats are grouped into a five-beat phrase that builds and releases, instead of each one standing alone."));
				Check(Tr("Scenario cycler"), bScenarioCycler, Tr("Rotates through scene-long moods so a long scene does not settle into one."));
				Check(Tr("Overwhelm face"), bOverwhelmFace,
					Tr("Past a high excitement the face can be overwhelmed: slack mouth, eyes rolling up. Consensual scenes only, "
					"and never while something else holds the mouth."));
				Check(Tr("Group conductor (3+ actors)"), bGroupConductor,
					Tr("With three or more actors their beats are spread apart, so the group does not change face in unison."));
			}
#if !OSIS_LITE
			if (ig::CollapsingHeader((std::string(Tr("Consent")) + "###osis.director.consent").c_str())) {
				Check(Tr("Aggressor grammar (forced/rape/aggressive tags mean non-consent)"), bAggressorGrammar);
				Tip(Tr("Scenes tagged forced, rape or aggressive (OStim's non-consent marker) are non-consensual. The victim reacts "
				    "by personality (dominant: defiant anger, shy: fear, vocal: panic, stoic: numb endurance, balanced: sadness "
				    "turning to fear); the other actor gets an aggressive face. Rough play and BDSM tags (rough, dom, femdom, "
				    "bdsm, spank...) without a forced tag stay consensual. Off: every scene is consensual."));
				Check(Tr("Scenes started by the player's spell are non-consensual"), bSpellNonConsent);
				Tip(Tr("A scene that starts right after one of the player's spells ran a script effect on an NPC in it "
				    "(OStim NPCs' Matchmaker, for example) is non-consensual, whatever its tags say. The NPCs the spell hit "
				    "are the victims; the player and anyone who joined without being cast on (a follower who asked to join) "
				    "are aggressors. A Matchmaker target tagged minutes before the final cast still counts, and the scene "
				    "stays non-consensual when a follower joins and it restarts. Attacks don't count: hostile spells and "
				    "spells on an enemy mid-fight are ignored. Asking is not forcing: an NPC who talked with the player after "
				    "the spell (ODragonSeed's NPCs come to ask, for example) is no victim, and if nobody else was cast on, "
				    "only the scene's tags decide consent."));
				Check(Tr("Non-consensual scenes stay non-consensual"), bNCSceneLock,
					Tr("A scene that starts non-consensual (a forced/rape/aggressive starting scene, the player's spell, or the "
					"starting mod's thread metadata) only plays non-consensual scenes. OStim's auto mode is taken over by one "
					"that picks among them (OStim's own library, matching the actors and furniture), the scene menu only offers "
					"options that lead to one, and anything else that lands on a consensual scene is walked back. Pressing "
					"OStim's auto-mode key still toggles auto mode."));
				SliderF(Tr("Auto mode: seconds per scene"), fNCAutoInterval, 5.0f, 90.0f, "%.0f", Tr("On those threads. Varies 40% either way."));
				Check(Tr("Consent guardrails"), bConsentGuardrails,
					Tr("Holds the grammar inside what the scene allows: no pleasured face on a victim, and the anime accents, "
					"tongue and overwhelm stay out of a forced scene."));
				Check(Tr("Hard exclusion gate (distress owns the face)"), bHardExclusionGate,
					Tr("In a non-consensual scene the victim's face is distress, full stop. Off: distress competes with the other "
					"states beat by beat."));
				Check(Tr("No overwhelm/ahegao in distress"), bNoDistressOverwhelm,
					Tr("No gaping mouth or rolled-up eyes for anyone while a scene is distressed, the aggressor included."));
				Check(Tr("Victim breaks after climaxing"), bBrokenAfterClimax,
					Tr("When a victim climaxes, their mind checks out for the rest of the scene: the face goes empty (slack mouth, "
					"lowered lids, a vacant downward stare) and stops reacting. Tears keep coming, the body keeps responding "
					"(arousal, climaxes, toe curl), and moans still move the mouth, but the eyes no longer squeeze. A victim "
					"who was defiant cries too once broken."));
				Check(Tr("Consent sets OStim excitement rates"), bConsentExcitement,
					Tr("In a non-consensual scene with an identified victim, each actor's OStim excitement rate is scaled "
					"relative to OStim's own (MCM) rate. OStim resets it when the scene ends; it is also restored if the "
					"scene turns consensual."));
				SliderF(Tr("Victim excitement rate"), fVictimExcitementMult, 0.05f, 2.0f, "%.2fx", Tr("0.5x: the victim takes about twice as long to climax."));
				SliderF(Tr("Aggressor excitement rate"), fAggressorExcitementMult, 0.05f, 3.0f, "%.2fx", Tr("1.5x: the other actor climaxes sooner."));
			}
#endif
			if (ig::CollapsingHeader((std::string(Tr("Head and gaze")) + "###osis.director.head").c_str())) {
				Check(Tr("Gaze at partner"), bGaze, Tr("Actors look at their partner rather than straight ahead."));
#if !OSIS_LITE
				Check(Tr("Only hold gaze when consensual"), bGazeConsentOnly, Tr("A victim does not hold their aggressor's eyes."));
#endif
				Check(Tr("Headflow (throat arch, aversion, afterglow drop)"), bHeadflow,
					Tr("The head moves with the scene: throat arched back, turned away, dropping in the afterglow."));
				Check(Tr("Body demo (head tips back at climax)"), bBodyDemo,
					Tr("A plain head-back tip at climax. Only used when Headflow above is off."));
				Check(Tr("Use OStim scene metadata for roles"), bRoleMetadata,
					Tr("Reads each actor's role and actions from OStim's own scene files. Off: roles are guessed from the scene "
					"tags, and act-type awareness stops working."));
			}
			if (ig::CollapsingHeader((std::string(Tr("Pre-animation (normal state)")) + "###osis.director.prenormal").c_str())) {
				Check(Tr("Normal state layer"), bNormalState,
					Tr("Faces before the animation starts, while OStim is still setting the scene up."));
				SliderF(Tr("Intensity"), fNormalIntensity, 0.0f, 1.0f, "%.2f", Tr("Size of those pre-animation expressions."));
				SliderF(Tr("Gaze frequency"), fNormalGazeFrequency, 0.0f, 1.0f, "%.2f", Tr("How often they look at someone while waiting."));
				Check(Tr("Pre-warm from early excitement"), bNormalPreWarm,
					Tr("Excitement already shows on the face before the animation starts. Consensual scenes only."));
				Check(Tr("NPCs glance at the player"), bNormalGlancePlayer, Tr("An NPC in the scene looks the player over while waiting."));
				Check(Tr("Watcher trial (nearby NPC reacts)"), bWatcher,
					Tr("An NPC standing near the scene, not in it, reacts to what they are watching. Experimental: off by default."));
			}
		}
		SaveBar();
	}

	void __stdcall RenderPersonality()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Face;
			ig::SeparatorText(Tr("Personality sources"));
			int player = PersonalityIndex(iPlayerPersonality);
			if (ig::Combo(Tr("Player personality"), &player, TrItems(kPersonalities, kPersonalityCount), kPersonalityCount)) {
				iPlayerPersonality = kPersonalityIds[player];
				g_dirty = true;
			}
			ig::TextDisabled(Tr("Balanced unless you choose otherwise. Auto lets the rules pick one for the player, which can give them a timid or a crazed look."));
			Check(Tr("SPID personality keywords"), bSPIDPersonality,
				(std::string(Tr("A personality keyword SPID has put on an actor decides it (OSIS_Personality_Bashful, _Bold, _Soft, _Fierce, _Timid, _Wild and _Crazed (alias _Yandere)"))
#if !OSIS_LITE
					+ Tr(" and _Submissive")
#endif
					+ Tr(" are read too.")).c_str());
#if OSIS_BIO_TABLES
			Check(Tr("NPC bios place a personality"), bBioPersonality,
				Tr("An NPC whose name is in the bio tables starts with the personality those give: about 1,600 NPCs of the base game and a few mods, sorted by what their SkyrimNet and CHIM bios say of them "
				"(Data/SKSE/Plugins/OSIS/npc_personalities.txt; your own lines go in npc_personalities_user.txt beside it, in the same format, and win). Below an SPID or OSIS keyword, above the voice set. "
				"Everyone else gets one as before. It only matters when an actor's personality is first settled."));
#endif
			Check(Tr("Bards and Companions keep to their roles"), bRolePersonality,
				Tr("A bard (the Bards College, or anyone with the job faction or class of one) is never shy or timid unless OVirginity says she is a virgin, and a member of the Companions is vocal, wild or crazed (a man of the Companions may be dominant as well), with no first-time rules for the women. "
				"It applies to a personality OSIS settled on by itself, whatever rule gave it (a saved one included); one you set by hand stays."));
			Check(Tr("Voice set shapes personality"), bVoiceArchetype,
				Tr("An actor's voice type suggests a personality when nothing else has set one."));
			Check(Tr("OBlush-aware shyness"), bOBlushSync, Tr("While OBlush has an actor blushing, the grammar treats them as shy."));
			ig::SeparatorText(Tr("What each personality is"));
			ig::TextWrapped((std::string(Tr("Stoic: tolerates sex but isn't into it, and is waiting for the partner to be done: slow to build, muted at the plateau and the climax, "
				"nothing negative in it. "
				"Shy: uncomfortable with the idea of sex, though they enjoy it. Hesitation and guilt, overridden as they plateau and climax. "
				"Timid: enjoys it a lot, but the closeness is too much: eyes shut much of the time, an occasional peek at the partner. "
				"Vocal: likes it a lot but has no control over themselves: surprise, and loud voices. "
				"Wild: enjoys every moment, the intimacy and the pleasure alike, with only positive reactions, and tries to maximise them. "
				"Dominant: their own pleasure comes first and the partner is a toy; the partner's climax is held until the dominant's own, while the dominant is being stimulated (not while only giving a blowjob, say). "
				"Crazed: obsessed with the partner: long creepy eye contact, drives them up to climax as fast as it can, and climaxes with them, "
				"with a creepy look, every time they do."))
#if !OSIS_LITE
					+ Tr(" Submissive: turned on by rough scenes, and accepts any kind of scene, forced or not, from someone with a relationship rank of 3 or 4 "
						"to everyone in it - it then plays as consensual.")
#endif
			).c_str());
			SliderF(Tr("Share of the newer types"), fNewPersonalityShare, 0.0f, 1.0f, "%.2f",
				(std::string(Tr("Where nothing else places someone (no SPID keyword, voice type or AI value), this share of people get a timid, "))
#if !OSIS_LITE
					+ Tr("submissive, ")
#endif
					+ Tr("wild or crazed personality instead of one of the first five. It only matters when an actor's personality is first settled.")).c_str());
			Check(Tr("Personality changes how fast excitement builds"), bPersonalityExcitement,
				(std::string(Tr("Wild people build faster than OStim's own rate, stoic ones slower"))
#if !OSIS_LITE
					+ Tr(", and submissive ones in a rough scene")
#endif
					+ Tr(". It scales OStim's excitement rate for that actor, for the length of the scene.")).c_str());
			SliderF(Tr("Wild: excitement rate"), fWildExcitementMult, 0.5f, 2.0f, "%.2f", Tr("Times OStim's rate for a wild actor."));
			SliderF(Tr("Stoic: excitement rate"), fStoicExcitementMult, 0.1f, 1.0f, "%.2f", Tr("Times OStim's rate for a stoic actor, who is not into it: at the default 0.20 it takes five times the effort to get them there."));
#if !OSIS_LITE
			SliderF(Tr("Submissive: excitement rate in rough scenes"), fSubmissiveRoughMult, 0.5f, 2.0f, "%.2f",
				Tr("Times OStim's rate for a submissive actor in a rough scene, or in one they accepted."));
#endif
			SliderF(Tr("Crazed: seconds between blinks"), fCrazedBlinkSeconds, 0.0f, 60.0f, "%.0f",
				Tr("A crazed actor's stare is unbroken: their lids are held open and close for an instant about this often (a person blinks every three or four seconds). "
				"0 leaves their blinking alone. Needs the Director mode; with OStim's own writer on, the game's blinking shows through."));
			ig::SeparatorText(Tr("Dominant and crazed: control of the climax"));
			Check(Tr("Dominant and crazed people control a partner's climax"), bPersonalityControl,
				Tr("A dominant holds their partner's climax (OStim's stall: the partner waits at the edge) until the dominant's own, and the two climax together. "
				"A crazed one builds their partner's excitement up fast and climaxes with them every time they do. Consensual scenes only, and the "
				"player is held like anyone else when their partner is a dominant. Off leaves the climaxes to OStim."));
			SliderF(Tr("Longest a partner is held at the edge (s)"), fControlMaxHold, 20.0f, 600.0f, "%.0f",
				Tr("The dominant lets them go after this long at the edge if they have not climaxed themselves."));
			SliderF(Tr("Dominant: excitement rate"), fDominantExcitementMult, 0.5f, 2.0f, "%.2f", Tr("Times OStim's rate for a dominant: their own pleasure comes first."));
			SliderF(Tr("Crazed: partner's excitement rate"), fCrazedDriveMult, 1.0f, 4.0f, "%.2f", Tr("Times OStim's rate for whoever a crazed actor is with (not a dominant)."));
			ig::SeparatorText(Tr("Recovery after an orgasm"));
			SliderF(Tr("Recovery after an orgasm (s)"), fRepeatOrgasmGap, 0.0f, 600.0f, "%.0f",
				Tr("After an orgasm, everyone but a wild or crazed actor (who are insatiable) is brought down to almost no excitement, and builds again slowly at first, back to their usual pace "
				"after this many seconds, so the next orgasm has to be worked up to. OStim alone lets excitement bounce back to about half, so a fast scene can bring one every few seconds. "
				"0 leaves it to OStim."));
		}
		ig::SeparatorText(Tr("Moans by personality"));
		ig::TextWrapped(Tr("What each personality's moans are in each phase of a scene. Moans: none at all, as they come, or the quiet, normal or loud third of all your voice files (every file was "
		                "measured when it was decoded and all of them were sorted into thirds by loudness). Volume: how loud they are played. Stages 1-3 are the build-up and stage 4 the last "
		                "stage before the climax; a stage is the voice set's own where it has stages, else the scene's speed in quarters."));
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Audio;
			Check(Tr("Personalities shape their moans"), bPersonalityVolume,
				Tr("Each voice-set sound (a moan, a climax, a reaction) is shaped by the rules below for the personality of the actor it follows. Off leaves OStim's moans as they are."));
			SliderF(Tr("Master moan volume"), fMoanMaster, 0.1f, 1.0f, "%.2f",
				Tr("Times OStim's own moan volume, for everyone. Keep it below 1: no sound can be louder than the engine's top, so with OStim's volume at 1 and this at 1 a loud volume has "
				"no room above a normal one. At the default 0.8, a normal moan plays at 0.8 and a loud one (x1.3) at 1."));
			SliderF(Tr("Quiet volume"), fVolumeQuiet, 0.1f, 1.0f, "%.2f", Tr("Times the master, for the quiet volume."));
			SliderF(Tr("Loud volume"), fVolumeLoud, 1.0f, 3.0f, "%.2f", Tr("Times the master, for the loud volume. Normal is 1."));
			SliderF(Tr("High volume"), fVolumeHigh, fVolumeLoud, 4.0f, "%.2f", Tr("Times the master, for the high volume."));
			Check(Tr("Level OStim's own moans by loudness"), bLevelMoans,
				Tr("OStim picks its own moan file, and the engine picks among a voice set's many files at random, so OSIS cannot choose one. With this on, each moan is instead brought toward the typical "
				"loudness of the class the rule asks for (quiet, normal or loud), whichever file was picked."));
			if (bLevelMoans) SliderF(Tr("Leveling strength"), fLevelStrength, 0.0f, 1.0f, "%.2f", Tr("How far each moan is brought to its class's loudness, in decibels: 0 leaves every file as it is, 1 brings it all the way."));
			if (bLevelMoans) SliderF(Tr("Leveling: most a moan is turned down (dB)"), fLevelMaxCut, 0.0f, 30.0f, "%.0f", Tr("Leveling brings a loud voice set's moans down to the class's level, which for a quiet class can be 15 dB under their own and far under the voices. This limits the cut: 0 never turns a moan down (a quiet class then only lifts what it can), 8 is the default, 30 levels everything. A moan can never be turned up past its file."));
#if !OSIS_LITE
			Check(Tr("The takeover plays only the class asked for"), bSelectMoans,
				Tr("With the Director takeover (Voice page) OSIS plays the moans itself and can choose: where the rule asks for quiet, normal or loud moans it plays only files of that third, trying "
				"another file (up to six times) when the engine's pick is of another. Off, the takeover plays whatever the engine picks."));
#endif
			Check(Tr("The mouth follows the volume"), bMouthFollowsVolume,
				Tr("Lip-sync opens the mouth less for a quiet volume and more for a loud one, so a quiet moan looks quiet."));
			Check(Tr("Moans give way to spoken lines"), bQuietDuringLines,
				Tr("While a line is spoken in a scene (Dynamic Dialogue Framework's, or the game's own), the speaker's moans are cut and none start until it has ended, and the other actors' moans are turned down. "
				"Off leaves the moans playing over the voice."));
			if (bQuietDuringLines) SliderF(Tr("Other actors' moans during a line"), fLineDuck, 0.0f, 1.0f, "%.2f",
				Tr("Times the moans of everyone but the speaker for as long as a line is spoken in their scene: 1 leaves them as they are, 0 silences them."));
			SliderF(Tr("Spoken lines in a scene"), fSpokenLineVolume, 0.1f, 1.0f, "%.2f",
				Tr("Times the volume of the lines the actors of a scene speak (Dynamic Dialogue Framework's, or the game's own). A moan cannot be played louder than its sound file, and a quiet voice set's "
				"files are well below speech, so the balance is found on the voice side: lower this until the moans sit beside the voices. 1 leaves the lines as they are. It covers the Voice category's "
				"lines on the scene's actors, and the lines of a mod that plays its own (Dynamic Dialogue Framework's are found while a scene is on: the first one of a scene may start at full "
				"volume for a moment); nobody else's speech is touched."));
			static const char* const kKinds[] = { "As they come", "None", "Quiet", "Normal", "Loud" };
			static const char* const kLevels[] = { "Quiet", "Normal", "Loud", "High" };
			static const char* const kRuleNames[] = { "Balanced", "Stoic", "Vocal", "Shy", "Dominant", "Timid", "Submissive", "Wild", "Crazed" };
			if (ig::BeginTable("moanrules", 7, ig::ImGuiTableFlags_Borders | ig::ImGuiTableFlags_RowBg)) {
				for (const char* h : { Tr("Personality"), Tr("Stages 1-3: moans"), Tr("volume"), Tr("Stage 4: moans"), Tr("volume"), Tr("Climax: moans"), Tr("volume") }) ig::TableSetupColumn(h);
				ig::TableHeadersRow();
				for (int p = 0; p < 9; ++p) {
#if OSIS_LITE
					if (p == 6) continue;  // a submissive plays as a timid in this edition
#endif
					ig::TableNextRow();
					ig::TableNextColumn();
					ig::Text("%s", Tr(kRuleNames[p]));
					for (int ph = 0; ph < 3; ++ph) {
						ig::PushID(p * 8 + ph);
						ig::TableNextColumn();
						ComboI("##kind", rules[static_cast<std::size_t>(p)][static_cast<std::size_t>(ph)].kind, TrItems(kKinds, 5), 5,
							Tr("Which moans in this phase: none at all, as they come (the engine's or the takeover's pick), or only the quiet, normal or loud third of the voice files."));
						ig::TableNextColumn();
						ComboI("##level", rules[static_cast<std::size_t>(p)][static_cast<std::size_t>(ph)].level, TrItems(kLevels, 4), 4, Tr("How loud they are played: the master times this volume, never above 1."));
						ig::PopID();
					}
				}
				ig::EndTable();
			}
		}
		ig::TextDisabled(Tr("Status: %s"), MoanVolume::Status().c_str());
#if !OSIS_LITE
		ig::SeparatorText(Tr("Moan stage (Director takeover)"));
		ig::TextWrapped(Tr("Some voice sets have stages: an OSSO-style dynamic set has four moans, from quiet and slow to wild and fast, and OStim picks one by how fast the scene is. "
		                "With the takeover on (Voice page), a personality can play further down or up that set than the scene would. A set with one moan has nothing to move along."));
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Voice;
			const char* tip = Tr("How many stages along the voice set this personality plays from where the scene's speed puts them. Negative: more subdued and slower. Positive: wilder and faster. "
			                  "0 follows the scene. Kept inside the set.");
			SliderI(Tr("Stoic stage shift"), iStageShiftStoic, -3, 3, tip);
			SliderI(Tr("Shy stage shift"), iStageShiftShy, -3, 3, tip);
			SliderI(Tr("Timid stage shift"), iStageShiftTimid, -3, 3, tip);
			SliderI(Tr("Submissive stage shift"), iStageShiftSubmissive, -3, 3, tip);
			SliderI(Tr("Dominant stage shift"), iStageShiftDominant, -3, 3, tip);
			SliderI(Tr("Crazed stage shift"), iStageShiftCrazed, -3, 3, tip);
			SliderI(Tr("Vocal stage shift"), iStageShiftVocal, -3, 3, tip);
			SliderI(Tr("Wild stage shift"), iStageShiftWild, -3, 3, tip);
		}
#endif
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Evolution;
			ig::SeparatorText(Tr("Growing into another personality"));
			Check(Tr("Personalities grow with experience"), bEnabled,
				Tr("A personality OSIS settled on by itself changes as an actor goes through scenes: so many scenes with so many orgasms by them in each, and they become another one; and so many "
				"scenes of a great many with the same partner, and they become crazed about that partner alone. What you set by hand, and the player's own, never changes. The counts are kept in your save, "
				"and start again when an actor's personality changes."));
			if (bEnabled) {
				ig::TextDisabled(Tr("Each rule: how many scenes count, and how many orgasms the actor needs in one scene for it to count."));
				SliderI(Tr("Stoic -> Balanced: scenes"), iStoicSessions, 1, 100, Tr("Scenes of the orgasms below that make a stoic a balanced one."));
				SliderI(Tr("Stoic -> Balanced: orgasms in each"), iStoicOrgasms, 1, 50);
				SliderI(Tr("Shy -> Timid: scenes"), iShySessions, 1, 100, Tr("Scenes of the orgasms below that make a shy one a timid one."));
				SliderI(Tr("Shy -> Timid: orgasms in each"), iShyOrgasms, 1, 50);
				SliderI(Tr("Timid -> Balanced: scenes"), iTimidSessions, 1, 100, Tr("Scenes of the orgasms below that make a timid one a balanced one."));
				SliderI(Tr("Timid -> Balanced: orgasms in each"), iTimidOrgasms, 1, 50);
				SliderI(Tr("Vocal -> Wild: scenes"), iVocalSessions, 1, 100, Tr("Scenes of the orgasms below that make a vocal one a wild one."));
				SliderI(Tr("Vocal -> Wild: orgasms in each"), iVocalOrgasms, 1, 50);
				SliderI(Tr("Obsession: scenes with one partner"), iCrazedSessions, 1, 100, Tr("Scenes with the same partner, of the orgasms below, that make an actor crazed about that partner: in every scene they are in together, and nobody else. Their own personality is untouched."));
				SliderI(Tr("Obsession: orgasms in each"), iCrazedOrgasms, 1, 100);
			}
			ig::TextDisabled("%s", Experience::Status().c_str());
			}
			{
				std::scoped_lock l(Settings::lock);
				using namespace Settings::Virginity;
				ig::SeparatorText(Tr("First times"));
				Check(Tr("A woman's first times shape her personality"), bEnabled,
					Tr("For women OVirginity Reflowered says are virgins (it must be installed; its ovirginity_config.json lists decide some by name): their first consensual scene gives them a personality "
					"(shy, timid, or what the usual rules give; a religious woman is always shy, one who worships Dibella balanced, vocal or wild), a scene with an orgasm that does not end it may make them "
					"balanced, and the scene that does end it can leave them stoic (a bad first time) or balanced, vocal or wild (an extraordinary one). Only a personality OSIS settled on by itself changes."));
				Check(Tr("A male virgin builds excitement faster"), bMaleVirginRate,
					Tr("A man OVirginity Reflowered says is a virgin (the player too; its ovirginity_config.json lists decide some by name, and OVirginity rolls the rest, and keeps the result, the first time it is "
					"asked) builds excitement this many times as fast as usual in a consensual scene. OVirginity never ends a man's by itself, so OSIS tells it when he does a vaginal act; the rate stands for that scene and the next one reads him as not a virgin."));
				if (bMaleVirginRate) SliderF(Tr("Male virgin: excitement rate (x)"), fMaleVirginRateMult, 1.0f, 20.0f, "%.1f", Tr("How many times OStim's own rate a male virgin builds excitement at (10 by default)."));
				if (bEnabled) {
					Check(Tr("A virgin tells her partner so"), bOpeners,
						Tr("At the start of a consensual scene, a woman who is a virgin says one of five lines for her personality (\"Please be gentle with me. I've never done this before.\") in her voice type, a second after "
						"the scene finds out. They are the clips of the OSIS Virgin Openers voice pack (Data/Sound/OSIS/Openers); without the pack nothing is said. The women of the Companions are left out."));
					ig::TextDisabled("%s", Openers::Status().c_str());
					if (ig::Button(Tr("Say a virgin opener now"))) OnGame([]() {
						auto* a = TestTarget();
						if (!a) return Papyrus::Notify(Tr("OSIS: aim at a woman, select one in the console, or start a scene"));
						Papyrus::Notify("OSIS: " + Openers::Say(a));
					});
					if (ig::IsItemHovered()) ig::SetTooltip(Tr("A test: the woman under the crosshair (or your partner in a scene) says one of her opening lines now, virgin or not, so you can hear the pack and watch the mouth."));
					SliderI(Tr("First scene: shy (%)"), iShyChance, 0, 100, Tr("The chance a virgin's first consensual scene gives her the shy personality. A religious woman is always shy."));
					SliderI(Tr("First scene: timid (%)"), iTimidChance, 0, 100, Tr("The chance it gives her timid. The rest follow the usual rules (voice, AI values, a seeded roll)."));
					SliderI(Tr("An orgasm, still a virgin: balanced (%)"), iBalancedChance, 0, 100, Tr("The chance a scene with an orgasm that leaves her a virgin makes her balanced. It is rolled every such scene until she loses it."));
					SliderI(Tr("A bad first time: stoic (%)"), iNegativeStoicChance, 0, 100, Tr("No orgasm before the penetration, a rough scene, or the speed past the limit below before she has an orgasm: the chance she becomes stoic (otherwise she stays as she is)."));
					SliderI(Tr("A bad first time: speed limit"), iSpeedLimit, 0, 10, Tr("The scene's speed (0 is the first) that the penetrating partner may not go above before she has an orgasm."));
					SliderI(Tr("An extraordinary first time: orgasms"), iExtraordinaryOrgasms, 1, 50, Tr("A first time with this many orgasms makes her balanced, vocal or wild."));
					SliderI(Tr("An extraordinary first time: chance each (%)"), iExtraordinaryChance, 0, 100, Tr("The chance of each of balanced, vocal and wild at that number of orgasms."));
					SliderI(Tr("Each orgasm above: shift (%)"), iExtraordinaryStep, 0, 50, Tr("Each orgasm over the number moves this many percent from balanced to each of vocal and wild."));
				}
			}
			{
				std::scoped_lock l(Settings::lock);
				using namespace Settings::SceneLimits;
				ig::SeparatorText(Tr("Scene limits"));
				Check(Tr("Passive and aggressive personalities choose their scenes"), bEnabled,
					Tr("Until their own first orgasm in a scene, a passive personality (shy, timid, submissive) plays only scenes that do not put it on top or in charge (no cowgirl, riding, face-sitting...), "
					"and an aggressive one (dominant, crazed) only scenes that do. Foreplay, kissing, oral and a handjob are always allowed. Who is on top is read from OStim's scene data; "
					"correct it in Data/SKSE/Plugins/OSIS/scene_roles_user.txt. Consensual scenes only. Two actors who want the same role (two aggressive, or two passive) are not limited, since someone has to be on top."));
				if (bEnabled) {
					Check(Tr("The player's personality limits the player too"), bPlayer, Tr("Off: only the NPCs' personalities limit the scene menu, so you can always choose your own role."));
					Check(Tr("Take over OStim's auto mode (not recommended)"), bTakeOverAuto, Tr("Replaces OStim's auto mode, on a thread with a limit, with one that picks a scene that fits every few seconds. OStim's own pacing (the speed, the ending at the climax) is lost with it, so scenes can drag on. Off: OStim's auto mode runs and a scene that does not fit is redirected."));
					Check(Tr("Redirect scenes that do not fit"), bRedirect, Tr("A scene that lands on one that does not fit (the search menu, another mod's choice) is navigated to the nearest that does."));
					if (bRedirect) Check(Tr("Say so on screen"), bNotify, Tr("A line at the top of the screen when the player's scene is redirected."));
					SliderF(Tr("Auto mode: seconds between scenes"), fAutoInterval, 5.0f, 120.0f, "%.0f", Tr("How often the auto mode we take over picks its next scene."));
				}
				ig::TextDisabled("%s", SceneLimits::Status().c_str());
			}
		ig::TextWrapped(Tr("Each actor's personality is worked out the first time a scene needs it and then kept in your save game, "
			"so it is the same in every scene and after every load - the SPID roll is not. What you set below always wins."));
		if (ig::Button(Tr("Work every personality out again"))) OnGame([]() {
			const auto n = Face::Engine::ForgetPinnedPersonalities();
			Papyrus::Notify(I18n::FmtTr("OSIS: forgot {} automatic personalit{}; they are settled again at the next scene", n, n == 1 ? "y" : "ies"));
		});
		if (ig::IsItemHovered()) ig::SetTooltip(Tr("Use after changing the SPID file or the sources above. Personalities you set yourself are kept."));
		ig::SeparatorText(Tr("Crosshair NPC"));
		ig::TextWrapped(Tr("Aim at an NPC (or select one in the console), then pick a personality. Auto works it out afresh and pins that."));
		static int pick = 0;
		ig::Combo("##npcpers", &pick, TrItems(kPersonalities, kPersonalityCount), kPersonalityCount);
		ig::SameLine();
		if (ig::Button(Tr("Set"))) OnGame([p = pick]() {
			auto* a = TestTarget();
			if (!a) return Papyrus::Notify(Tr("OSIS: aim at an NPC, select one in the console, or start a scene"));
			Face::Engine::SetNpcPersonality(a, kPersonalityIds[p]);
			std::string src;
			const int arch = Face::Engine::Archetype(a, &src);
			Papyrus::Notify(I18n::FmtTr("{}: {} ({})", a->GetDisplayFullName(), Tr(Face::Engine::PersonalityName(arch)), src));
		});
		ig::SameLine();
		if (ig::Button(Tr("Show"))) OnGame([]() {
			auto* a = TestTarget();
			if (!a) return Papyrus::Notify(Tr("OSIS: aim at an NPC, select one in the console, or start a scene"));
			std::string src;
			const int arch = Face::Engine::Archetype(a, &src);
			Papyrus::Notify(I18n::FmtTr("{}: {} ({})", a->GetDisplayFullName(), Tr(Face::Engine::PersonalityName(arch)), src));
		});
		SaveBar();
	}

	void __stdcall RenderBody()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Body;
			ig::TextWrapped(Tr("Toe curl and hand grip at climax, applied to the bones after each animation update so the animation cannot overwrite it."));
			Check(Tr("Enabled"), bEnabled, Tr("The same switch as Body on the General page."));
			SliderF(Tr("Strength"), fStrength, 0.0f, 1.0f, "%.2f", Tr("How much of the angles below a full-strength climax reaches."));
			Check(Tr("Toe curl"), bToe, Tr("Curl the toes at climax."));
			SliderF(Tr("Toe degrees"), fToeDegrees, 0.0f, 90.0f, "%.0f",
				Tr("How far the whole-foot toe bone bends at full strength. Past about 60 the toes start to pass through the sole on most foot meshes, so raise it and look before you keep it."));
			SliderF(Tr("Per-toe curl"), fPerToe, 0.0f, 3.0f, "%.2f",
				Tr("Extra bend at each toe's own two joints, on top of the whole-foot toe bone. Only shows on feet weighted to "
				"XPMSSE's per-toe bones (Aerosmith TJ Feet, for example); other feet look as before. 0 = off."));
			Check(Tr("Hand grip"), bHand, Tr("Curl the fingers at climax, and while a hand is working in a handjob."));
			SliderF(Tr("Finger degrees"), fFingerDegrees, 0.0f, 120.0f, "%.0f",
				Tr("How far each of a finger's three joints bends at full strength. Fingers have more travel than toes before "
				"they pass through the palm."));
			ig::SeparatorText(Tr("During foot actions"));
			Check(Tr("Toes work during foot actions"), bFootFlex,
				Tr("Normally the toes only move at climax. With this on they hold a lower flex for as long as a footjob, "
				"foot grinding, foot kissing or tickling is running, building with excitement. Off by default: it moves the "
				"same bones OStim measures to time a footjob's peak, so check that peaks still feel right before keeping it."));
			if (bFootFlex) SliderF(Tr("Flex strength"), fFootFlexScale, 0.0f, 1.0f, "%.2f", Tr("A fraction of the climax curl angle."));

			ComboI(Tr("Curl axis"), iCurlAxis, kAxes, 3, Tr("Bone-local axis. If toes/fingers bend sideways, try another axis with the test button."));

			ig::SeparatorText(Tr("Arousal response (male bodies)"));
			Check(Tr("Bend the genital bones with arousal"), bGenitals,
				Tr("XPMSSE gives male skeletons a six-bone genital chain. This bends it as arousal rises, the way the softbody "
				"morphs move a female body - no mesh morphs and no assets needed, but the schlong has to be weighted to "
				"those bones. Off by default: which way they bend depends on the rig, so set the axis below first."));
			if (bGenitals) {
				SliderF(Tr("Bend degrees"), fGenitalDegrees, 0.0f, 120.0f, "%.0f",
					Tr("Total bend across the chain at full arousal, spread along it with the base taking most of it."));
				ComboI(Tr("Bend axis"), iGenitalAxis, kAxes, 3,
					Tr("Bone-local axis. Use the test button and try each one: the right axis depends on how the schlong is rigged."));
			}
			ig::SeparatorText(Tr("Head tilt (crazed)"));
			Check(Tr("Crazed actors tilt their head"), bHeadTilt,
				Tr("A crazed actor holds a tilt of the head toward a shoulder, switching side now and then: the anime stare, and out of place in Skyrim, which is the point. "
				"Rolled about the line to whoever they look at, so there is no axis to set. Eased in and out; off when the scene is not consensual or in the afterglow. "
				"Off by default: moving the head and neck bones can break SMP hair (it was reported to), so turn it on only if your hair copes."));
			if (bHeadTilt) SliderF(Tr("Tilt degrees"), fHeadTiltDegrees, 0.0f, 30.0f, "%.0f",
				Tr("How far the head rolls. About 10 reads as a tilt; past 20 the neck starts to stretch on most meshes, and an SMP head's hair and neck move more."));
			ig::SeparatorText(Tr("With PPA"));
			Check(Tr("Leave what PPA is driving to PPA"), bYieldToPPA,
				Tr("While PPA (Procedural Penis Animations) is installed and the scene has a penis in a mouth, vagina or anus, or in a hand, OSIS does not touch the "
				"genital bones of whoever has it, or the fingers of whoever is holding it, for as long as that goes on. A crazed actor's head tilt also stops while PPA "
				"has their mouth. Toes are never affected. Off: OSIS writes those bones as before, which can fight PPA."));
			Check(Tr("Scale with style"), bStyleGated, Tr("Realistic 35%, cinematic 70%, anime 100%."));
		}
		{
			std::scoped_lock l(Settings::lock);
			if (Settings::Body::bGenitals) {
				if (ig::Button(Tr("Test genital bend (6s)"))) OnGame([]() {
					const auto actors = TestTargets();
					if (actors.empty()) {
						Papyrus::Notify(Tr("OSIS: aim at an actor, select one in the console, or start a scene"));
						return;
					}
					for (auto* a : actors) Body::TestGenitals(a);
				});
				ig::SetItemTooltip(Tr("Holds the chain at full bend for six seconds, so you can see which axis is right."));
			}
		}
		if (ig::Button(Tr("Test head tilt (6s)"))) OnGame([]() {
			const auto actors = TestTargets();
			if (actors.empty()) {
				Papyrus::Notify(Tr("OSIS: aim at an actor, select one in the console, or start a scene"));
				return;
			}
			for (auto* a : actors) Body::TestHeadTilt(a);
		});
		ig::SetItemTooltip(Tr("Tilts the head by the degrees above for six seconds, whoever it is: the roll is about the line to the other actor in a scene, or straight ahead alone."));
		ig::SameLine();
		if (ig::Button(Tr("Test"))) OnGame([]() {
			const auto actors = TestTargets();
			if (actors.empty()) {
				Papyrus::Notify(Tr("OSIS: aim at an actor, select one in the console, or start a scene"));
				return;
			}
			for (auto* a : actors) Body::Test(a);
		});
		ig::SetItemTooltip(Tr("Curls the toes and fingers once, as a climax would. Acts on the actor you are aiming at or have "
		                   "selected in the console; in a scene with neither, on everyone in it."));
		SaveBar();
	}

	void __stdcall RenderSkin()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Skin;
#if OSIS_LITE
			ig::TextWrapped(Tr("Face overlays through RaceMenu's \"Face [Ovl#]\" slots. Blush follows excitement and the body's arousal flush; "
			                "saliva is a short climax beat."));
#else
			ig::TextWrapped(Tr("Face overlays through RaceMenu's \"Face [Ovl#]\" slots. Blush follows excitement and the body's arousal flush; "
			                "saliva is a short climax beat. Tears are reserved for non-consensual scenes: the victim wells up when distress starts "
			                "and at a forced climax. Without a tear texture, tears fall back to a welling-eyes expression."));
#endif
			Check(Tr("Enabled"), bEnabled, Tr("The same switch as Living Skin on the General page."));
			SliderF(Tr("Strength"), fStrength, 0.0f, 1.5f, "%.2f", Tr("Opacity of every face overlay at full effect."));
			Check(Tr("Blush"), bBlush, Tr("The cheeks flush with excitement and the body's arousal level."));
#if !OSIS_LITE
			Check(Tr("Tears"), bTears,
				Tr("On the victim of a non-consensual scene: welling up when distress starts, and again at a forced climax."));
			Check("Emotional Tears Effect", bEmoTears, Tr("If EmoTearsSpells.esp is installed, a crying victim also gets its streaming tears until the scene ends."));
#endif
			Check(Tr("Saliva"), bSaliva, Tr("A short saliva beat at climax."));
			Check(Tr("Scale with style"), bStyleGated, Tr("Overlay opacity by Style: realistic 45%, cinematic 75%, anime full."));
			Check(Tr("Females only"), bFemaleOnly, Tr("Skip male actors. The stock textures are authored for female faces."));
			Check(Tr("Matte overlays"), bMatteOverlays,
				Tr("Zeroes the overlay's emissive and shine so it reads as colour in the skin rather than a sheen. If overlays show up "
				"as solid black squares (reported with some Community Shaders setups), turn this off and see if they come right. "
				"Applies to the face overlays and the body blush."));
			SliderI(Tr("First face overlay slot"), iFaceFirstSlot, 0, 15, Tr("Slot 0 is often makeup; OSED uses one slot per effect from here."));
			Path(Tr("Blush texture"), sBlushPath, Tr("Relative to Data\\textures, e.g. actors\\character\\Overlays\\FMS\\Blush\\Blush Cheeks 1.dds. Empty = auto."));
#if !OSIS_LITE
			Path(Tr("Tear texture"), sTearPath,
				Tr("Relative to Data\\textures. Empty: no overlay, and tears fall back to a welling-eyes expression."));
#endif
			Path(Tr("Saliva texture"), sSalivaPath, Tr("Relative to Data\\textures. Empty: no saliva overlay."));
		}
		const int slots = Skin::FaceOverlaySlots();
		ig::TextDisabled(Tr("RaceMenu face overlay slots: %d (skee64.ini [Overlays/Face] iNumOverlays)"), slots);
		{
			std::scoped_lock l(Settings::lock);
			const int needed = Settings::Skin::iFaceFirstSlot + Skin::FaceSlotsNeeded();
			if (needed > slots) {
				ig::TextColored(kWarn, Tr("RaceMenu has %d face overlay slots; this needs %d."), slots, needed);
				ig::TextColored(kWarn, Tr("Set [Overlays/Face] iNumOverlays=%d in skee64.ini and restart."), needed);
			} else if (Compat::ODFActive()) {
				ig::TextDisabled(Tr("Overlay Distribution Framework also uses these slots. Slots another mod already holds are "
				                 "skipped, so raising iNumOverlays gives everyone room."));
			}
		}
		const auto blush = Skin::ResolvedPath(0);
		ig::TextDisabled(Tr("Blush texture in use: %s"), blush.empty() ? Tr("none") : blush.c_str());
#if !OSIS_LITE
		ig::TextDisabled("Emotional Tears Effect: %s", Skin::EmoTearsFound() ? Tr("installed") : Tr("not installed"));
#endif
		if (Face::Engine::OBlushPresent()) ig::TextColored(kWarn, Tr("OBlush is installed: OSED's face blush yields to it."));
		if (ig::Button(Tr("Test blush"))) OnGame([]() { if (auto* a = TestTarget()) Skin::TestBlush(a); });
#if !OSIS_LITE
		ig::SameLine();
		if (ig::Button(Tr("Test tear"))) OnGame([]() { if (auto* a = TestTarget()) Skin::TestTear(a); });
#endif
		ig::SameLine();
		if (ig::Button(Tr("Test saliva"))) OnGame([]() { if (auto* a = TestTarget()) Skin::TestSaliva(a); });
		SaveBar();
	}

	void __stdcall RenderLipSync()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::LipSync;
			ig::TextWrapped(Tr("Moves the mouth with the moan OStim is actually playing: the moan files named by your OStim voice sets are "
			                "decoded at startup and followed frame by frame. No bake step, no FaceFX, no second voice."));
			Check(Tr("Enabled"), bEnabled, Tr("The same switch as Lip-Sync on the General page."));
			SliderF(Tr("Mouth gain"), fGain, 0.2f, 2.0f, "%.2f", Tr("How far the mouth opens per unit of loudness in the moan."));
			SliderF(Tr("Max opening"), fMaxOpen, 0.2f, 1.0f, "%.2f", Tr("The widest the mouth goes, however loud the moan gets."));
			SliderF(Tr("Attack (s)"), fAttack, 0.005f, 0.2f, "%.3f", Tr("How quickly the mouth follows a moan getting louder."));
			SliderF(Tr("Release (s)"), fRelease, 0.02f, 0.5f, "%.3f",
				Tr("How quickly it closes again. Longer than the attack, or the mouth chatters on every syllable."));
			Check(Tr("Eyes squeeze with the moan"), bHoldEyes, Tr("The eyes tighten through the loud part of a moan, not just the mouth, and a little more as its pitch rises."));
			Check(Tr("Mouth shape follows the sound"), bShapeMouth,
				Tr("Every moan file is analysed when it is decoded: how dark or bright its tone is, whether it is a clean voice or breath, and where its pitch is going. A closed-mouth "
				"hum keeps the lips together, a dark moan rounds them, an open one drops the jaw, a bright cry spreads them, and breath parts them a little. Off: every moan is an open vowel."));
			SliderF(Tr("Brows follow the moan"), fBrows, 0.0f, 1.0f, "%.2f",
				Tr("The brows lift as the moan's pitch rises above its own middle, and draw together as it gets loud. 0 leaves the brows to the face; it adds to them, never replaces them."));

			ig::SeparatorText(Tr("While a tongue is out"));
			ig::TextWrapped(Tr("Ahegao mods stick the tongue out through OStim. A mouth that closes over it pushes the tongue through "
			                "the lips and chin, so while a tongue is out the jaw is held open and the lips kept apart, whatever is "
			                "driving the mouth. This covers any mod that uses OStim's tongue, not only this one's."));
			ComboI(Tr("Mouth behaviour"), iTongueMode, TrItems(kTongueModes, 3), 3,
				Tr("Both of the first two hold the jaw open and the lips apart for as long as the tongue is out. They differ only in "
				"whether the moan still moves the mouth above that: stopping is the calmer look, keeping it leaves some life in the "
				"face. Ignore restores the old behaviour, where the mouth closed over the tongue."));
			if (iTongueMode != kTongueIgnore) SliderF(Tr("Hold the jaw open to"), fTongueMinOpen, 0.0f, 1.0f, "%.2f",
				Tr("Raise this if the tongue still clips at its widest."));

			Check(Tr("Leave the mouth to Dynamic Dialogue Framework's spoken lines"), bYieldToDDF,
				Tr("DDF plays spoken lines with their own lip movement; with both driving the mouth, both break. While one plays on an actor, Lip-Sync leaves that actor's mouth to it, "
				"and syncs the moans between lines. Untick to run Lip-Sync over its lines too."));
		}
		if (Compat::DDFActive()) {
			if (Settings::LipSync::bYieldToDDF) ig::TextWrapped(Tr("Dynamic Dialogue Framework is active: Lip-Sync leaves an actor's mouth to a line while it is spoken, and syncs the moans between lines."));
			else ig::TextColored(kWarn, Tr("Dynamic Dialogue Framework is active: expect the two to fight over the mouth while a line is spoken."));
		}
		ig::TextWrapped("%s", LipSync::Status().c_str());
#if !OSIS_LITE
		if (ig::Button(Tr("Log the voice set for the crosshair actor"))) {
			OnGame([]() {
				auto* a = TestTarget();
				const auto text = VoiceModel::Describe(a);
				logger::info("Voice model:\n{}", text);
				Papyrus::Notify(a ? Tr("OSIS: voice set written to the log") : Tr("OSIS: aim at an actor first"));
			});
		}
		ig::SameLine();
		ig::TextDisabled(Tr("Which OStim voice set they have, how it was found, and which entry each list would pick right now."));
#endif
		SaveBar();
	}

#if !OSIS_LITE
	void __stdcall RenderVoice()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Voice;
			ig::TextWrapped(Tr("The victim of a non-consensual scene. OStim's moans and climax sounds are muted on them. Instead they cry for help "
			                "as it starts, and guards or allies in range answer. Then they protest, curse or beg by personality, scream at the "
			                "climax that breaks them, and after that only breathe hard. All lines are vanilla Skyrim dialogue in the actor's own voice."));
			Check(Tr("Enabled"), bEnabled, Tr("The same switch as Victim Voice on the General page."));
			Check(Tr("Mute OStim moans on the victim"), bVictimNoMoans,
				Tr("Silences OStim's moans and climax sounds on the victim, leaving room for the lines below. Off: both play "
				"over each other."));
			Check(Tr("Director mode: mute OStim's moans on every actor"), bDirectorMuteMoans,
				Tr("Experimental, off by default. With the face in Director mode, silences OStim's voice-set sounds (moans, climax sounds, "
				"reactions) on every actor whose face OSIS paints, and Lip-Sync stops following them. Nothing replaces them yet, so the "
				"scene is quiet. The Status below counts the sounds muted."));
			Check(Tr("Director mode: OSIS plays the moans"), bDirectorOwnMoans,
				Tr("Experimental, off by default. With the face in Director mode, OSIS plays each actor's moans itself, from the same OStim voice sets: "
				"the entry the scene's speed picks (a dynamic set's stages), the muffled list while an action says muffled, and none where the scene "
				"does not let them moan. OStim's plain moans are muted; its climax sounds and reactions (a spank, say) still play. Lip-Sync follows "
				"the new moans. Ignored while the all-sounds mute above is on."));
			if (bDirectorOwnMoans) {
				Check(Tr("Also play the climax sounds"), bDirectorOwnClimax,
					Tr("At each orgasm OSIS plays the voice set's climax sound for that actor (the entry the scene's speed picks; the muffled list while an action says "
					"so) and mutes OStim's. A moan of theirs still playing gives way. A voice set whose climax has dialogue stays with OStim, which speaks it in "
					"preference to the sound. Comments after a climax and reactions are always OStim's."));
				Check(Tr("Use OStim's moan interval and volume"), bUseOStimMoanSettings,
					Tr("The time between moans and their volume are the ones in OStim's MCM (Moan interval min / max and Moan volume): the same for every actor, and changing them there "
					"changes OSIS's moans too. Untick to use the sliders below instead."));
				{
					std::string ostim;
					const bool ostimKnown = Moans::OStimSettings(ostim);
					ig::TextDisabled("%s", ostim.c_str());
					if (!bUseOStimMoanSettings || !ostimKnown) {
						SliderF(Tr("Own moan volume"), fOwnMoanVolume, 0.0f, 1.0f, "%.2f", Tr("Used while OStim's own settings are not (see above)."));
						SliderF(Tr("Own moan interval, shortest (s)"), fOwnMoanIntervalMin, 0.1f, 10.0f, "%.1f",
							Tr("Time between moans, counted from the end of one. A voice-set entry with its own interval (a dynamic set's faster stages) overrides this."));
						SliderF(Tr("Own moan interval, longest (s)"), fOwnMoanIntervalMax, 0.1f, 15.0f, "%.1f", Tr("OStim's default is 2.5 to 4 seconds."));
					}
				}
				Check(Tr("Personality changes how often"), bOwnMoanPersonality,
					Tr("A vocal actor moans back to back, one moan right after the other. A wild actor moans about twice as often as a balanced one, a stoic one half as often, "
					"and a shy or timid one a little less."));
			}
			ComboI(Tr("Victim voice"), iVictimVoice, TrItems(kVoiceModes, 3), 3,
				Tr("Silent: nothing at all. Breathing only: hard breathing, no words. Full: the cry for help, the personality "
				"lines and the scream as well."));
			SliderF(Tr("Seconds between lines"), fInterval, 3.0f, 30.0f, "%.0f", Tr("Varies 40% either way. Panicked victims speak more often, numb ones less."));
			Check(Tr("Mute OStim dialogue on the victim"), bMuteDialogue, Tr("OStim's spoken scene comments (OActor.Mute), until the scene ends."));

			ig::SeparatorText(Tr("Call for help"));
			Check(Tr("Cry for help as it starts"), bCallForHelp,
				Tr("The victim calls out when the scene starts. This is what brings the responders below; without it nobody "
				"knows to come."));
			ComboI(Tr("Who answers"), iResponders, TrItems(kResponderModes, 3), 3,
				Tr("Guards and allies in range attack the aggressor; the victim stays in the scene. When the aggressor is the player and a "
				"guard answered, the assault also goes on the player's bounty in the victim's hold. Combat can end the OStim scene."));
			SliderF(Tr("Answer range"), fResponderRange, 256.0f, 8192.0f, "%.0f",
				Tr("How far from the scene a guard or ally can be and still hear the cry. About 2000 is a city block."));

			ig::SeparatorText(Tr("Breaking climax"));
			Check(Tr("Scream"), bBreakScream, Tr("A scream at the climax that breaks the victim, before the shocked face below."));
			SliderF(Tr("Shocked face (s)"), fShockSeconds, 0.0f, 10.0f, "%.1f", Tr("Before the vacant face of a broken victim. 0 = straight to vacant."));
		}
		ig::SeparatorText(Tr("Status"));
		ig::TextWrapped("%s", Voice::Status().c_str());
		ig::TextWrapped(Tr("Own moans: %s"), Moans::Status().c_str());
		if (ig::Button(Tr("Test cry for help"))) OnGame([]() { Voice::TestHelp(TestTarget()); });
		ig::SameLine();
		if (ig::Button(Tr("Test line"))) OnGame([]() { Voice::TestLine(TestTarget()); });
		ig::SameLine();
		if (ig::Button(Tr("Test scream"))) OnGame([]() { Voice::TestScream(TestTarget()); });
		ig::SameLine();
		if (ig::Button(Tr("Test breathing"))) OnGame([]() { Voice::TestBreath(TestTarget()); });
		ig::TextDisabled(Tr("Tests speak on the crosshair actor; they don't call anyone."));
		if (ig::Button(Tr("Test: play a voice-set moan"))) {
			OnGame([]() {
				const auto r = LipSync::PlayMoanOn(TestTarget());
				logger::info("Test moan: {}", r);
				Papyrus::Notify("OSIS: " + r);
			});
		}
		ig::SameLine();
		ig::TextDisabled(Tr("Plays a random moan from the installed OStim voice sets on the crosshair actor, the way OStim does."));
		SaveBar();
	}
#endif

	void __stdcall RenderArousal()
	{
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Arousal;
			ig::SeparatorText(Tr("Arousal"));
			ig::TextDisabled(Tr("The morph table and the body blush have their own pages: open \"Arousal\" in the list on the left to see Morphs and Body Blush under it."));
			Check(Tr("Enabled"), bEnabled, Tr("The same switch as Arousal on the General page."));
			Check(Tr("Affect player"), bAffectPlayer, Tr("Drive the player's own morphs and body blush."));
			Check(Tr("Affect nearby NPCs"), bAffectNPCs, Tr("Drive NPCs around the player too, within the limits below."));
			Check(Tr("Also outside OStim scenes"), bOutsideScenes,
				Tr("On: the body follows the arousal all the time, as Softbody Arousal did (an arousal mod's number for the player and the NPCs near them), so a body "
				"is already at its resting look when a scene starts. Off (the default): morphs and body blush only exist while an OStim scene is running, "
				"and everything is put back after it (or after the slow fade, below)."));
			Check(Tr("Arousal features slowly fade after scene (may cause increased GPU load)"), bFadeAfterScene,
				Tr("Off (the default): the body morphs and the body blush are put back the moment the scene ends. On: they ease back over the next several seconds, at the Resolution half-life below, and are put back after that. The blush is drawn as extra copies of the body, so keeping it up after the scene costs GPU for as long as it fades. Does not matter while 'Also outside OStim scenes' is on, which keeps them following the arousal."));
			Check(Tr("Pause a female body's morphs and blush around a penis in the scene"), bPauseOnOral,
				Tr("For a female-bodied actor who has a penis (a futa: from the start of the scene when the scene gives her a man's role, otherwise once it gives her one) or who has her mouth on one (a blowjob): "
				"her body morphs and blush are left as they are for the rest of the scene, and catch up afterwards. Every morph change refreshes the whole body in RaceMenu, about once a second, which "
				"can upset what is attached (an SMP head's lips then stop wrapping around a penis, whether it is her mouth or her penis). A male body is never touched by this, so nothing changes for one."));
			if (bOutsideScenes) {
				ig::TextColored(kWarn, Tr("Warning: this can use a lot of resources."));
				ig::TextWrapped(Tr("It keeps the player and up to %d nearby NPCs updated all the time you play, scene or not: body morphs, and the body "
				                "blush's overlays, which the renderer draws as extra copies of each body. That can cost CPU and GPU and cause stutters, "
				                "most with a crowd about, many RaceMenu body overlay slots, or a heavy body mesh. If the game stutters between scenes, "
				                "turn this off, or lower the NPC limit below."), iMaxNPCs);
			}
			ComboI(Tr("Arousal source"), iSource, TrItems(kSources, 4), 4,
				Tr("Where the arousal number comes from. Auto takes OSL Aroused if it is installed, then SLO Aroused NG, then "
				"OStim excitement on its own. The Status page says which was found."));
			SliderF(Tr("Intensity"), fIntensity, 0.0f, 2.0f, "%.2f", Tr("Multiplier on every morph's change and the body blush."));
			SliderI(Tr("Max NPCs"), iMaxNPCs, 0, 20, Tr("At most this many NPCs are tracked at once. Each one costs morph work."));
			SliderF(Tr("NPC radius"), fRadius, 500.0f, 8000.0f, "%.0f", Tr("NPCs farther from the player than this are left alone."));
			SliderF(Tr("Update interval (s)"), fInterval, 0.25f, 10.0f, "%.2f",
				Tr("Seconds between arousal recalculations. Lower reacts sooner and costs more; the morphs are smoothed in "
				"between either way."));

			ig::SeparatorText(Tr("Scene factors"));
			Check(Tr("OStim excitement is an arousal floor in scenes"), bOStimExcitement,
				Tr("During a scene the body never reads below OStim's excitement, however low the arousal mod has them. Off: "
				"an actor with no tracked arousal stays flat through the whole scene."));
			Check(Tr("Climax / edging / afterglow"), bSceneFactors,
				Tr("An orgasm pushes to full engorgement for the hold time; edging holds high; afterwards the level eases back to the reported arousal, never to zero."));
			SliderF(Tr("Climax hold (s)"), fClimaxHold, 0.0f, 30.0f, "%.0f",
				Tr("Seconds at full engorgement after an orgasm before it starts easing back."));
			Check(Tr("Personality shapes the response"), bPersonality, Tr("Vocal, dominant, crazed and wild engorge faster, stoic slower; shy and timid flush harder."));

			ig::SeparatorText(Tr("Physiological response"));
			SliderF(Tr("Engorgement half-life (s)"), fRiseHalfLife, 1.0f, 120.0f, "%.0f",
				Tr("Seconds to cover half the distance to the target while the level is rising."));
			SliderF(Tr("Resolution half-life (s)"), fFallHalfLife, 1.0f, 600.0f, "%.0f",
				Tr("The same while it falls. Longer than the rise on purpose: a body settles slower than it responds."));

			ig::SeparatorText(Tr("Shape of the response"));
			Check(Tr("Shape the response"), bShapedResponse,
				Tr("How much of each morph, body blush and genital bend shows. On: a floor as soon as the actor is aroused, a logarithmic rise "
				"(quick at first, then flattening) to a ceiling through the build-up, a lift towards the top only in the last seconds before an "
				"orgasm, and the full range only at the orgasm. Off: the old curve, where every morph reached its maximum early and stayed there."));
			if (bShapedResponse) {
				SliderF(Tr("Floor"), fResponseFloor, 0.0f, 1.0f, "%.2f",
					Tr("The share of each morph's range that shows as soon as it is engaged: apparent, not exaggerated. A morph still waits for its own "
					"start level before it moves at all."));
				SliderF(Tr("Ceiling until the last seconds"), fResponseCeiling, 0.0f, 0.95f, "%.2f",
					Tr("The most that shows through the build-up, however high the arousal. The rise towards it is logarithmic: quick early, flat later."));
				SliderF(Tr("Last seconds before orgasm"), fPeakWindow, 1.0f, 30.0f, "%.0f",
					Tr("The lift from the ceiling to the top begins this many seconds before the orgasm, as estimated from how fast OStim excitement is "
					"rising. Full only once the orgasm happens. With no scene there is no orgasm to wait for, so the ceiling holds."));
			}
			SliderF(Tr("Stoic: response at rest"), fStoicRest, 0.0f, 0.6f, "%.2f",
				Tr("A stoic is not excited by sex: only purely physiological reactions show, and this is the share of each range that does. "
				"A stoic blushes - the face and the body alike - only in the last seconds before the orgasm and during it."));
			SliderF(Tr("Stoic: response at the peak"), fStoicPeak, 0.0f, 0.95f, "%.2f",
				Tr("The most a stoic's body shows, in the last seconds before an orgasm and for the first four seconds of it; it then falls "
				"back to the rest level within a few seconds, and the blush goes with it."));
		}
		ig::SeparatorText(Tr("Affected actors"));
		const auto rows = Arousal::Snapshot();
		if (rows.empty()) ig::TextDisabled(Tr("None right now."));
		if (!rows.empty() && BeginRows("arousal actors")) {
			for (const auto& r : rows) {
				ig::TableNextRow();
				ig::TableNextColumn();
				ig::Text("%s", r.name.c_str());
				ig::TableNextColumn();
				ig::Text(Tr("arousal %3.0f  target %3.0f%%  level %3.0f%%  shown %3.0f%%  (%s)"), r.arousal, r.target * 100.0f, r.level * 100.0f, r.shown * 100.0f, r.why.c_str());
			}
			ig::EndTable();
		}
		if (ig::Button(Tr("Clear all morphs now"))) Arousal::RequestClearAll();
		SaveBar();
	}

	void __stdcall RenderMorphs()
	{
		ig::TextWrapped(Tr("Each row is a GT Softbody BodySlide slider. It holds at Rest while unaroused, starts moving when the response reaches Start, "
		                "reaches Max at Full, and eases in between. The body must be built with \"Build Morphs\" checked."));
		{
			std::scoped_lock l(Settings::lock);
			auto& morphs = Settings::Arousal::morphs;
			int removeAt = -1;
			for (size_t i = 0; i < morphs.size(); ++i) {
				auto& m = morphs[i];
				ig::PushID(static_cast<int>(i));
				if (ig::Checkbox("##on", &m.enabled)) g_dirty = true;
				ig::SameLine();
				ig::SeparatorText(m.name.c_str());
				SliderF(Tr("Start"), m.start, 0.0f, 1.0f, "%.2f", Tr("Response level where this slider starts to move."));
				SliderF(Tr("Full"), m.full, 0.0f, 1.0f, "%.2f", Tr("Response level where it reaches Max."));
				SliderF(Tr("Rest"), m.rest, -1.0f, 1.5f, "%.2f", Tr("Where the slider sits on an unaroused body."));
				SliderF(Tr("Max"), m.max, -1.0f, 1.5f, "%.2f", Tr("Where it sits at full response. Negative is allowed: some sliders "
					"read the other way round."));
				ComboI(Tr("Body"), m.sex, TrItems(kBodySexes, 3), 3, Tr("CBBE/3BA slider names mean nothing on a male body, so the stock rows are female "
					"only. Add rows set to Male if your male body has morphs worth driving."));
				ComboI(Tr("Body type"), m.type, TrItems(kBodyTypes, 3), 3, Tr("UBE has its own sliders and its own UV map. A row set to CBBE / 3BA or to UBE only touches that body, "
					"which is how one table serves both; Any applies to every body."));
				if (m.full <= m.start) m.full = std::min(1.0f, m.start + 0.01f);
				if (ig::Button(Tr("Remove"))) removeAt = static_cast<int>(i);
				ig::PopID();
			}
			if (removeAt >= 0) {
				morphs.erase(morphs.begin() + removeAt);
				g_dirty = true;
			}
			ig::SeparatorText(Tr("Add slider"));
			ig::InputText(Tr("Slider name"), g_newName, sizeof(g_newName));
			ig::SameLine();
			if (ig::Button(Tr("Add")) && g_newName[0]) {
				morphs.push_back({ g_newName, 0.3f, 0.9f, 0.3f });
				g_newName[0] = '\0';
				g_dirty = true;
			}
			if (ig::Button(Tr("Restore default table"))) {
				morphs = Settings::Arousal::DefaultMorphs();
				g_dirty = true;
			}
			ig::SameLine();
			if (ig::Button(Tr("Add the UBE rows"))) {
				for (auto& u : Settings::Arousal::UbeMorphs()) {
					if (std::ranges::none_of(morphs, [&](const auto& m) { return m.name == u.name && m.type == u.type; })) morphs.push_back(std::move(u));
				}
				g_dirty = true;
			}
			ig::SetItemTooltip(Tr("Adds UBE's own sliders (NipplesPerkiness, AreolaErection, ClitorisErection and so on), set to UBE bodies only, to a table that has none. "
				"They are a first estimate: tune them in the game."));
		}
		SaveBar();
	}

	void __stdcall RenderBlush()
	{
		ig::TextWrapped(Tr("Fades Body Blushing (iAmChe) overlays in with the arousal level. Each region takes one RaceMenu \"Body [Ovl#]\" slot, "
		                "starting at First slot. Colour is chosen per race; beast races and vampires are skipped."));
		const int have = Arousal::BodyOverlaySlots();
		{
			std::scoped_lock l(Settings::lock);
			using namespace Settings::Arousal;
			Check(Tr("Enable body blushing"), bBlush,
				Tr("Needs Body Blushing (iAmChe) installed for the textures, unless every row below points at your own. UBE bodies use their own rows (below), "
				"from textures on UBE's UV map."));
			SliderI(Tr("First slot"), iOverlayFirstSlot, 0, 31, Tr("Slots below this are left for other overlay mods."));
			SliderI(Tr("Slots to use"), iOverlaySlots, 0, 16,
				Tr("How many regions can show at once. Each takes one body overlay slot, so this is also how many slots are claimed."));
			const int needed = iOverlayFirstSlot + iOverlaySlots;
			if (needed > have) {
				ig::TextColored(kWarn, Tr("RaceMenu has %d body overlay slots; this needs %d."), have, needed);
				ig::TextColored(kWarn, Tr("Set [Overlays/Body] iNumOverlays=%d in skee64.ini and restart."), needed);
			}
			int removeAt = -1;
			for (size_t i = 0; i < blushes.size(); ++i) {
				auto& b = blushes[i];
				ig::PushID(static_cast<int>(i) + 1000);
				if (ig::Checkbox("##on", &b.enabled)) g_dirty = true;
				ig::SameLine();
				ig::SeparatorText(b.name.c_str());
				SliderF(Tr("Start"), b.start, 0.0f, 1.0f, "%.2f", Tr("Response level where this region starts to show."));
				SliderF(Tr("Full"), b.full, 0.0f, 1.0f, "%.2f", Tr("Response level where it reaches Max."));
				SliderF(Tr("Max"), b.max, 0.0f, 1.0f, "%.2f", Tr("Overlay opacity at full response, before the per-race multiplier."));
				if (b.full <= b.start) b.full = std::min(1.0f, b.start + 0.01f);
				{
					char tex[200];
					strncpy_s(tex, b.texture.c_str(), _TRUNCATE);
					if (ig::InputText(Tr("Texture"), tex, sizeof(tex))) {
						b.texture = tex;
						g_dirty = true;
					}
					ig::SetItemTooltip(Tr("Empty: use Body Blushing's region of this name. Otherwise a path under Data\textures, "
					                   "e.g. actors\\character\\overlays\\MyBlush\\chest.dds"));
				}
				ComboI(Tr("Body"), b.sex, TrItems(kBodySexes, 3), 3, Tr("Body Blushing's textures are painted on the female UV, so the stock rows are "
					"female only. A male body needs its own textures: add rows, set this to Male and point them at your files."));
				ComboI(Tr("Body type"), b.type, TrItems(kBodyTypes, 3), 3, Tr("Body Blushing is painted on the CBBE / 3BA UV map; UBE has a different one, so its regions need textures converted to it. "
					"A row set to UBE only paints UBE bodies, and one set to CBBE / 3BA never does, so the two sets of textures can sit side by side."));
				{
					bool custom = b.tint >= 0;
					if (ig::Checkbox(Tr("Own colour"), &custom)) {
						b.tint = custom ? 0xFF2030 : -1;
						g_dirty = true;
					}
					ig::SetItemTooltip(Tr("Off: the per-race colour. On: this region keeps the colour below, even on a race that would "
					                   "otherwise not blush at all."));
					if (b.tint >= 0) {
						float col[3]{ ((b.tint >> 16) & 0xFF) / 255.0f, ((b.tint >> 8) & 0xFF) / 255.0f, (b.tint & 0xFF) / 255.0f };
						if (ig::ColorEdit3(Tr("Colour"), col)) {
							b.tint = (static_cast<std::int32_t>(col[0] * 255.0f + 0.5f) << 16) |
							         (static_cast<std::int32_t>(col[1] * 255.0f + 0.5f) << 8) |
							         static_cast<std::int32_t>(col[2] * 255.0f + 0.5f);
							g_dirty = true;
						}
					}
				}
				if (ig::Button(Tr("Remove"))) removeAt = static_cast<int>(i);
				ig::PopID();
			}
			if (removeAt >= 0) {
				blushes.erase(blushes.begin() + removeAt);
				g_dirty = true;
			}
			ig::SeparatorText(Tr("Add region"));
			ig::InputText(Tr("Texture name"), g_newName, sizeof(g_newName));
			ig::SetItemTooltip(Tr("e.g. Blush_Belly_Upper, Blush_Flanks, Blush_Ass, Blush_Back_Upper"));
			ig::SameLine();
			if (ig::Button(Tr("Add")) && g_newName[0]) {
				blushes.push_back({ g_newName, 0.4f, 0.9f, 0.7f });
				g_newName[0] = '\0';
				g_dirty = true;
			}
			if (ig::Button(Tr("Restore default regions"))) {
				blushes = DefaultBlushes();
				g_dirty = true;
			}
			ig::SameLine();
			if (ig::Button(Tr("Add the UBE regions"))) {
				for (auto& u : Settings::Arousal::UbeBlushes()) {
					if (std::ranges::none_of(blushes, [&](const auto& b) { return b.name == u.name && b.type == u.type; })) blushes.push_back(std::move(u));
				}
				g_dirty = true;
			}
			ig::SetItemTooltip(Tr("Adds the same regions for UBE bodies, reading textures from actors\\Character\\Overlays\\CheeseBlushOverlays_UBE. Put Body Blushing's textures, "
				"converted to the UBE UV map, there; a region whose texture is missing is skipped."));

			ig::SeparatorText(Tr("Per-race visibility"));
			ig::TextWrapped(Tr("The overlays are one grey texture tinted per race, so the same opacity looks subtle on dark skin and "
			                "overpowering on pale skin. These multiply the alpha for that race. The name is matched anywhere in the "
			                "race's editor ID, so \"nord\" also covers modded Nord variants; the first match wins, and a race with no "
			                "row here stays at 1.00."));
			int removeRace = -1;
			for (size_t i = 0; i < raceBlush.size(); ++i) {
				auto& r = raceBlush[i];
				ig::PushID(static_cast<int>(i) + 2000);
				SliderF(r.race.c_str(), r.mult, 0.0f, 3.0f, "%.2fx", Tr("Multiplies the body blush opacity for this race."));
				ig::SameLine();
				if (ig::Button(Tr("Remove"))) removeRace = static_cast<int>(i);
				ig::PopID();
			}
			if (removeRace >= 0) {
				raceBlush.erase(raceBlush.begin() + removeRace);
				g_dirty = true;
			}
			ig::InputText(Tr("Race name"), g_newRace, sizeof(g_newRace));
			ig::SetItemTooltip(Tr("Part of the race's editor ID, lower case: nord, redguard, darkelf, orc, highelf..."));
			ig::SameLine();
			if (ig::Button(Tr("Add race")) && g_newRace[0]) {
				std::string id = g_newRace;
				std::ranges::transform(id, id.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
				raceBlush.push_back({ id, 1.0f });
				g_newRace[0] = '\0';
				g_dirty = true;
			}
			if (ig::Button(Tr("Restore default multipliers"))) {
				raceBlush = DefaultRaceBlush();
				g_dirty = true;
			}
			if (auto* a = CrosshairActor()) {
				if (auto* race = a->GetRace()) {
					if (const char* id = race->GetFormEditorID(); id && *id) {
						ig::TextDisabled(Tr("Crosshair actor's race: %s"), id);
					}
				}
			}
		}
		SaveBar();
	}
}

void UI::Register()
{
	if (!SKSEMenuFramework::IsInstalled()) {
		logger::info("SKSE Menu Framework not installed - configure via OSIS.ini instead.");
		return;
	}
	SKSEMenuFramework::SetSection("OSIS");
	SKSEMenuFramework::AddSectionItem(Tr("Status"), RenderStatus);
	SKSEMenuFramework::AddSectionItem(Tr("General"), RenderGeneral);
	SKSEMenuFramework::AddSectionItem(Tr("Faces"), RenderFaces);
	SKSEMenuFramework::AddSectionItem(Tr("Director"), RenderDirector);
	SKSEMenuFramework::AddSectionItem(Tr("Personality"), RenderPersonality);
	SKSEMenuFramework::AddSectionItem(Tr("Body"), RenderBody);
	SKSEMenuFramework::AddSectionItem(Tr("Living Skin"), RenderSkin);
	SKSEMenuFramework::AddSectionItem(Tr("Lip-Sync"), RenderLipSync);
#if !OSIS_LITE
	SKSEMenuFramework::AddSectionItem(Tr("Victim Voice"), RenderVoice);
#endif
	SKSEMenuFramework::AddSectionItem(Tr("Arousal"), RenderArousal);
	SKSEMenuFramework::AddSectionItem(Tr("Arousal/Morphs"), RenderMorphs);
	SKSEMenuFramework::AddSectionItem(Tr("Arousal/Body Blush"), RenderBlush);
}
