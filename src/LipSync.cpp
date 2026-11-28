// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "LipSync.h"

#include "AudioFeatures.h"
#include "Debug.h"
#include "Exclusions.h"
#include "MoanVolume.h"

#include <deque>

#include "Compat.h"
#include "Face/Engine.h"
#include "Face/Output.h"
#include "FsUtil.h"
#include "Scenes.h"
#include "Settings.h"
#if !OSIS_LITE
#	include "Voice.h"
#endif

namespace LipSync
{
	namespace
	{
		using Envelope = Face::Output::Envelope;

		struct Key
		{
			std::uint32_t file = 0;
			std::uint32_t ext = 0;
			std::uint32_t dir = 0;
			bool operator==(const Key&) const = default;
		};

		struct KeyHash
		{
			std::size_t operator()(const Key& k) const noexcept { return (static_cast<std::size_t>(k.file) << 32) ^ (static_cast<std::size_t>(k.dir) * 31) ^ k.ext; }
		};

		Key ToKey(const RE::BSResource::ID& id)
		{
			Key k;
			k.file = id.file;
			std::memcpy(&k.ext, id.ext, 4);
			k.dir = id.dir;
			return k;
		}

		std::mutex g_lock;
		std::unordered_set<Key, KeyHash> g_wanted;                                     // moan files named by voice sets
		std::unordered_map<Key, std::string, KeyHash> g_paths;                       // under g_lock: each wanted file's path, for the debug trace (which file is this sound?)
		std::unordered_map<Key, std::shared_ptr<const Envelope>, KeyHash> g_envelopes;  // decoded
		std::unordered_map<Key, float, KeyHash> g_levels;  // each decoded file's loudness (dBFS), built once by BuildLevels; read without a lock once g_levelsFrozen
		std::atomic_bool g_levelsFrozen = false;
		std::atomic<long long> g_analysisMicros{ 0 };  // time spent in AudioFeatures::Analyse during the decode, for the log
		float g_levelQuietBelow = 0.0f, g_levelLoudFrom = 0.0f;
		std::array<float, 3> g_levelMedian{};
		std::array<std::size_t, 3> g_levelCount{};
		std::unordered_set<Key, KeyHash> g_silence;     // every voice-set file, muffled too (a victim's are muted)
		std::atomic_bool g_silenceFrozen = false;       // g_silence is complete and read without a lock
		std::atomic_bool g_ready = false;
		std::string g_status = Tr("not started");
		std::string g_lastMatch = Tr("none yet");
		std::size_t g_descriptors = 0;
		std::vector<RE::FormID> g_moanForms;          // under g_lock: the voice sets' plain moan/climax/reaction descriptors, for PlayMoanOn
		std::deque<std::uint32_t> g_ownSounds;        // under g_lock: sound ids PlayMoanOn started, newest last (capped)
		thread_local bool t_playingOwn = false;
		thread_local unsigned t_wantClasses = 0;  // while PlayDescriptor is inside Play() for a try that must be one of these loudness classes
		thread_local bool t_rejected = false;     // the start hook found the try to be another class
		std::unordered_set<Key, KeyHash> g_plain;        // plain-moan files, written once by SetPlainMoans, then read without a lock
		std::unordered_set<Key, KeyHash> g_climax;       // climax-only files, same rules
		std::atomic_bool g_plainFrozen = false;
		std::unordered_map<RE::FormID, float> g_busy;    // under g_lock: actor -> scene time a voice-set sound of OStim's is expected to end

		// ------------------------------------------------------------ voice sets
		void CollectSounds(const json& j, std::vector<std::pair<std::string, RE::FormID>>& out, const char* a_key = "sound")
		{
			// A reaction set: { "sound": [ { "sound": { "mod", "formid" } } ], "soundMuffled": [...] }.
			// Muffled sounds (sucking, gagging) are not lip-synced: the mouth is busy then.
			if (j.is_object()) {
				if (auto it = j.find(a_key); it != j.end() && it->is_array()) {
					for (const auto& set : *it) {
						if (!set.is_object() || !set.contains("sound")) continue;
						const auto& f = set.at("sound");
						if (!f.is_object() || !f.contains("mod") || !f.contains("formid")) continue;
						const auto id = static_cast<RE::FormID>(std::strtoul(f.at("formid").get<std::string>().c_str(), nullptr, 16));
						out.emplace_back(f.at("mod").get<std::string>(), id);
					}
				}
			}
		}

		void ParseVoiceSets(std::vector<std::pair<std::string, RE::FormID>>& out, std::vector<std::pair<std::string, RE::FormID>>& muffled)
		{
			constexpr auto kRoot = "Data/SKSE/Plugins/OStim/voice sets";
			std::error_code ec;
			if (!std::filesystem::exists(kRoot, ec)) return;
			const auto stats = FsUtil::WalkFiles(kRoot, [&](const std::filesystem::path& path) {
				if (FsUtil::LowerExt(path) != L".json") return;
				try {
					std::ifstream f(path);
					const auto doc = json::parse(f, nullptr, true, true);
					for (const char* key : { "moan", "climax", "climaxCommentSelf", "climaxCommentOther" }) {
						if (!doc.contains(key)) continue;
						CollectSounds(doc.at(key), out);
						CollectSounds(doc.at(key), muffled, "soundMuffled");
					}
					for (const char* key : { "eventActorReactions", "eventTargetReactions", "eventPerformerReactions" }) {
						if (!doc.contains(key) || !doc.at(key).is_object()) continue;
						for (const auto& [ev, set] : doc.at(key).items()) {
							CollectSounds(set, out);
							CollectSounds(set, muffled, "soundMuffled");
						}
					}
				} catch (const std::exception& e) {
					logger::warn("voice set {}: {}", FsUtil::Printable(path), e.what());
				}
			});
			if (stats.dirErrors) logger::warn("Lip-sync: {} voice-set folder(s) could not be read", stats.dirErrors);
		}

		// ------------------------------------------------------------ wav decoding
		// Why a file produced no envelope, for the log.
		enum class Skip
		{
			kNone,
			kNotFound,   // neither loose nor in any archive
			kNotRiff,    // not a RIFF/WAVE container at all (a .fuz, usually)
			kEncoding,   // RIFF/WAVE but not PCM: xWMA from a compressed voice pack
		};

