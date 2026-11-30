// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "I18n.h"

#include "PCH.h"

#include <chrono>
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

	constexpr auto kLangDir = "Data/SKSE/Plugins/OSIS/lang";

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

	// Keys starting with '$' are metadata ("$name"), never display text.
	bool IsMetadata(std::string_view a_key) { return !a_key.empty() && a_key[0] == '$'; }

	// Parse one dictionary file into a_target. Missing files contribute nothing; a malformed
	// file is logged and skipped. Returns the number of display entries merged.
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
					if (value.is_string() && !IsMetadata(key)) {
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

	std::string SelfName(const nlohmann::json& a_json)
	{
		// std::string by value: a string_view here would point into a dead temporary.
		if (a_json.is_object()) {
			const auto it = a_json.find("$name");
			if (it != a_json.end() && it->is_string()) return it->get<std::string>();
		}
		return {};
	}

	// The Skyrim.ini language (RE::GetINISetting("sLanguage:General")) mapped to our codes.
	std::string GameLanguage()
	{
		const RE::Setting* setting = nullptr;
		try {
			setting = RE::GetINISetting("sLanguage:General");
		} catch (...) {
			return "en";
		}
		if (!setting) return "en";
		std::string value{ setting->GetString() };
		for (auto& c : value) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
		if (value == "CHINESE") return "zh-CN";
		if (value == "TAIWANESE") return "zh-TW";
		if (value == "JAPANESE") return "ja";
		if (value == "KOREAN") return "ko";
		if (value == "FRENCH") return "fr";
		if (value == "GERMAN") return "de";
		if (value == "ITALIAN") return "it";
		if (value == "SPANISH") return "es";
		if (value == "RUSSIAN") return "ru";
		if (value == "POLISH") return "pl";
		return "en";
	}
}

namespace I18n
{
	std::vector<LanguageInfo> AvailableLanguages()
	{
		static std::mutex cacheLock;
		static std::vector<LanguageInfo> cache;
		static std::chrono::steady_clock::time_point cachedAt{};
		const auto now = std::chrono::steady_clock::now();
		{
			std::scoped_lock l(cacheLock);
			if (!cache.empty() && now - cachedAt < std::chrono::seconds(2)) return cache;
		}

		std::vector<LanguageInfo> found;
		std::error_code ec;
		for (const auto& entry : std::filesystem::directory_iterator(kLangDir, ec)) {
			if (!entry.is_regular_file()) continue;
			auto path = entry.path();
			if (path.extension() != ".json") continue;
			const auto code = path.stem().string();
			if (code == "en") continue;       // English is the keys themselves - it needs no dictionary
			if (code == "template") continue; // the translators' empty-value template
			std::ifstream in(path, std::ios::binary);
			if (!in) continue;
			std::string name(code);
			try {
				const auto json = nlohmann::json::parse(in, nullptr, true, true);
				if (const auto self = SelfName(json); !self.empty()) name = self;
			} catch (const std::exception&) {
				continue;  // a file that does not parse is not offered as a language
			}
			found.push_back({ code, name });
		}
		std::ranges::sort(found, {}, &LanguageInfo::code);
		found.insert(found.begin(), {"en", "English"});  // always offered; needs no dictionary

		std::scoped_lock l(cacheLock);
		cache = std::move(found);
		cachedAt = now;
		return cache;
	}

	void SetLanguage(std::string_view a_code)
	{
		// Resolve the code: "auto" asks the game's own language and matches what is installed.
		std::string code{ a_code.empty() ? "auto" : a_code };
		if (code == "template") code = "en";  // the translators' empty-value file is not a language
		if (code == "auto") {
			const auto game = GameLanguage();
			code = "en";
			for (const auto& lang : AvailableLanguages()) {
				if (lang.code == game) {
					code = game;
					break;
				}
			}
			logger::info("I18n: auto resolves to '{}' (game language {})", code, game);
		}

		// English-as-key: the dictionary maps the English source text to its translation, and
		// anything it does not cover falls back to the source key - the English text the code
		// was built with. English itself is the keys, so it installs an empty dictionary.
		auto loaded = std::make_shared<Dictionary>();
		std::size_t entries = 0;
		if (code != "en") {
			entries = LoadJsonInto(std::filesystem::path(kLangDir) / (code + ".json"), *loaded);
		}
		logger::info("I18n: language '{}' with {} entr{} loaded", code, entries, entries == 1 ? "y" : "ies");

		auto& state = GetState();
		std::scoped_lock l(StateLock());
		state.retired.push_back(std::move(state.dictionary));  // pointers handed out by Tr stay valid
		state.dictionary = std::move(loaded);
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
		// An empty value counts as untranslated (translators work from a template with empty
		// values and can fill them in gradually): it falls back to the English key text.
		if (auto it = dictionary.find(a_key); it != dictionary.end() && !it->second.empty()) {
			return it->second.c_str();
		}
		return a_key.data();
	}
}
