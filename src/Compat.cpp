// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "Compat.h"

#include "Papyrus.h"
#include "Settings.h"

namespace Compat
{
	namespace
	{
		std::array<bool, kCount> g_yield{};
		std::array<std::string, kCount> g_reason;
		std::vector<std::string> g_conflicts;
		bool g_ddf = false;
		bool g_ahegao = false;
		bool g_odf = false;
		bool g_notified = false;

		constexpr std::array<const char*, kCount> kModuleName{ "Faces", "Body", "Living Skin", "Lip-Sync", "Arousal" };
	}

	void Detect()
	{
		auto* dh = RE::TESDataHandler::GetSingleton();
		auto plugin = [&](const char* name, Module m) {
			if (dh && dh->LookupModByName(name)) {
				g_yield[m] = true;
				g_reason[m] = I18n::Fmt(Tr("stood down: {} is active"), name);
				g_conflicts.push_back(I18n::Fmt(Tr("{} is active: the {} module is off"), name, Tr(kModuleName[m])));
			}
		};
		// The original OSED mods, then this project's Papyrus fallback (renamed so it never
		// overwrites the originals).
		plugin("OStimExpressionDirector.esp", kFace);
		plugin("OSED_Body.esp", kBody);
		plugin("OSED_LivingSkin.esp", kSkin);
		plugin("OSED_LipSync.esp", kLipSync);
		plugin("OSED Reborn Core.esp", kFace);
		plugin("OSED Reborn Body.esp", kBody);
		plugin("OSED Reborn Living Skin.esp", kSkin);
		plugin("OSED Reborn Lip-Sync.esp", kLipSync);
		if (GetModuleHandleW(L"SoftbodyArousal.dll")) {
			g_yield[kArousal] = true;
			g_reason[kArousal] = Tr("stood down: SoftbodyArousal.dll is loaded");
			g_conflicts.push_back(Tr("SoftbodyArousal.dll is loaded: the Arousal module is off"));
		}
		for (const auto& c : g_conflicts) logger::warn("{} (disable that mod to use the DLL's version)", c);
		// Not an old version of ours, just another mod that moves the mouth; see LipSync::bYieldToDDF.
		std::error_code odfEc;
		g_odf = std::filesystem::exists("Data/SKSE/Plugins/ODF_distribution_rules", odfEc);
		if (g_odf) logger::info("Overlay Distribution Framework is installed: it claims overlay slots of its own");
		g_ddf = dh && dh->LookupModByName("TMS_DynamicDialogue.esp");
		if (g_ddf) logger::info("Dynamic Dialogue Framework is active: Lip-Sync leaves an actor's mouth to a line DDF is speaking (bYieldToDDF), and syncs the moans between lines");
		g_ahegao = dh && dh->LookupModByName("AhegaoExpressions.esp");
		logger::info("Ahegao Expressions {}", g_ahegao ? "is installed: the Faces module stands down while bAhegaoAutoYield is on" : Tr("not found"));
	}

	// Read without Settings::lock: callers hold other modules' locks, and a stale bool is harmless.
	bool AhegaoInstalled() { return g_ahegao; }

	bool AhegaoYield() { return Settings::Face::bAhegaoModYield || (Settings::Face::bAhegaoAutoYield && g_ahegao); }

	bool Disabled(Module m)
	{
		if (g_yield[m]) return true;
		if (m == kFace) return AhegaoYield();
		return false;
	}

	std::string Reason(Module m)
	{
		if (g_yield[m]) return g_reason[m];
		if (m == kFace && AhegaoYield()) return g_ahegao ? Tr("stood down: Ahegao Expressions is installed") : Tr("stood down: set to always yield to an ahegao mod");
		return {};
	}

	bool DDFActive() { return g_ddf; }

	bool ODFActive() { return g_odf; }

	std::vector<std::string> Conflicts() { return g_conflicts; }

	void NotifyOnce()
	{
		if (g_notified || g_conflicts.empty()) return;
		g_notified = true;
		Papyrus::Notify(I18n::Fmt(Tr("OSIS: {} old mod(s) still active; see the Status page."), g_conflicts.size()));
	}
}