		// Whole file through the engine's resource system: a loose file wins, otherwise it comes
		// out of whichever BSA holds it. std::ifstream only ever saw loose files, which is why a
		// packed voice set decoded almost nothing.
		bool ReadResource(const std::string& a_relative, std::vector<char>& a_out)
		{
			RE::BSResourceNiBinaryStream stream(a_relative);
			if (!stream.good()) return false;
			const auto size = stream.stream ? stream.stream->totalSize : 0;
			if (size == 0 || size > 64u * 1024u * 1024u) return false;  // a moan is never 64 MB
			a_out.assign(size, 0);
			return stream.read(a_out.data(), size);
		}

		std::shared_ptr<const Envelope> Decode(const std::string& a_relative, Skip& a_why)
		{
			a_why = Skip::kNone;
			std::vector<char> data;
			if (!ReadResource(a_relative, data)) {
				a_why = Skip::kNotFound;
				return nullptr;
			}
			if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 || std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
				a_why = Skip::kNotRiff;
				return nullptr;
			}

			std::uint16_t format = 0, channels = 0, bits = 0;
			std::uint32_t rate = 0;
			const char* samples = nullptr;
			std::size_t sampleBytes = 0;
			std::size_t pos = 12;
			while (pos + 8 <= data.size()) {
				std::uint32_t size;
				std::memcpy(&size, data.data() + pos + 4, 4);
				const char* body = data.data() + pos + 8;
				if (std::memcmp(data.data() + pos, "fmt ", 4) == 0 && size >= 16) {
					std::memcpy(&format, body, 2);
					std::memcpy(&channels, body + 2, 2);
					std::memcpy(&rate, body + 4, 4);
					std::memcpy(&bits, body + 14, 2);
					// WAVE_FORMAT_EXTENSIBLE (high-resolution exports): the real format is the first two bytes of the sub-format GUID.
					if (format == 0xFFFE && size >= 40) std::memcpy(&format, body + 24, 2);
				} else if (std::memcmp(data.data() + pos, "data", 4) == 0) {
					samples = body;
					sampleBytes = std::min<std::size_t>(size, data.size() - (pos + 8));
				}
				pos += 8 + size + (size & 1);
			}
			const bool pcm = format == 1 && (bits == 16 || bits == 24 || bits == 32 || bits == 8);  // OSSO's Cute and Excited sets are 32-bit
			const bool flt = format == 3 && bits == 32;
			if (!samples || !channels || !rate || (!pcm && !flt)) {
				// 0x0161 is xWMA: the usual contents of a .wav shipped by a compressed voice pack.
				a_why = Skip::kEncoding;
				return nullptr;
			}

			const std::size_t frameBytes = (bits / 8) * channels;
			const std::size_t count = sampleBytes / frameBytes;
			auto read = [&](std::size_t i, int ch) -> float {
				const char* p = samples + i * frameBytes + ch * (bits / 8);
				if (flt) {
					float v;
					std::memcpy(&v, p, 4);
					return v;
				}
				if (bits == 16) {
					std::int16_t v;
					std::memcpy(&v, p, 2);
					return v / 32768.0f;
				}
				if (bits == 32) {
					std::int32_t v;
					std::memcpy(&v, p, 4);
					return static_cast<float>(v) / 2147483648.0f;
				}
				if (bits == 24) {
					const std::int32_t v = (static_cast<std::uint8_t>(p[0]) | (static_cast<std::uint8_t>(p[1]) << 8) | (static_cast<std::int8_t>(p[2]) << 16));
					return v / 8388608.0f;
				}
				return (static_cast<std::uint8_t>(p[0]) - 128) / 128.0f;
			};

			// One mono copy of the file, for the loudness envelope and for the analysis of the sound.
			std::vector<float> mono(count);
			for (std::size_t i = 0; i < count; ++i) {
				float v = 0.0f;
				for (int c = 0; c < channels; ++c) v += read(i, c);
				mono[i] = v / static_cast<float>(channels);
			}

			auto env = std::make_shared<Envelope>();
			env->frameSeconds = 0.01f;
			const std::size_t hop = std::max<std::size_t>(1, rate / 100);
			std::vector<float> rms;
			for (std::size_t start = 0; start < count; start += hop) {
				const std::size_t end = std::min(count, start + hop);
				double sum = 0.0;
				for (std::size_t i = start; i < end; ++i) sum += static_cast<double>(mono[i]) * mono[i];
				rms.push_back(static_cast<float>(std::sqrt(sum / static_cast<double>(std::max<std::size_t>(1, end - start)))));
			}
			if (rms.empty()) return nullptr;

			// Normalize to the file's own loud parts so quiet and loud voice packs both move.
			auto sorted = rms;
			std::ranges::sort(sorted);
			const float p95 = sorted[static_cast<std::size_t>(0.95f * static_cast<float>(sorted.size() - 1))];
			const float ref = std::max(0.02f, p95);
			env->levelDb = 20.0f * std::log10(std::max(p95, 1.0e-5f));
			env->levelKnown = true;
			env->loud.reserve(rms.size());
			for (std::size_t i = 0; i < rms.size(); ++i) {
				const float r = std::clamp(rms[i] / ref, 0.0f, 1.0f);
				env->loud.push_back(r < 0.06f ? 0.0f : std::pow(r, 0.6f));  // gate breath noise, lift the middle
			}

			// What it sounds like: tone, pitch and breathiness every 20 ms (the mouth's shape, the brows and the eyes follow them).
			const auto t0 = std::chrono::steady_clock::now();
			auto tracks = AudioFeatures::Analyse(mono, rate);
			g_analysisMicros += std::chrono::duration_cast<std::chrono::microseconds>(std::chrono::steady_clock::now() - t0).count();
			env->featureSeconds = AudioFeatures::kFrameSeconds;
			env->tone = std::move(tracks.tone);
			env->pitch = std::move(tracks.pitch);
			env->voiced = std::move(tracks.voiced);
			env->medianHz = tracks.medianHz;
			return env;
		}

		struct Match
		{
			Key key;
			std::string path;  // relative to Data, for the resource system
		};

