// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#pragma once

#include <string>
#include <string_view>
#include <tuple>
#include <utility>

// Interface translations. Dictionaries live at Data/SKSE/Plugins/OSIS/lang/: en.json holds the
// English display text (the base layer, so English can be corrected or updated without a
// rebuild), and <code>.json overlays it for the selected language (Settings::General::sLanguage,
// switchable live on the General page). A key that no dictionary covers falls back to the source
// key, which is the English text the code was built with. Rebuild the dictionaries with
// tools/i18n_sync.py after changing Tr() strings.
namespace I18n
{
	// Load en.json plus <a_code>.json and install the merged dictionary ("en" or unknown codes
	// use the base layer alone).
	void SetLanguage(std::string_view a_code);
	[[nodiscard]] std::string Language();

	// Translate one UI string (the English source text). The returned pointer stays valid for the
	// rest of the process, so it can serve directly as a printf/format template, a widget label or
	// a combo item. Untranslated keys come back unchanged.
	[[nodiscard]] const char* Tr(std::string_view a_key);

	// std::format's first argument must be a compile-time string, and Tr's is not. Fmt is that
	// bridge: Fmt(Tr("... {} ..."), args...) formats the translated template at runtime. Args are
	// decay-copied first, so temporaries (a std::string from GetDisplayFullName, say) are fine.
	template <class... Args>
	[[nodiscard]] std::string Fmt(std::string_view a_fmt, Args&&... a_args)
	{
		const std::tuple<std::decay_t<Args>...> args{ std::forward<Args>(a_args)... };
		return [&]<std::size_t... I>(std::index_sequence<I...>) {
			return std::vformat(a_fmt, std::make_format_args(std::get<I>(args)...));
		}(std::index_sequence_for<Args...>{});
	}
}
