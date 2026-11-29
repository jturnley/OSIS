// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#pragma once

#include <format>
#include <mutex>
#include <string>
#include <string_view>
#include <tuple>
#include <unordered_set>
#include <utility>
#include <vector>

// Interface translations. Dictionaries live at Data/SKSE/Plugins/OSIS/lang/: en.json is the
// base layer (the English display text, so English can be corrected or updated without a
// rebuild), and <code>.json overlays it for the selected language. A key that no dictionary
// covers falls back to the source key, which is the English text the code was built with.
//
// Languages are discovered by scanning the directory: dropping a <code>.json into lang/ adds
// it to the picker without any code change. Each file may self-name with a "$name" entry
// (e.g. "$name": "简体中文") - the picker always shows a language in its own words.
//
// The language is a setting (Settings::General::sLanguage), switchable live on the General
// page. "auto" (or an unknown code) resolves through the game's own language
// (Skyrim.ini [General] sLanguage, CHINESE -> zh-CN and friends) and finally to English.
namespace I18n
{
	struct LanguageInfo
	{
		std::string code;  // the file stem, e.g. "zh-CN" - the value sLanguage stores
		std::string name;  // display name, the file's "$name" or the code
	};

	// Languages available in lang/ (including the en base), with a short TTL cache.
	[[nodiscard]] std::vector<LanguageInfo> AvailableLanguages();

	// Load en.json plus <a_code>.json and install the merged dictionary. "auto" resolves
	// through the game language; an unknown code or a failed load falls back to English.
	void SetLanguage(std::string_view a_code);
	[[nodiscard]] std::string Language();

	// Translate one UI string (the English source text). The returned pointer stays valid for
	// the rest of the process, so it can serve directly as a printf/format template, a widget
	// label or a combo item. Untranslated keys come back unchanged.
	[[nodiscard]] const char* Tr(std::string_view a_key);

	namespace Detail
	{
		// A translation that lost or mangled its format placeholders is reported once per key;
		// the call falls back to the English source text instead of throwing every frame.
		inline void LogBadTemplate(std::string_view a_key)
		{
			static std::mutex lock;
			static std::unordered_set<std::string> reported;
			std::scoped_lock l(lock);
			if (reported.emplace(a_key).second) {
				SKSE::log::error("I18n: the translation of \"{}\" lost or changed its format placeholders; the English text is used instead", a_key);
			}
		}
	}

	// std::format's first argument must be a compile-time string, and dictionary values are
	// runtime data, so translated format templates go through FmtTr: it looks the key up, then
	// formats the translation with std::vformat. Args are decay-copied first, so temporaries
	// (a std::string from GetDisplayFullName, say) are fine. If a translation lost or mangled
	// its placeholders, the call falls back to the English source text and logs once.
	template <class... Args>
	[[nodiscard]] std::string FmtTr(std::string_view a_key, Args&&... a_args)
	{
		const std::tuple<std::decay_t<Args>...> args{ std::forward<Args>(a_args)... };
		const auto attempt = [&]<std::size_t... I>(std::index_sequence<I...>, std::string_view a_template) {
			return std::vformat(a_template, std::make_format_args(std::get<I>(args)...));
		};
		const std::string translated = Tr(a_key);
		try {
			return attempt(std::index_sequence_for<Args...>{}, translated);
		} catch (const std::format_error&) {
			Detail::LogBadTemplate(a_key);
			return attempt(std::index_sequence_for<Args...>{}, a_key);  // the English source text
		}
	}
}