		// ------------------------------------------------------------ descriptor file lists
		// The engine keeps a descriptor's files only as hashed IDs (soundFiles), in ANAM order. The
		// ANAM strings themselves are read from the plugin that last edited the record and paired
		// with those IDs by position. That gives each ID its real path without guessing the
		// engine's path format (plugins store "data\sound\...", "sound\..." or "fx\..."), and
		// without walking all of Data\Sound (which took ~11 s at load).
		struct PluginSounds
		{
			bool ok = false;
			std::vector<std::string> masters;                                                // lowercase
			std::map<std::pair<std::string, std::uint32_t>, std::vector<std::string>> anam;  // (owner, local id) -> paths
			std::size_t compressed = 0;
		};

		std::string LowerStr(std::string a_s)
		{
			std::ranges::transform(a_s, a_s.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return a_s;
		}

		// Subrecords of one record body; XXXX carries the size of the next oversized subrecord.
		template <class F>
		void ForEachSubrecord(const char* a_data, std::size_t a_size, F&& a_fn)
		{
			std::size_t i = 0;
			std::uint32_t big = 0;
			while (i + 6 <= a_size) {
				const std::string_view sig(a_data + i, 4);
				std::uint16_t size16;
				std::memcpy(&size16, a_data + i + 4, 2);
				i += 6;
				const std::size_t size = big ? big : size16;
				big = 0;
				if (sig == "XXXX" && size16 == 4 && i + 4 <= a_size) {
					std::memcpy(&big, a_data + i, 4);
					i += 4;
					continue;
				}
				if (i + size > a_size) break;
				a_fn(sig, a_data + i, size);
				i += size;
			}
		}

		std::string ZString(const char* a_data, std::size_t a_size)
		{
			return std::string(a_data, strnlen(a_data, a_size));
		}

		PluginSounds ReadPluginSounds(const std::string& a_plugin)
		{
			PluginSounds out;
			std::ifstream f(std::filesystem::path("Data") / a_plugin, std::ios::binary);
			if (!f) return out;
			const std::vector<char> buf((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
			const std::string self = LowerStr(a_plugin);
			auto u32 = [&](std::size_t a_at) {
				std::uint32_t v;
				std::memcpy(&v, buf.data() + a_at, 4);
				return v;
			};
			if (buf.size() < 24 || std::memcmp(buf.data(), "TES4", 4) != 0) return out;
			const std::size_t tes4Size = u32(4);
			if (24 + tes4Size > buf.size()) return out;
			ForEachSubrecord(buf.data() + 24, tes4Size, [&](std::string_view a_sig, const char* a_d, std::size_t a_n) {
				if (a_sig == "MAST") out.masters.push_back(LowerStr(ZString(a_d, a_n)));
			});
			std::size_t pos = 24 + tes4Size;
			while (pos + 24 <= buf.size()) {
				if (std::memcmp(buf.data() + pos, "GRUP", 4) != 0) break;
				const std::size_t groupSize = u32(pos + 4);
				if (groupSize < 24 || pos + groupSize > buf.size()) break;
				if (std::memcmp(buf.data() + pos + 8, "SNDR", 4) == 0) {
					std::size_t r = pos + 24;
					while (r + 24 <= pos + groupSize) {
						const std::size_t dataSize = u32(r + 4);
						const std::uint32_t flags = u32(r + 8);
						const std::uint32_t fileFormID = u32(r + 12);
						if (r + 24 + dataSize > pos + groupSize) break;
						if (std::memcmp(buf.data() + r, "SNDR", 4) == 0) {
							if (flags & 0x40000) {
								++out.compressed;  // no zlib in this DLL; descriptors are practically never compressed
							} else {
								const std::size_t masterIdx = fileFormID >> 24;
								const std::string owner = masterIdx < out.masters.size() ? out.masters[masterIdx] : self;
								auto& paths = out.anam[{ owner, fileFormID & 0xFFFFFF }];
								ForEachSubrecord(buf.data() + r + 24, dataSize, [&](std::string_view a_sig, const char* a_d, std::size_t a_n) {
									if (a_sig == "ANAM") paths.push_back(ZString(a_d, a_n));
								});
							}
						}
						r += 24 + dataSize;
					}
				}
				pos += groupSize;
			}
			out.ok = true;
			return out;
		}

		// ANAM paths are relative to the game folder ("data\sound\..."), to Data ("sound\..."),
		// or to Data\Sound ("fx\..."). The game's working directory is the game folder.
		// Relative to Data, which is what the resource system wants: it looks in the loose files
		// and in every mounted BSA. A leading Data\\ would make it look for Data\\Data\\...
		std::string ResolveSoundPath(std::string a_anam)
		{
			// OSSO's DynamicVS records end their file names with a line break ("...wav\r\n"), which the engine copes with and a file lookup does not: trimmed,
			// 200-odd more files decode.
			const auto blank = [](char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; };
			while (!a_anam.empty() && blank(a_anam.back())) a_anam.pop_back();
			while (!a_anam.empty() && blank(a_anam.front())) a_anam.erase(a_anam.begin());
			std::string lower = LowerStr(a_anam);
			if (lower.starts_with("data\\") || lower.starts_with("data/")) return a_anam.substr(5);
			if (lower.starts_with("sound\\") || lower.starts_with("sound/")) return a_anam;
			return "Sound\\" + a_anam;
		}

		struct Descriptor
		{
			const RE::BGSStandardSoundDef* def;
			std::string winningFile;  // the plugin whose record the engine uses
			std::string owner;        // lowercase name of the plugin that defines the form
			std::uint32_t localID;
		};

		// Main thread (reads form data); each plugin file is read once.
		std::vector<Match> PairSoundFiles(const std::vector<Descriptor>& a_descs, std::size_t& a_paired)
		{
			std::vector<Match> out;
			std::unordered_map<std::string, PluginSounds> plugins;
			std::size_t mismatched = 0, missing = 0, compressed = 0, unreadable = 0;
			for (const auto& d : a_descs) {
				auto [it, fresh] = plugins.try_emplace(d.winningFile);
				if (fresh) {
					it->second = ReadPluginSounds(d.winningFile);
					compressed += it->second.compressed;
					if (!it->second.ok) ++unreadable;
				}
				const auto rec = it->second.anam.find({ d.owner, d.localID });
				if (rec == it->second.anam.end() || rec->second.size() != d.def->soundFiles.size()) {
					++mismatched;
					continue;
				}
				for (std::size_t i = 0; i < rec->second.size(); ++i) {
					// Whether the file exists is the decoder's business now: it reads through the
					// resource system, so a file inside a BSA is as good as a loose one.
					out.push_back({ ToKey(d.def->soundFiles[i]), ResolveSoundPath(rec->second[i]) });
					++a_paired;
				}
			}
			if (mismatched || compressed || unreadable) {
				logger::warn("Lip-sync: {} descriptor(s) without a matching file list, {} compressed record(s), {} unreadable plugin(s)",
					mismatched, compressed, unreadable);
			}
			(void)missing;
			return out;
		}

		// Runs on its own thread: an exception escaping it would terminate the game.
		// The thirds: every decoded voice-set file sorted by its own loudness, the quietest third quiet, the middle third normal, the loudest third loud.
		void BuildLevels()
		{
			std::vector<std::pair<float, Key>> all;
			{
				std::scoped_lock l(g_lock);
				for (const auto& [key, env] : g_envelopes) {
					if (env && env->levelKnown) all.emplace_back(env->levelDb, key);
				}
			}
			if (all.size() < 9) return;
			std::ranges::sort(all, [](const auto& a, const auto& b) { return a.first < b.first; });
			const std::size_t n = all.size();
			const std::size_t i1 = n / 3, i2 = (2 * n) / 3;
			g_levelQuietBelow = all[i1].first;
			g_levelLoudFrom = all[i2].first;
			g_levelMedian = { all[i1 / 2].first, all[(i1 + i2) / 2].first, all[(i2 + n) / 2].first };
			g_levelCount = { i1, i2 - i1, n - i2 };
			for (std::size_t i = 0; i < n; ++i) g_levels[all[i].second] = all[i].first;
			g_levelsFrozen.store(true, std::memory_order_release);
			logger::info("Lip-sync: moan loudness over {} files (the RMS of their loud parts, dBFS): quiet below {:.1f}, normal up to {:.1f}, loud above; a typical quiet one {:.1f}, normal {:.1f}, loud {:.1f}", n,
				g_levelQuietBelow, g_levelLoudFrom, g_levelMedian[0], g_levelMedian[1], g_levelMedian[2]);
		}

		void DecodeAll(std::vector<Match> files, std::size_t paired, std::chrono::steady_clock::time_point t0)
		{
			std::size_t decoded = 0, notFound = 0, notRiff = 0, encoding = 0;
			std::string firstEncoding, firstNotFound;
			for (auto& m : files) {
				try {
					{
						std::scoped_lock l(g_lock);
						g_paths.emplace(m.key, m.path);
					}
					Skip why = Skip::kNone;
					if (auto env = Decode(m.path, why)) {
						std::scoped_lock l(g_lock);
						g_envelopes[m.key] = std::move(env);
						++decoded;
						continue;
					}
					switch (why) {
					case Skip::kNotFound:
						++notFound;
						if (firstNotFound.empty()) firstNotFound = m.path;
						break;
					case Skip::kNotRiff: ++notRiff; break;
					case Skip::kEncoding:
						++encoding;
						if (firstEncoding.empty()) firstEncoding = m.path;
						break;
					default: break;
					}
				} catch (const std::exception& e) {
					logger::warn("Lip-sync: could not decode {}: {}", m.path, e.what());
				}
			}
			if (notFound || notRiff || encoding) {
				logger::warn("Lip-sync: {} file(s) not installed, {} not a WAV container, {} in an encoding this cannot read "
							 "(xWMA - a compressed voice pack). Those moans play, the mouth just does not follow them.",
					notFound, notRiff, encoding);
				if (!firstEncoding.empty()) logger::warn("Lip-sync: for example {} (not readable)", firstEncoding);
				if (!firstNotFound.empty()) logger::warn("Lip-sync: for example {} (the game's resource system does not have it)", firstNotFound);
			}
			const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
			{
				std::scoped_lock l(g_lock);
				g_status = I18n::Fmt(Tr("{} of {} moan files decoded ({} unreadable encoding, {} not installed, {} ms)"),
					decoded, g_wanted.size(), encoding, notFound, ms);
			}
			BuildLevels();
			g_ready = true;
			logger::info("Lip-sync: {} of {} voice-set sound files decoded in {} ms ({} ms of that analysing their tone and pitch)", decoded, g_wanted.size(), ms, g_analysisMicros.load() / 1000);
			(void)paired;
		}

		// ------------------------------------------------------------ audio polling
		struct Playing
		{
			std::uint32_t soundID;
			RE::NiAVObject* node;
			Key key;
			std::uint32_t positionMS;
		};

		// The audio manager's maps are owned by the audio thread; read them defensively.
		// No C++ objects with destructors live in this function so SEH can guard it.
		int CollectPlaying(RE::BSAudioManager* am, Playing* out, int max) noexcept
		{
			int n = 0;
			__try {
				for (auto& [soundID, nodePtr] : am->movingSounds) {
					if (n >= max) break;
					RE::NiAVObject* node = nodePtr.get();
					if (!node) continue;
					auto it = am->activeSounds.find(soundID);
					if (it == am->activeSounds.end() || !it->second) continue;
					RE::BSGameSound* snd = it->second;
					if (!snd->IsPlaying()) continue;
					if (snd->volume <= 0.001f) continue;  // muted (a victim's, a personality rule's, a try of the takeover): no sound, so no mouth
					out[n].soundID = soundID;
					out[n].node = node;
					out[n].key.file = snd->resourceID.file;
					std::memcpy(&out[n].key.ext, snd->resourceID.ext, 4);
					out[n].key.dir = snd->resourceID.dir;
					out[n].positionMS = snd->GetCurrentPlaybackPosition();
					++n;
				}
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return n;
			}
			return n;
		}

		// Is this sound still playing? SEH: the audio thread owns the map. Nothing with a destructor may live here.
		bool SoundIsPlaying(RE::BSAudioManager* am, std::uint32_t id) noexcept
		{
			__try {
				const auto it = am->activeSounds.find(id);
				if (it == am->activeSounds.end() || !it->second) return false;
				return it->second->IsPlaying();
			} __except (EXCEPTION_EXECUTE_HANDLER) {
				return false;
			}
		}

#if !OSIS_LITE
		// A sound the Director takeover has muted for this actor (a plain moan, and a climax while the takeover owns those too).
		bool TakenOver(RE::Actor* a_owner, const Key& a_key)
		{
			if (!g_plainFrozen.load(std::memory_order_acquire) || !Voice::IsPlainMuted(a_owner)) return false;
			return g_plain.contains(a_key) || (Voice::OwnClimax() && g_climax.contains(a_key));
		}
#endif

		// The actor a playing sound follows. OStim attaches moans to the actor's 3D root
		// (SetObjectToFollow(actor->Get3D())); other mods may use a child node such as the head.
		// Walk up to the first node the engine tagged with its owning reference. (The old code
		// climbed to the top of the whole scene graph and compared that with the actor's root,
		// which never matched, so no clip was ever lip-synced.)
		RE::Actor* OwnerOf(RE::NiAVObject* node)
		{
			for (int guard = 0; node && guard < 64; ++guard, node = node->parent) {
				if (auto* ref = node->GetUserData()) return ref->As<RE::Actor>();
			}
			return nullptr;
		}

		// Diagnostics: one summary line per 10 s while moan clips are playing, and the first
		// match per actor, so a log shows which stage fails if lip-sync stays silent.
		struct PollStats
		{
			std::size_t clips = 0, matched = 0, notInScene = 0, noOwner = 0, mouthBusy = 0, tongueOut = 0, spent = 0;
			float windowStart = 0.0f;
		};
		PollStats g_stats;
		std::unordered_set<RE::FormID> g_reported;

		// The clip each actor's mouth is currently following. The start time is decided once, when
		// a sound first appears, and then left alone: re-deriving it from the sound's reported
		// position every tick let a single wobble in that position restart the envelope, which is
		// a second mouth movement with no sound behind it.
		struct ActiveClip
		{
			std::uint32_t soundID = 0;
			float start = 0.0f;   // when the clip began, in scene time
			float seen = 0.0f;    // last tick it was still playing, for pruning
			float dur = 0.0f;     // how long the clip is
		};
		std::unordered_map<RE::FormID, ActiveClip> g_clips;

		// Why this actor's mouth is not following a moan, said when it changes (main thread only, like Poll).
		std::unordered_map<RE::FormID, std::string> g_wait;
		void NoteWait(RE::Actor* a_actor, const char* a_why)
		{
		if (!Debug::On()) return;
		auto& last = g_wait[a_actor->GetFormID()];
			if (last == a_why) return;
			last = a_why;
			Debug::Log(Debug::Cat::Mouth, "{}: lip-sync does not follow the moan: {}", Debug::Label(a_actor), a_why);
		}
	}

	void OnDataLoaded()
	{
		std::vector<std::pair<std::string, RE::FormID>> refs;
		std::vector<std::pair<std::string, RE::FormID>> muffled;
		ParseVoiceSets(refs, muffled);
		auto* dh = RE::TESDataHandler::GetSingleton();
		// Every voice-set sound, the muffled ones too: what the sound start hooks recognise as OStim's voice. A personality's moan rules use it in both editions
		// (MoanVolume), and in the full edition a victim's mute does too. It was built in the full edition only, so the moan rules did nothing in the default one.
		for (const auto* list : { &refs, &muffled }) {
			for (const auto& [mod, local] : *list) {
				auto* form = dh ? dh->LookupForm<RE::BGSSoundDescriptorForm>(local, mod) : nullptr;
				auto* def = form && form->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(form->soundDescriptor) : nullptr;
				if (!def) continue;
				for (const auto& id : def->soundFiles) g_silence.insert(ToKey(id));
			}
		}
		g_silenceFrozen = true;
		logger::info("Voice-set sounds: {} OStim voice-set sound files known to the sound start hooks", g_silence.size());
		std::unordered_set<RE::FormID> seen;
		std::vector<Descriptor> descs;
		for (const auto& [mod, local] : refs) {
			auto* form = dh ? dh->LookupForm<RE::BGSSoundDescriptorForm>(local, mod) : nullptr;
			if (!form || !seen.insert(form->GetFormID()).second) continue;
			auto* def = form->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(form->soundDescriptor) : nullptr;
			const auto* definer = form->GetFile(0);
			const auto* winner = form->GetFile(-1);
			if (!def || !definer || !winner) continue;
			++g_descriptors;
			{
				std::scoped_lock l(g_lock);
				g_moanForms.push_back(form->GetFormID());
			}
			descs.push_back({ def, std::string(winner->GetFilename()), LowerStr(std::string(definer->GetFilename())), form->GetLocalFormID() & 0xFFFFFF });
			std::scoped_lock l(g_lock);
			for (const auto& id : def->soundFiles) g_wanted.insert(ToKey(id));
		}
		logger::info("Lip-sync: {} sound descriptors / {} files named by OStim voice sets", g_descriptors, g_wanted.size());
		if (g_wanted.empty()) {
			g_status = Tr("no voice-set sounds found");
			return;
		}
		g_status = Tr("decoding moan files...");
		const auto t0 = std::chrono::steady_clock::now();
		std::size_t paired = 0;
		auto files = PairSoundFiles(descs, paired);
		logger::info("Lip-sync: {} moan files located from plugin records in {} ms", paired,
			std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count());
		std::thread(DecodeAll, std::move(files), paired, t0).detach();
	}

	void Poll()
	{
		Face::Output::TrackParams params;
		int tongueMode = Settings::LipSync::kTongueStop;
		float tongueMinOpen = 0.45f;
		bool yieldToLine = false;  // a line someone is speaking (DDF, vanilla dialogue) holds that actor's mouth
		{
			std::scoped_lock l(Settings::lock);
			if (!Settings::LipSync::bEnabled || !Settings::General::bEnabled) return;
			yieldToLine = Settings::Face::bDialogueMouthYield && (!Compat::DDFActive() || Settings::LipSync::bYieldToDDF);
			params.gain = Settings::LipSync::fGain;
			params.maxOpen = Settings::LipSync::fMaxOpen;
			params.gain *= 1.0f + 0.3f * std::clamp(Settings::Face::fOpenness, 0.0f, 1.0f);  // Face > Openness: a bigger mouth
			params.maxOpen = std::min(1.0f, params.maxOpen * (1.0f + 0.2f * std::clamp(Settings::Face::fOpenness, 0.0f, 1.0f)));
			params.attack = Settings::LipSync::fAttack;
			params.release = Settings::LipSync::fRelease;
			params.holdEyes = Settings::LipSync::bHoldEyes;
			params.shapeMouth = Settings::LipSync::bShapeMouth;
			params.browGain = Settings::LipSync::fBrows;
			tongueMode = Settings::LipSync::iTongueMode;
			tongueMinOpen = Settings::LipSync::fTongueMinOpen;
		}
		// An ahegao mod owns the faces this session. Lip-sync writes the mouth too, so it has to
		// stand down with the rest of the face engine or it goes on fighting on its own.
		if (!g_ready || Compat::Disabled(Compat::kLipSync) || Face::Engine::FaceYielded()) return;
		auto* am = RE::BSAudioManager::GetSingleton();
		if (!am) return;

		std::array<Playing, 64> playing{};
		const int n = CollectPlaying(am, playing.data(), static_cast<int>(playing.size()));
		{
			// Actors whose clip finished a while ago are forgotten, so the map stays the size of
			// the cast rather than the save.
			const float cutoff = Scenes::Now() - 30.0f;
			std::scoped_lock l(g_lock);
			std::erase_if(g_clips, [cutoff](const auto& kv) { return kv.second.seen < cutoff; });
			std::erase_if(g_busy, [cutoff](const auto& kv) { return kv.second < cutoff; });
		}
		if (n == 0) return;

		const float now = Scenes::Now();
		std::scoped_lock sl(Scenes::Lock());
		for (int i = 0; i < n; ++i) {
			const auto& p = playing[i];
			std::shared_ptr<const Envelope> env;
			{
				std::scoped_lock l(g_lock);
				auto it = g_envelopes.find(p.key);
				if (it == g_envelopes.end()) continue;
				env = it->second;
			}
			++g_stats.clips;
			// Which scene actor is this sound following?
			RE::Actor* owner = OwnerOf(p.node);
			if (!owner) {
				++g_stats.noOwner;
				continue;
			}
			// A voice-set sound of OStim's (a climax, a reaction) is on this actor: the takeover's moans wait for it. A muted copy of a
			// plain moan makes no sound, so it does not count.
			if (!IsOwnSound(p.soundID)) {
				bool silentCopy = false;
#if !OSIS_LITE
				silentCopy = TakenOver(owner, p.key);
#endif
				if (!silentCopy) {
					std::scoped_lock bl(g_lock);
					auto& until = g_busy[owner->GetFormID()];
					until = std::max(until, now + std::max(0.0f, env->Duration() - static_cast<float>(p.positionMS) / 1000.0f));
				}
			}
			if (!Scenes::InAnyScene(owner)) {
				++g_stats.notInScene;
				continue;
			}
			if (Exclusions::IsExcluded(owner)) {  // left alone: their voice and their mouth are not ours
				NoteWait(owner, "left alone (Exclusions)");
				continue;
			}
#if !OSIS_LITE
			// A victim's moans are muted: no mouth to move.
			if (!IsOwnSound(p.soundID)) {
				if (Voice::IsSilenced(owner)) {
					NoteWait(owner, "the victim's moans are muted");
					continue;
				}
				// OStim's plain moans are muted for the Director takeover: no mouth to move for a silent sound.
				if (TakenOver(owner, p.key)) {
					NoteWait(owner, "OStim's moan is muted for the Director's own");
					continue;
				}
			}
#endif
			// Oral / dialogue: the mouth belongs to the animation or the voice line.
			auto* t = Scenes::ThreadOf(owner);
			auto* s = t ? t->Find(owner) : nullptr;
			// A spoken line (Dynamic Dialogue Framework's, or the game's) is playing its own lip data on this face: the line has the mouth for as long as it lasts, and the moans
			// between lines are ours. The track is dropped at once, so the two never write the mouth together.
			if (yieldToLine) {
				auto* fg = owner->GetFaceGenAnimationData();
				if (fg && fg->dialogueData) {
					Face::Output::ClearMouthTrack(owner);
					++g_stats.mouthBusy;
					NoteWait(owner, "a spoken line holds the mouth");
					continue;
				}
			}
			if (s && (s->exprOverride || (s->externalMouthUntil > now))) {
				++g_stats.mouthBusy;
				NoteWait(owner, s->exprOverride ? "OStim's expression override (an oral or kiss pose) holds the mouth" : "another mod holds the mouth (SLED_LipSyncMouth)");
				continue;
			}
			// PPA is playing its mouth preset on this actor (a blowjob). A moan's phonemes are written over whatever the
			// mouth is doing, and the climax moan is the loudest and longest of them, so PPA's mouth dropped out for it
			// and came back after. Its mouth is its own for as long as it has it.
			if (s && s->ppaYield) {
				Face::Output::ClearMouthTrack(owner);
				++g_stats.mouthBusy;
				NoteWait(owner, "PPA has the mouth");
				continue;
			}
			// An ahegao mod owns this face; leave its mouth alone entirely.
			if (s && s->tongueOut && !s->tongueOn) {
				++g_stats.tongueOut;
				NoteWait(owner, "another mod's tongue is out (an ahegao mod owns this face)");
				continue;
			}
			// Our own tongue is out: closing lips over it make it clip through the mouth.
			if (s && s->tongueOn && tongueMode != Settings::LipSync::kTongueIgnore) {
				if (tongueMode == Settings::LipSync::kTongueStop) {
					Face::Output::ClearMouthTrack(owner);
					++g_stats.tongueOut;
					NoteWait(owner, "our tongue is out (tongue mode: stop the mouth)");
					continue;
				}
				params.minOpen = tongueMinOpen;  // Hold open: keep the lips clear of it
			}
			// Anchor the clip once. A new sound re-anchors; the same one keeps the start it was
			// given, so the envelope runs through exactly once however the reported position
			// behaves. A forward jump of more than a third of a second is a real desync (a stall,
			// or a long frame) and is worth following - but only while the sound is genuinely
			// partway through. A moan that has just finished reports its position back near zero
			// before the audio manager drops it, and following that as a "jump" restarted the
			// envelope from the top: the mouth played nearly every moan twice, back to back
			// (measured with the face probe: 17 of 27 clips, each restarted at its own length).
			const float pos = static_cast<float>(p.positionMS) / 1000.0f;
			const float reported = now - pos;
			float start;
			{
				std::scoped_lock l(g_lock);
				auto& clip = g_clips[owner->GetFormID()];
				const bool fresh = clip.soundID != p.soundID;
				const bool jumped = !fresh && reported - clip.start > 0.35f;
				const bool midClip = pos >= 0.10f && pos < env->Duration();
				// Only a real desync is written out. A clip that has just finished reports a position near zero, which is ignored, and does so for most short moans.
				if (jumped && midClip && Debug::On()) {
					Debug::Log(Debug::Cat::Mouth, "{}: lip-sync position read {:.2f} s, {:.2f} s after the clip began - following it", Debug::Label(owner),
						pos, now - clip.start);
				}
				if (fresh || (jumped && midClip)) {
					clip.soundID = p.soundID;
					clip.start = reported;
					clip.dur = env->Duration();
					g_wait.erase(owner->GetFormID());
					Debug::Log(Debug::Cat::Mouth, "{}: moan clip {} (sound {}), {:.2f} s long, {:.2f} s in", Debug::Label(owner), fresh ? "starts" : "re-anchored", p.soundID, env->Duration(), pos);
				}
				clip.seen = now;
				start = clip.start;
				// This clip has already played through: do not drive the mouth from it again,
				// whatever the audio manager still says about it.
				if (!fresh && now - start > env->Duration() + 0.05f) {
					++g_stats.spent;
					continue;
				}
			}
			auto track = params;
			if (s && s->broken) track.holdEyes = false;  // a broken victim's eyes don't squeeze
			track.gain *= MoanVolume::MouthGain(owner);  // a quiet personality opens the mouth less, a loud one more
			Face::Output::SetMouthTrack(owner, env, start, track);
			++g_stats.matched;
			if (g_reported.insert(owner->GetFormID()).second) {
				logger::info("Lip-sync: first clip on {:08X} {} ({:.1f} s)", owner->GetFormID(), owner->GetDisplayFullName(), env->Duration());
			}
			std::scoped_lock l(g_lock);
			g_lastMatch = std::format("{} ({:.1f} s clip)", owner->GetDisplayFullName(), env->Duration());
		}
		if (g_stats.clips && now - g_stats.windowStart >= 10.0f) {
			logger::info("Lip-sync: {} moan-clip polls in the last 10 s: {} lip-synced, {} mouth busy (oral/dialogue/override/PPA), {} tongue out, {} not in a scene, {} with no owning actor, {} already played out",
				g_stats.clips, g_stats.matched, g_stats.mouthBusy, g_stats.tongueOut, g_stats.notInScene, g_stats.noOwner, g_stats.spent);
			g_stats = PollStats{};
			g_stats.windowStart = now;
		} else if (!g_stats.clips) {
			g_stats.windowStart = now;
		}
	}

	std::string Describe(RE::Actor* a)
	{
		if (!a) return Tr("none");
		const float now = Scenes::Now();
		std::scoped_lock l(g_lock);
		const auto id = a->GetFormID();
		std::string clip = "no clip yet";
		if (const auto it = g_clips.find(id); it != g_clips.end()) {
			const auto& c = it->second;
			const float el = now - c.start;
			clip = el < c.dur ? std::format("clip {:.1f}/{:.1f} s (sound {})", el, c.dur, c.soundID) : std::format("last clip ended {:.1f} s ago", el - c.dur);
		}
		float busy = 0.0f;
		if (const auto b = g_busy.find(id); b != g_busy.end()) busy = std::max(0.0f, b->second - now);
		const auto w = g_wait.find(id);
		return std::format("{} | an OStim voice-set sound is expected for {:.1f} s more | mouth track {} | does not follow: {}", clip, busy,
			Face::Output::HasMouthOverride(a) ? "playing" : Tr("none"), w != g_wait.end() ? w->second : std::string("-"));
	}

	std::string Status()
	{
		std::scoped_lock l(g_lock);
		if (Face::Engine::FaceYielded()) return Tr("stood down: an ahegao mod owns the faces");
		return I18n::Fmt(Tr("{}; last lip-synced: {}"), g_status, g_lastMatch);
	}

	std::size_t EnvelopeCount()
	{
		std::scoped_lock l(g_lock);
		return g_envelopes.size();
	}

	bool IsMoanResource(const RE::BSResource::ID& a_id)
	{
		if (!g_silenceFrozen.load(std::memory_order_acquire)) return false;
		return g_silence.contains(ToKey(a_id));
	}

	std::string PathOf(const RE::BSResource::ID& a_id)
	{
		std::scoped_lock l(g_lock);
		const auto it = g_paths.find(ToKey(a_id));
		return it == g_paths.end() ? std::string() : it->second;
	}

	Level LevelOf(const RE::BSResource::ID& a_id)
	{
		Level out;
		if (!g_levelsFrozen.load(std::memory_order_acquire)) return out;
		const auto it = g_levels.find(ToKey(a_id));
		if (it == g_levels.end()) return out;
		out.known = true;
		out.db = it->second;
		out.cls = it->second < g_levelQuietBelow ? 0 : (it->second < g_levelLoudFrom ? 1 : 2);
		return out;
	}

	LevelScale LevelScaleInfo()
	{
		LevelScale out;
		if (!g_levelsFrozen.load(std::memory_order_acquire)) return out;
		out.ready = true;
		out.quietBelow = g_levelQuietBelow;
		out.loudFrom = g_levelLoudFrom;
		out.median = g_levelMedian;
		out.count = g_levelCount;
		return out;
	}

	RE::Actor* ActorOf(RE::NiAVObject* a_node) { return OwnerOf(a_node); }

	bool PlayingOwn() { return t_playingOwn; }

	unsigned WantedClasses() { return t_wantClasses; }

	void NoteRejected() { t_rejected = true; }

	bool IsOwnSound(std::uint32_t a_soundID)
	{
		std::scoped_lock l(g_lock);
		return std::ranges::find(g_ownSounds, a_soundID) != g_ownSounds.end();
	}

	bool IsSoundPlaying(std::uint32_t a_soundID)
	{
		auto* am = RE::BSAudioManager::GetSingleton();
		return am && SoundIsPlaying(am, a_soundID);
	}

	void SetPlainMoans(const std::vector<RE::FormID>& a_plain, const std::vector<RE::FormID>& a_climax, const std::vector<RE::FormID>& a_other)
	{
		auto keysOf = [](const std::vector<RE::FormID>& a_ids) {
			std::unordered_set<Key, KeyHash> out;
			for (const auto id : a_ids) {
				auto* form = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(id);
				auto* def = form && form->soundDescriptor ? skyrim_cast<RE::BGSStandardSoundDef*>(form->soundDescriptor) : nullptr;
				if (!def) continue;
				for (const auto& f : def->soundFiles) out.insert(ToKey(f));
			}
			return out;
		};
		const auto moans = keysOf(a_plain);
		const auto climaxes = keysOf(a_climax);
		const auto others = keysOf(a_other);
		std::unordered_set<Key, KeyHash> plain, climax;
		std::size_t shared = 0;
		for (const auto& k : moans) {
			if (others.contains(k) || climaxes.contains(k)) ++shared;
			else plain.insert(k);
		}
		for (const auto& k : climaxes) {
			if (others.contains(k) || moans.contains(k)) ++shared;
			else climax.insert(k);
		}
		const auto nPlain = plain.size();
		const auto nClimax = climax.size();
		g_plain = std::move(plain);
		g_climax = std::move(climax);
		g_plainFrozen.store(true, std::memory_order_release);
		logger::info("Lip-sync: {} plain-moan and {} climax sound files can be replaced by the Director takeover ({} shared between kinds, left alone)", nPlain, nClimax, shared);
	}

	bool IsPlainMoanResource(const RE::BSResource::ID& a_id)
	{
		if (!g_plainFrozen.load(std::memory_order_acquire)) return false;
		return g_plain.contains(ToKey(a_id));
	}

	bool IsClimaxResource(const RE::BSResource::ID& a_id)
	{
		if (!g_plainFrozen.load(std::memory_order_acquire)) return false;
		return g_climax.contains(ToKey(a_id));
	}

	void StopSound(std::uint32_t a_soundID)
	{
		RE::BSSoundHandle h;
		h.soundID = a_soundID;
		h.assumeSuccess = false;
		h.state = RE::BSSoundHandle::AssumedState::kPlaying;
		h.Stop();
	}

	bool SpokenLine(RE::Actor* a_actor)
	{
		if (!a_actor) return false;
		if (auto* fg = a_actor->GetFaceGenAnimationData(); fg && fg->dialogueData) return true;
		if (auto* mtm = RE::MenuTopicManager::GetSingleton()) {
			const auto speaker = mtm->speaker.get();
			if (speaker && speaker.get() == a_actor) return true;
		}
		return false;
	}

	float VoiceBusyUntil(RE::Actor* a_actor)
	{
		if (!a_actor) return 0.0f;
		std::scoped_lock l(g_lock);
		const auto it = g_busy.find(a_actor->GetFormID());
		return it == g_busy.end() ? 0.0f : it->second;
	}

	Played PlayDescriptor(RE::Actor* a_actor, RE::FormID a_descriptor, float a_volume, unsigned a_classMask)
	{
		Played r;
		auto* node = a_actor ? a_actor->Get3D() : nullptr;
		if (!node) {
			r.text = Tr("no actor with a body to play on");
			return r;
		}
		auto* am = RE::BSAudioManager::GetSingleton();
		if (!am) {
			r.text = Tr("audio manager not available");
			return r;
		}
		auto* form = RE::TESForm::LookupByID<RE::BGSSoundDescriptorForm>(a_descriptor);
		if (!form) {
			r.text = I18n::Fmt(Tr("descriptor {:08X} no longer resolves"), a_descriptor);
			return r;
		}
		constexpr int kMaxTries = 6;
		const int tries = a_classMask != 0u ? kMaxTries : 1;
		for (int attempt = 1; attempt <= tries; ++attempt) {
			RE::BSSoundHandle handle;
			// Flags 0x10 is what OStim passes for its own moans.
			if (!am->GetSoundHandle(handle, form, 0x10)) {
				r.text = I18n::Fmt(Tr("the engine would not build a sound from {:08X}"), a_descriptor);
				r.ok = false;
				return r;
			}
			{
				// Before Play(): the start hook runs inside it and must let this one through.
				std::scoped_lock l(g_lock);
				g_ownSounds.push_back(handle.soundID);
				while (g_ownSounds.size() > 64) g_ownSounds.pop_front();
			}
			handle.SetObjectToFollow(node);
			handle.SetVolume(a_volume);
			t_playingOwn = true;
			t_wantClasses = attempt < tries ? a_classMask : 0u;  // the last try is played whatever it is
			t_rejected = false;
			r.ok = handle.Play();
			t_playingOwn = false;
			t_wantClasses = 0u;
			r.soundID = handle.soundID;
			r.tries = attempt;
			if (!t_rejected) break;
			handle.Stop();  // a muted try of the wrong class: stopped, and another file is rolled
			t_rejected = false;
		}
		r.text = I18n::Fmt(Tr("{} {:08X} on {} (sound {}{})"), r.ok ? Tr("played") : Tr("Play() failed for"), a_descriptor, a_actor->GetDisplayFullName(), r.soundID,
			r.tries > 1 ? I18n::Fmt(Tr(", the {} try to get a file of the class asked for"), r.tries) : std::string());
		return r;
	}

	std::string PlayMoanOn(RE::Actor* a_actor, float a_volume)
	{
		RE::FormID id = 0;
		{
			std::scoped_lock l(g_lock);
			if (g_moanForms.empty()) return Tr("no voice-set sound descriptors were found at load");
			thread_local std::mt19937 rng{ std::random_device{}() };
			id = g_moanForms[std::uniform_int_distribution<std::size_t>(0, g_moanForms.size() - 1)(rng)];
		}
		return PlayDescriptor(a_actor, id, a_volume).text;
	}
}
