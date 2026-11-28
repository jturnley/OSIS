// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "GlyphPatch.h"

#include "PCH.h"
#include "SKSEMenuFramework.h"

namespace
{
	// Every CJK character the localized UI uses that sits outside ImGui's
	// "Chinese Simplified Common" table (2500 characters). Sorted into ranges at runtime.
	constexpr const char* kExtraChars =
		"亢侣俏倔吟吻呻咒咧哼唾噙壑妆尔屁屏崩帧弛弧怯恪懦抿掷擎敛枴沓泣涩涵淌渲溃溺滞烁焙痴瘆睑瞄瞥瞪瞬绷缀罕肛舔蜷衷裸讶谓豫赋趾轴辑酝钮颊颌频骰骼";

	// The table we extend is writable static storage inside the framework's ImGui. Writing into
	// foreign static memory is only safe when we can prove the exact layout, so fingerprint the
	// upstream table this project's SDK is built against (imgui's ChineseSimplifiedCommon: 6 base
	// pairs ending 0xFFFD, then 1906 converted pairs, then the terminator at 3825; capacity
	// 12 + 2*2500 + 1 = 5013). SKSE Menu Framework 3 ships a different build - it covers Chinese
	// fully on its own (EnableChinese=true in SKSEMenuFramework.ini) and must not be patched.
	constexpr std::size_t kExpectedEnd = 3825;
	constexpr std::size_t kCapacity = 5013;

	bool RangeCovers(const ImGuiMCP::ImWchar* a_table, std::uint32_t a_cp)
	{
		for (const ImGuiMCP::ImWchar* r = a_table; r[0] && r[1]; r += 2) {
			if (r[0] <= a_cp && a_cp <= r[1]) return true;
		}
		return false;
	}

	// True only when the buffer is the upstream table we know.
	bool TableMatchesUpstream(const ImGuiMCP::ImWchar* a_table, std::size_t a_end)
	{
		if (a_end != kExpectedEnd) return false;
		if (a_table[10] != 0xFFFD || a_table[11] != 0xFFFD) return false;
		// first three converted pairs, and the last one before the terminator
		if (a_table[12] != 19968 || a_table[13] != 19969 || a_table[14] != 19971 || a_table[15] != 19971) return false;
		if (a_table[16] != 19975 || a_table[17] != 19979) return false;
		if (a_table[a_end - 3] != 40863 || a_table[a_end - 2] != 40863) return false;
		return true;
	}

	void AppendPairs(std::vector<ImGuiMCP::ImWchar>& a_out, const std::vector<std::uint32_t>& a_sorted)
	{
		std::size_t i = 0;
		while (i < a_sorted.size()) {
			std::size_t j = i + 1;
			while (j < a_sorted.size() && a_sorted[j] == a_sorted[j - 1] + 1) ++j;
			a_out.push_back(static_cast<ImGuiMCP::ImWchar>(a_sorted[i]));
			a_out.push_back(static_cast<ImGuiMCP::ImWchar>(a_sorted[j - 1]));
			i = j;
		}
	}
}

namespace UI
{
	void ExtendChineseGlyphRanges()
	{
		using RangeFunc = const ImGuiMCP::ImWchar* (*)();
		auto* func = GetMenuFrameworkFunction<RangeFunc>("ImFontAtlas_GetGlyphRangesChineseSimplifiedCommon");
		if (!func) return;  // no framework (or an API change): fall back to its stock coverage

		const ImGuiMCP::ImWchar* table = func();  // builds the framework's static table on first call
		if (!table) return;

		// Collect the characters we need that the table does not already cover.
		std::vector<std::uint32_t> wanted;
		for (const char* p = kExtraChars; *p;) {
			const auto cp = static_cast<std::uint8_t>(*p);
			std::size_t len = 1;
			if ((cp & 0xE0) == 0xC0) len = 2;
			else if ((cp & 0xF0) == 0xE0) len = 3;
			else if ((cp & 0xF8) == 0xF0) len = 4;
			std::uint32_t codepoint = cp & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
			for (std::size_t k = 1; k < len && p[k]; ++k) codepoint = (codepoint << 6) | (static_cast<std::uint8_t>(p[k]) & 0x3F);
			if (codepoint >= 0x4E00 && !RangeCovers(table, codepoint)) wanted.push_back(codepoint);
			p += len;
		}
		if (wanted.empty()) return;

		// Find the terminator: the base and converted sections hold no zero values.
		std::size_t end = 0;
		while (table[end] != 0) ++end;
		if (!TableMatchesUpstream(table, end)) {
			// A different framework build (SKSE Menu Framework 3, for one): its table is not ours to
			// touch, and it can cover Chinese by itself - see SKSEMenuFramework.ini [Fonts].
			logger::info("Chinese glyph extension skipped: unrecognized menu-framework glyph table ({} entries). "
			             "If Chinese text shows as '?', set EnableChinese=true under [Fonts] in SKSEMenuFramework.ini.",
				end);
			return;
		}

		std::vector<ImGuiMCP::ImWchar> pairs;
		std::sort(wanted.begin(), wanted.end());
		AppendPairs(pairs, wanted);
		if (end + pairs.size() + 1 > kCapacity) {
			logger::warn("Chinese glyph extension skipped: not enough room in the glyph range table");
			return;
		}

		// The buffer is writable static storage; grow the used area, keep the terminator last.
		auto* dst = const_cast<ImGuiMCP::ImWchar*>(table);
		for (std::size_t k = 0; k < pairs.size(); ++k) dst[end + k] = pairs[k];
		dst[end + pairs.size()] = 0;
		logger::info("Extended the menu font's Chinese glyph ranges with {} character(s)", pairs.size() / 2);
	}
}
