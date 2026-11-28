// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "I18n.h"

#include "PCH.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace
{
	struct StringHash
	{
		using is_transparent = void;
		std::size_t operator()(std::string_view a_text) const { return std::hash<std::string_view>{}(a_text); }
	};
	using Dictionary = std::unordered_map<std::string, std::string, StringHash, std::equal_to<>>;

	// Everything lives behind lazy function-local statics: this plugin must not run any dynamic
	// initializers at DLL_PROCESS_ATTACH (a namespace-scope std::atomic<std::shared_ptr<>> here
	// made the whole DLL fail to load under Skyrim with ERROR_DLL_INIT_FAILED).
	struct State
	{
		std::shared_ptr<const Dictionary> dictionary = std::make_shared<const Dictionary>();
		std::vector<std::shared_ptr<const Dictionary>> retired;  // keep Tr results valid after a switch
		std::string language = "en";
	};

	State& GetState()
	{
		static State state;
		return state;
	}

	std::mutex& StateLock()
	{
		static std::mutex lock;
		return lock;
	}
}

namespace
{
	// Parse one dictionary file into a_target. Missing files are fine (they just contribute
	// nothing); a malformed file is logged and skipped. Returns the number of entries merged.
	std::size_t LoadJsonInto(const std::filesystem::path& a_file, Dictionary& a_target)
	{
		std::error_code ec;
		if (!std::filesystem::exists(a_file, ec)) return 0;
		std::ifstream in(a_file, std::ios::binary);
		if (!in) {
			logger::error("I18n: could not open {}", a_file.string());
			return 0;
		}
		std::size_t count = 0;
		try {
			// Our shipped dictionaries carry // comments; ignore_comments keeps user-made ones working too.
			const auto json = nlohmann::json::parse(in, nullptr, true, true);
			if (json.is_object()) {
				for (const auto& [key, value] : json.items()) {
					if (value.is_string()) {
						a_target[key] = value.get<std::string>();
						++count;
					}
				}
			} else {
				logger::error("I18n: {} is not a JSON object", a_file.string());
			}
		} catch (const std::exception& e) {
			logger::error("I18n: could not parse {}: {}", a_file.string(), e.what());
		}
		return count;
	}
}

namespace I18n
{
	void SetLanguage(std::string_view a_code)
	{
		// Two layers: en.json is the base (the English display text, so it can be corrected or
		// updated without a rebuild), and the selected language's file overlays it. Whatever a
		// dictionary does not cover falls back to the source key, which is the English text the
		// code was built with - so a fresh upstream string simply shows up in English until it is
		// translated.
		auto merged = std::make_shared<Dictionary>();
		std::string code{ a_code.empty() ? "en" : a_code };
		const std::filesystem::path dir = "Data/SKSE/Plugins/OSIS/lang";
		const auto base = LoadJsonInto(dir / "en.json", *merged);
		std::size_t overlay = 0;
		if (code != "en") overlay = LoadJsonInto(dir / (code + ".json"), *merged);
		logger::info("I18n: language '{}' with {} overlay entr{} on {} base entr{} ({})", code, overlay,
			overlay == 1 ? "y" : "ies", base, base == 1 ? "y" : "ies", merged->size());

		auto& state = GetState();
		std::scoped_lock l(StateLock());
		state.retired.push_back(std::move(state.dictionary));  // pointers handed out by Tr stay valid
		state.dictionary = std::move(merged);
		state.language = code;
	}

	std::string Language()
	{
		std::scoped_lock l(StateLock());
		return GetState().language;
	}

	const char* Tr(std::string_view a_key)
	{
		std::scoped_lock l(StateLock());
		const auto& dictionary = *GetState().dictionary;
		if (auto it = dictionary.find(a_key); it != dictionary.end()) return it->second.c_str();
		return a_key.data();
	}
}
