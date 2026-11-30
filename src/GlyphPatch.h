// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#pragma once

namespace UI
{
	// The Chinese localization uses a few dozen characters beyond SKSE Menu Framework's
	// "Chinese Simplified Common" glyph ranges; without them the menu shows '?' boxes.
	// This extends the framework's range table before it rasterizes its font atlas.
	void ExtendChineseGlyphRanges();
}
