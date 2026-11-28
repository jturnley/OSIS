// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "Body.h"
#include "Debug.h"
#include "Exclusions.h"

#include "Compat.h"
#include "Scheduler.h"

#include "Scenes.h"
#include "Settings.h"
#include "Virginity.h"

namespace Body
{
	namespace
	{
		constexpr float kRampIn = 0.25f;
		constexpr float kHold = 4.0f;  // through the climax; the original's 1.8 s was over before you noticed it
		constexpr float kRampOut = 0.6f;

		constexpr std::array kToes{ "NPC L Toe0 [LToe]", "NPC R Toe0 [RToe]" };
		// XPMSSE gives every toe two bones of its own under Toe0: "Joint N" at the base and "Toe N"
		// at the middle joint. Feet weighted to them (Aerosmith TJ Feet and similar) can curl toe
		// by toe; on other feet these bones move nothing. Base joint and middle joint bend by these
		// fractions of the toe angle on top of Toe0, the big toe (1) less than the small ones.
		constexpr float kToeBase = 0.35f;
		constexpr float kToeMiddle = 1.0f;
		constexpr std::array kPerToe{ 0.7f, 1.0f, 1.0f, 1.05f, 1.1f };
		constexpr std::array kFingers{
			"NPC L Finger10 [LF10]", "NPC L Finger11 [LF11]", "NPC L Finger20 [LF20]", "NPC L Finger21 [LF21]",
			"NPC L Finger30 [LF30]", "NPC L Finger31 [LF31]", "NPC L Finger40 [LF40]", "NPC L Finger41 [LF41]",
			"NPC R Finger10 [RF10]", "NPC R Finger11 [RF11]", "NPC R Finger20 [RF20]", "NPC R Finger21 [RF21]",
			"NPC R Finger30 [RF30]", "NPC R Finger31 [RF31]", "NPC R Finger40 [RF40]", "NPC R Finger41 [RF41]",
		};

		// XPMSSE's genital chain, base first. The bend is spread along it with the base taking
		// most of it, which is how it actually works; an even spread curls it into a hoop.
		constexpr std::array kGenitals{
			"NPC Genitals01 [Gen01]", "NPC Genitals02 [Gen02]", "NPC Genitals03 [Gen03]",
			"NPC Genitals04 [Gen04]", "NPC Genitals05 [Gen05]", "NPC Genitals06 [Gen06]",
		};
		constexpr std::array kGenitalWeights{ 0.30f, 0.25f, 0.18f, 0.12f, 0.09f, 0.06f };

		struct State
		{
			float magnitude = 0.0f;
			float sustain = 0.0f;        // current sustained flex, eased toward the target
			float sustainTarget = 0.0f;  // set per arc while a foot action is running
			float start = 0.0f;
			float hold = kHold;
			float lastUpdate = 0.0f;
			const RE::NiAVObject* root = nullptr;
			bool reported = false;  // logged the first application of this curl
			std::vector<RE::NiAVObject*> toes;
			std::vector<RE::NiAVObject*> fingers;
			float genital = 0.0f;        // current bend, eased toward the target
			float genitalTarget = 0.0f;  // arousal level, set from the Arousal tick

			// Head tilt: eased toward a target in degrees, about a world axis. The neck bone takes a share of it, the head bone the rest.
			float tilt = 0.0f;
			float tiltTarget = 0.0f;
			RE::NiPoint3 tiltAxis{ 0.0f, 1.0f, 0.0f };
			RE::NiAVObject* head = nullptr;
			RE::NiAVObject* neck = nullptr;  // the head's parent, when that is the neck
			RE::NiMatrix3 headBase{}, headWritten{}, neckBase{}, neckWritten{};  // the animation's rotation, and what we wrote over it
			bool headHas = false, neckHas = false;                              // `...Written` is valid
			bool tiltReported = false;

			// A per-toe bone. No animation drives these, so nothing resets them each frame: the
			// curl is written as rest * rotation, and the rest pose is put back when it ends.
			struct ToeBone
			{
				RE::NiAVObject* node;
				RE::NiMatrix3 rest;
				float scale;  // fraction of the toe angle
				bool base;    // the toe's base joint (its middle joint follows it in the list)
			};
			std::vector<ToeBone> toeBones;

			// Same idea as a toe bone: nothing animates these, so the pose is written over the
			// rest rotation and the rest pose is put back when arousal falls away.
			struct GenBone
			{
				RE::NiAVObject* node;
				RE::NiMatrix3 rest;   // the pose the bend is written over: taken from the bone when we first write it, and again if anything else has moved it since
				float weight;
				RE::NiMatrix3 written{};  // what we wrote last
				bool has = false;         // `written` is valid: we have written this bone and not yet put it back
			};
			std::vector<GenBone> genitals;
		};

		std::mutex g_lock;
		std::unordered_map<RE::FormID, State> g_states;

		// PPA is driving these (from the scene's action, said by the Face engine every tick). `until` is when the claim lapses if it is not repeated.
		struct PPAClaim
		{
			bool genitals = false;
			bool hands = false;
			float until = 0.0f;
		};
		std::unordered_map<RE::FormID, PPAClaim> g_ppa;  // under g_lock
		std::atomic<std::size_t> g_count{ 0 };
		std::string g_status = Tr("idle");

		float StyleScalar()
		{
			// The original's 0.35 for Realistic (the default style) left a ~9 degree toe curl:
			// invisible in a scene. Realistic now keeps most of the curl.
			if (!Settings::Body::bStyleGated) return 1.0f;
			const float style = Settings::StyleValue();
			if (style < 0.5f) return 0.80f;
			if (style < 1.5f) return 0.90f;
			return 1.0f;
		}

		void Start(RE::Actor* a, float mag, float hold)
		{
			if (!a || mag <= 0.0f) return;
			std::scoped_lock l(g_lock);
			auto& st = g_states[a->GetFormID()];
			st.magnitude = std::clamp(mag, 0.0f, 1.0f);
			st.start = Scenes::Now();
			st.hold = hold;
			st.reported = false;
			logger::info("Body: curl {:08X} {} at {:.0f}% for {:.1f} s", a->GetFormID(), a->GetDisplayFullName(), st.magnitude * 100.0f, hold);
			g_count = g_states.size();
			g_status = I18n::Fmt(Tr("{}: curl {:.0f}%"), a->GetDisplayFullName(), st.magnitude * 100.0f);
		}

		bool Animatable(RE::Actor* a)
		{
			return a && !a->IsDead() && !a->IsChild() && a->Is3DLoaded() && !Exclusions::IsExcluded(a);
		}

		RE::NiMatrix3 AxisRotation(int axis, float degrees)
		{
			const float r = degrees * std::numbers::pi_v<float> / 180.0f;
			const float c = std::cos(r);
			const float s = std::sin(r);
			RE::NiMatrix3 m;
			m.entry[0][0] = m.entry[1][1] = m.entry[2][2] = 1.0f;
			m.entry[0][1] = m.entry[0][2] = m.entry[1][0] = m.entry[1][2] = m.entry[2][0] = m.entry[2][1] = 0.0f;
			if (axis == 0) {
				m.entry[1][1] = c, m.entry[1][2] = -s, m.entry[2][1] = s, m.entry[2][2] = c;
			} else if (axis == 1) {
				m.entry[0][0] = c, m.entry[0][2] = s, m.entry[2][0] = -s, m.entry[2][2] = c;
			} else {
				m.entry[0][0] = c, m.entry[0][1] = -s, m.entry[1][0] = s, m.entry[1][1] = c;
			}
			return m;
		}

		// Rotation by a_degrees about a unit axis (Rodrigues).
		RE::NiMatrix3 AxisAngle(const RE::NiPoint3& a, float a_degrees)
		{
			const float r = a_degrees * std::numbers::pi_v<float> / 180.0f;
			const float c = std::cos(r);
			const float s = std::sin(r);
			const float t = 1.0f - c;
			RE::NiMatrix3 m;
			m.entry[0][0] = t * a.x * a.x + c, m.entry[0][1] = t * a.x * a.y - s * a.z, m.entry[0][2] = t * a.x * a.z + s * a.y;
			m.entry[1][0] = t * a.x * a.y + s * a.z, m.entry[1][1] = t * a.y * a.y + c, m.entry[1][2] = t * a.y * a.z - s * a.x;
			m.entry[2][0] = t * a.x * a.z - s * a.y, m.entry[2][1] = t * a.y * a.z + s * a.x, m.entry[2][2] = t * a.z * a.z + c;
			return m;
		}

		// A parent-frame axis in the frame of a bone with local rotation a_rot: rot^T * axis.
		RE::NiPoint3 ToLocal(const RE::NiMatrix3& a_rot, const RE::NiPoint3& a_axis)
		{
			return {
				a_rot.entry[0][0] * a_axis.x + a_rot.entry[1][0] * a_axis.y + a_rot.entry[2][0] * a_axis.z,
				a_rot.entry[0][1] * a_axis.x + a_rot.entry[1][1] * a_axis.y + a_rot.entry[2][1] * a_axis.z,
				a_rot.entry[0][2] * a_axis.x + a_rot.entry[1][2] * a_axis.y + a_rot.entry[2][2] * a_axis.z,
			};
		}

		constexpr float kNeckShare = 0.35f;  // of a tilt, taken by the neck bone
		constexpr float kTiltEase = 1.4f;    // seconds to close most of the way to the tilt: a slow lean, not a twitch

		bool SameRot(const RE::NiMatrix3& a, const RE::NiMatrix3& b)
		{
			for (int i = 0; i < 3; ++i) {
				for (int j = 0; j < 3; ++j) {
					if (std::abs(a.entry[i][j] - b.entry[i][j]) > 1.0e-4f) return false;
				}
			}
			return true;
		}

		// A bone's rotation this frame without our tilt. The animation writes the bone every frame, and then it is the fresh pose; if it did not, the rotation is still
		// the one we wrote last time, and the pose is the one we kept, so a tilt is never stacked on a tilt.
		const RE::NiMatrix3& FreshPose(RE::NiAVObject* n, bool hasWritten, const RE::NiMatrix3& written, RE::NiMatrix3& base)
		{
			if (!(hasWritten && SameRot(n->local.rotate, written))) base = n->local.rotate;
			return base;
		}

		void RestoreHead(State& st)
		{
			if (st.neck && st.neckHas && SameRot(st.neck->local.rotate, st.neckWritten)) st.neck->local.rotate = st.neckBase;
			if (st.head && st.headHas && SameRot(st.head->local.rotate, st.headWritten)) st.head->local.rotate = st.headBase;
			st.neckHas = st.headHas = false;
		}

		// Roll by st.tilt degrees about the world axis. The world rotation wanted at the head is R(total); the neck turns by its share about the axis as seen from its
		// parent, and the head by the rest as seen from the neck's own (original) world rotation, which is what makes the two add up to R(total) at the head.
		void ApplyTilt(State& st)
		{
			if (!st.head || !st.head->parent) return;
			const float len = std::sqrt(st.tiltAxis.x * st.tiltAxis.x + st.tiltAxis.y * st.tiltAxis.y + st.tiltAxis.z * st.tiltAxis.z);
			if (len < 0.001f) return;
			const RE::NiPoint3 axis{ st.tiltAxis.x / len, st.tiltAxis.y / len, st.tiltAxis.z / len };
			RE::NiAVObject* top = st.head;
			if (st.neck && st.neck->parent) {
				const float neckDeg = st.tilt * kNeckShare;
				const auto axisNeck = ToLocal(st.neck->parent->world.rotate, axis);
				const auto axisHead = ToLocal(st.neck->world.rotate, axis);
				const auto& neckPose = FreshPose(st.neck, st.neckHas, st.neckWritten, st.neckBase);
				const auto& headPose = FreshPose(st.head, st.headHas, st.headWritten, st.headBase);
				st.neck->local.rotate = AxisAngle(axisNeck, neckDeg) * neckPose;
				st.head->local.rotate = AxisAngle(axisHead, st.tilt - neckDeg) * headPose;
				st.neckWritten = st.neck->local.rotate;
				st.neckHas = true;
				top = st.neck;
			} else {
				const auto axisHead = ToLocal(st.head->parent->world.rotate, axis);
				const auto& headPose = FreshPose(st.head, st.headHas, st.headWritten, st.headBase);
				st.head->local.rotate = AxisAngle(axisHead, st.tilt) * headPose;
			}
			st.headWritten = st.head->local.rotate;
			st.headHas = true;
			RE::NiUpdateData ctx{ 0.0f, RE::NiUpdateData::Flag::kNone };
			top->UpdateDownwardPass(ctx, 0);
		}

		// Put the genital bones back, but only those still exactly as we wrote them. If the animation or another mod (PPA) has moved one since, it is theirs
		// and is left as it is. Returns whether anything was written.
		bool RestoreGenitals(State& st)
		{
			bool any = false;
			for (auto& b : st.genitals) {
				if (b.has && SameRot(b.node->local.rotate, b.written)) {
					b.node->local.rotate = b.rest;
					any = true;
				}
				b.has = false;
			}
			return any;
		}

		void RestoreToes(State& st)
		{
			for (auto& b : st.toeBones) b.node->local.rotate = b.rest;
			RestoreGenitals(st);
			RestoreHead(st);
		}

		void Resolve(State& st, RE::NiAVObject* root)
		{
			st.root = root;
			st.toes.clear();
			st.fingers.clear();
			st.toeBones.clear();
			for (const char* n : kToes) {
				if (auto* o = root->GetObjectByName(n)) st.toes.push_back(o);
			}
			for (const auto& [side, foot] : { std::pair{ 'L', "Lft " }, std::pair{ 'R', "Rft " } }) {
				for (int i = 1; i <= 5; ++i) {
					auto* base = root->GetObjectByName(RE::BSFixedString(std::format("NPC {} Joint {} [{}]", side, i, foot)));
					auto* middle = root->GetObjectByName(RE::BSFixedString(std::format("NPC {} Toe {} [{}]", side, i, foot)));
					if (base) st.toeBones.push_back({ base, base->local.rotate, kToeBase * kPerToe[i - 1], true });
					if (middle) st.toeBones.push_back({ middle, middle->local.rotate, kToeMiddle * kPerToe[i - 1], false });
				}
			}
			for (const char* n : kFingers) {
				if (auto* o = root->GetObjectByName(n)) st.fingers.push_back(o);
			}
			st.head = root->GetObjectByName("NPC Head [Head]");
			st.neck = nullptr;
			st.headHas = st.neckHas = false;
			if (st.head && st.head->parent) {
				const char* parentName = st.head->parent->name.c_str();
				if (parentName && std::string_view(parentName).contains("Neck")) st.neck = st.head->parent;
			}
			st.genitals.clear();
			for (size_t i = 0; i < kGenitals.size(); ++i) {
				if (auto* o = root->GetObjectByName(kGenitals[i])) st.genitals.push_back({ o, o->local.rotate, kGenitalWeights[i] });
			}
		}
	}

	// A foot action is running: hold a low flex so the toes are working, not frozen. Scaled by
	// excitement so it builds, and never more than the climax curl, which still wins outright.
	void OnPaint(const Pulse::Beat& b)
	{
		if (b.actor && Virginity::IsBroken(b.actor)) return;
		float want = 0.0f;
		if (b.footAction && b.actor) {
			std::scoped_lock l(Settings::lock);
			if (Settings::Body::bFootFlex && Settings::Body::bEnabled && Settings::Body::bToe &&
				Settings::General::bEnabled && !Compat::Disabled(Compat::kBody)) {
				const float excite = std::clamp(static_cast<float>(b.raw) / 100.0f, 0.0f, 1.0f);
				want = Settings::Body::fFootFlexScale * Settings::Body::fStrength * StyleScalar() * (0.4f + 0.6f * excite);
			}
		}
		if (!b.actor) return;
		std::scoped_lock l(g_lock);
		auto it = g_states.find(b.actor->GetFormID());
		if (it == g_states.end()) {
			if (want <= 0.0f) return;
			if (!Animatable(b.actor)) return;
			it = g_states.emplace(b.actor->GetFormID(), State{}).first;
		}
		it->second.sustainTarget = std::clamp(want, 0.0f, 1.0f);
		g_count = g_states.size();
	}

	void SetGenitalResponse(RE::Actor* a, float level)
	{
		if (!a) return;
		// No Settings::lock here on purpose: the caller runs under its own module lock, and
		// taking the settings lock below one inverts the project's lock order. Whether the
		// feature is on is decided by the caller, which already holds a settings snapshot.
		// Compat is read without a lock by design, as elsewhere.
		if (Compat::Disabled(Compat::kBody)) level = 0.0f;
		level = std::clamp(level, 0.0f, 1.0f);
		std::scoped_lock l(g_lock);
		auto it = g_states.find(a->GetFormID());
		if (it == g_states.end()) {
			if (level <= 0.0f) return;  // nothing to do and nothing to put back
			if (!Animatable(a)) return;
			it = g_states.emplace(a->GetFormID(), State{}).first;
		}
		if (std::abs(it->second.genitalTarget - level) >= 0.05f) Debug::Log(Debug::Cat::Body, "{}: genital bend target {:.2f} (was {:.2f})", Debug::Label(a), level, it->second.genitalTarget);
		it->second.genitalTarget = level;
		g_count = g_states.size();
	}

	void SetPPAYield(RE::Actor* a, bool genitals, bool hands)
	{
		if (!a) return;
		std::scoped_lock l(g_lock);
		const auto id = a->GetFormID();
		const auto it = g_ppa.find(id);
		const bool wasGenitals = it != g_ppa.end() && it->second.genitals;
		const bool wasHands = it != g_ppa.end() && it->second.hands;
		if (genitals != wasGenitals || hands != wasHands) {
			if (genitals || hands) {
				logger::info("Body: PPA is expected to be driving {:08X} {}'s {}; OSIS leaves {} alone while it does", id, a->GetDisplayFullName(),
					genitals && hands ? "genitals and hands" : genitals ? "genitals" : "hands", genitals && hands ? "them" : "it");
			} else {
				logger::info("Body: PPA is no longer driving {:08X} {}; the bones are OSIS's again", id, a->GetDisplayFullName());
			}
		}
		if (!genitals && !hands) {
			if (it != g_ppa.end()) g_ppa.erase(it);
			return;
		}
		auto& c = g_ppa[id];
		c.genitals = genitals;
		c.hands = hands;
		c.until = Scenes::Now() + 1.5f;
	}

	void TestGenitals(RE::Actor* a)
	{
		SetGenitalResponse(a, 1.0f);
		if (!a) return;
		Scheduler::After(6.0f, [h = a->GetHandle()]() {
			if (auto actor = h.get()) SetGenitalResponse(actor.get(), 0.0f);
		});
	}

	void SetHeadTilt(RE::Actor* a, float degrees, const RE::NiPoint3& axis)
	{
		if (!a) return;
		if (Compat::Disabled(Compat::kBody)) degrees = 0.0f;  // read without Settings::lock, as in SetGenitalResponse: the caller holds its own module's lock
		degrees = std::clamp(degrees, -40.0f, 40.0f);
		std::scoped_lock l(g_lock);
		auto it = g_states.find(a->GetFormID());
		if (it == g_states.end()) {
			if (degrees == 0.0f) return;  // nothing to do and nothing to put back
			if (!Animatable(a)) return;
			it = g_states.emplace(a->GetFormID(), State{}).first;
		}
		if (std::abs(it->second.tiltTarget - degrees) > 0.5f) Debug::Log(Debug::Cat::Body, "{}: head tilt target {:.1f} deg about ({:.2f}, {:.2f}) (was {:.1f})", Debug::Label(a), degrees, axis.x, axis.y, it->second.tiltTarget);
		it->second.tiltTarget = degrees;
		it->second.tiltAxis = axis;
		g_count = g_states.size();
	}

	void TestHeadTilt(RE::Actor* a)
	{
		if (!a) return;
		float deg;
		{
			std::scoped_lock l(Settings::lock);
			deg = Settings::Body::fHeadTiltDegrees;
		}
		RE::NiPoint3 axis{ std::sin(a->GetAngleZ()), std::cos(a->GetAngleZ()), 0.0f };  // straight ahead, alone
		if (auto* t = Scenes::ThreadOf(a)) {
			for (auto& sl : t->slots) {
				auto* o = sl.Get();
				if (!o || o == a) continue;
				auto d = o->GetPosition() - a->GetPosition();
				d.z = 0.0f;
				if (d.Length() > 1.0f) axis = d / d.Length();
				break;
			}
		}
		SetHeadTilt(a, deg, axis);
		Scheduler::After(6.0f, [h = a->GetHandle()]() {
			if (auto actor = h.get()) SetHeadTilt(actor.get(), 0.0f, RE::NiPoint3{ 0.0f, 1.0f, 0.0f });
		});
	}

	void OnClimaxPeak(RE::Actor* a, float value)
	{
		if (Virginity::IsBroken(a)) return;  // shut down: no toe curl, no grip
		float mag;
		{
			std::scoped_lock l(Settings::lock);
			if (Compat::Disabled(Compat::kBody) || !Settings::Body::bEnabled || !Settings::General::bEnabled) {
				logger::info("Body: climax ignored (module off: compat {}, enabled {}, general {})",
					Compat::Disabled(Compat::kBody), Settings::Body::bEnabled, Settings::General::bEnabled);
				return;
			}
			mag = std::clamp(Settings::Body::fStrength * StyleScalar() * std::clamp(value, 0.35f, 1.0f), 0.0f, 1.0f);
		}
		if (!Animatable(a) || !Scenes::InAnyScene(a)) {
			logger::info("Body: climax ignored for {:08X} (animatable {}, in scene {})", a ? a->GetFormID() : 0, Animatable(a), a && Scenes::InAnyScene(a));
			return;
		}
		Start(a, mag, kHold);
	}

	void Test(RE::Actor* a)
	{
		if (!Animatable(a)) return;
		Start(a, 0.85f, 2.0f);
	}

	void ClearActor(RE::Actor* a)
	{
		if (!a) return;
		std::scoped_lock l(g_lock);
		// Letting the ramp-out run avoids a snap; an immediate stop is only needed on unload.
		if (auto it = g_states.find(a->GetFormID()); it != g_states.end()) {
			auto& st = it->second;
			const float now = Scenes::Now();
			if (now - st.start < kRampIn + st.hold) st.start = now - (kRampIn + st.hold);
			st.sustainTarget = 0.0f;  // the next Paint puts it back if a foot action is still running
			st.tiltTarget = 0.0f;
		}
	}

	void ClearAll()
	{
		std::scoped_lock l(g_lock);
		for (auto& [id, st] : g_states) {
			auto* a = RE::TESForm::LookupByID<RE::Actor>(id);
			if (a && st.root && a->Get3D1(false) == st.root) RestoreToes(st);
		}
		g_states.clear();
		g_ppa.clear();
		g_count = 0;
		g_status = Tr("cleared");
	}

	std::string Describe(RE::Actor* a)
	{
		if (!a) return Tr("none");
		std::scoped_lock l(g_lock);
		const auto id = a->GetFormID();
		std::string claim = Tr("none");
		if (const auto c = g_ppa.find(id); c != g_ppa.end()) claim = std::format("genitals={} hands={} (lapses in {:.1f} s)", c->second.genitals, c->second.hands, c->second.until - Scenes::Now());
		const auto it = g_states.find(id);
		if (it == g_states.end()) return "no bone state | PPA claim: " + claim;
		const auto& st = it->second;
		const float now = Scenes::Now();
		return std::format("curl {:.2f} (sustain {:.2f} -> {:.2f}, began {:.1f} s ago, hold {:.1f} s; bones: {} toe + {} per-toe, {} finger) | genital bend {:.2f} -> {:.2f} ({} bones) | head tilt {:.1f} -> {:.1f} deg | PPA claim: {}",
			st.magnitude, st.sustain, st.sustainTarget, st.start > 0.0f ? now - st.start : 0.0f, st.hold, st.toes.size(), st.toeBones.size(), st.fingers.size(), st.genital, st.genitalTarget,
			st.genitals.size(), st.tilt, st.tiltTarget, claim);
	}

	std::string Status()
	{
		std::scoped_lock l(g_lock);
		return I18n::Fmt(Tr("{} ({} actor(s) curling)"), g_status, g_states.size());
	}

	void Update(RE::Actor* a, float)
	{
		if (g_count.load(std::memory_order_relaxed) == 0 || !a) return;
		{
			// Runs for every animated actor on the job threads; skip the settings lock for
			// the ones that aren't curling.
			std::scoped_lock l(g_lock);
			if (!g_states.contains(a->GetFormID())) return;
		}
		bool toe, hand, genitals;
		float toeDeg, fingerDeg, perToe, genitalDeg;
		int axis, genitalAxis;
		{
			std::scoped_lock l(Settings::lock);
			perToe = Settings::Body::fPerToe;
			toe = Settings::Body::bToe;
			hand = Settings::Body::bHand;
			toeDeg = Settings::Body::fToeDegrees;
			fingerDeg = Settings::Body::fFingerDegrees;
			axis = Settings::Body::iCurlAxis;
			genitals = Settings::Body::bGenitals;
			genitalDeg = Settings::Body::fGenitalDegrees;
			genitalAxis = Settings::Body::iGenitalAxis;
		}
		std::scoped_lock l(g_lock);
		auto it = g_states.find(a->GetFormID());
		if (it == g_states.end()) return;
		auto& st = it->second;

		// Whatever PPA is driving is not ours to touch this frame.
		bool ppaGenitals = false, ppaHands = false;
		if (const auto claim = g_ppa.find(a->GetFormID()); claim != g_ppa.end() && claim->second.until >= Scenes::Now()) {
			ppaGenitals = claim->second.genitals;
			ppaHands = claim->second.hands;
		}

		const float t = Scenes::Now() - st.start;
		float env;
		if (st.magnitude <= 0.0f) env = 0.0f;  // sustained flex only: no climax curl running
		else if (t < kRampIn) env = t / kRampIn;
		else if (t < kRampIn + st.hold) env = 1.0f;
		else env = 1.0f - (t - kRampIn - st.hold) / kRampOut;
		// Ease the sustained flex in and out so starting or ending a foot action doesn't snap.
		constexpr float kSustainEase = 0.9f;  // seconds to close most of the gap
		const float dtEase = std::clamp(Scenes::Now() - st.lastUpdate, 0.0f, 0.5f);
		st.lastUpdate = Scenes::Now();
		st.sustain += (st.sustainTarget - st.sustain) * (1.0f - std::exp(-dtEase / kSustainEase));
		if (std::abs(st.sustainTarget - st.sustain) < 0.005f) st.sustain = st.sustainTarget;
		// Slower than the foot flex on purpose: this follows arousal, which is itself gradual,
		// and a fast ease here reads as a twitch.
		constexpr float kGenitalEase = 2.5f;
		st.genital += (st.genitalTarget - st.genital) * (1.0f - std::exp(-dtEase / kGenitalEase));
		if (std::abs(st.genitalTarget - st.genital) < 0.004f) st.genital = st.genitalTarget;
		st.tilt += (st.tiltTarget - st.tilt) * (1.0f - std::exp(-dtEase / kTiltEase));
		if (std::abs(st.tiltTarget - st.tilt) < 0.05f) st.tilt = st.tiltTarget;

		auto* root = a->Get3D1(false);
		if (env <= 0.0f && st.sustain <= 0.0f && st.genital <= 0.0f && st.tilt == 0.0f && st.tiltTarget == 0.0f) {
			if (root && root == st.root) {
				const bool hadGenitals = std::ranges::any_of(st.genitals, [](const auto& b) { return b.has; });
				RestoreToes(st);
				RE::NiUpdateData done{ 0.0f, RE::NiUpdateData::Flag::kNone };
				for (auto* n : st.toes) n->UpdateDownwardPass(done, 0);
				if (hadGenitals && !st.genitals.empty()) st.genitals.front().node->UpdateDownwardPass(done, 0);
			}
			g_states.erase(it);
			g_count = g_states.size();
			return;
		}
		env = env > 0.0f ? env * env * (3.0f - 2.0f * env) : 0.0f;  // smoothstep

		if (!root) return;
		if (root != st.root) Resolve(st, root);
		if (!st.reported) {
			st.reported = true;
			logger::info("Body: applying curl on {:08X}: {} toe bone(s) + {} per-toe bone(s), {} finger bone(s), axis {}, toes {:.0f} deg, fingers {:.0f} deg at peak",
				a->GetFormID(), st.toes.size(), st.toeBones.size(), st.fingers.size(), axis, toeDeg * st.magnitude, fingerDeg * st.magnitude);
		}

		// The climax curl wins while it lasts; otherwise the sustained flex holds the toes.
		const float k = std::max(st.magnitude * env, st.sustain);
		if (toe) {
			const auto r = AxisRotation(axis, toeDeg * k);  // toes curl down (the negative angle bent them up)
			for (auto* n : st.toes) n->local.rotate = n->local.rotate * r;
		}
		// Each toe bends further at its own joints, about the same side-to-side axis as Toe0
		// (the base joints hang off Toe0, so its axis is taken into each bone's own frame).
		RE::NiPoint3 footAxis{ 0.0f, 0.0f, 0.0f };
		(axis == 0 ? footAxis.x : axis == 1 ? footAxis.y : footAxis.z) = 1.0f;
		RE::NiPoint3 baseAxis = footAxis;
		for (auto& b : st.toeBones) {
			// The middle joint's parent is its base joint.
			const auto local = ToLocal(b.rest, b.base ? footAxis : baseAxis);
			if (b.base) baseAxis = local;
			const float deg = toe ? toeDeg * k * perToe * b.scale : 0.0f;
			b.node->local.rotate = b.rest * AxisAngle(local, deg);
		}
		const bool handsOn = hand && !ppaHands;  // a hand holding a penis is PPA's while it does
		if (handsOn) {
			const auto r = AxisRotation(axis, fingerDeg * k);  // fingers close
			for (auto* n : st.fingers) n->local.rotate = n->local.rotate * r;
		}
		// The genital chain hangs off the pelvis and no animation touches it, so the bend is written over the bone's own pose rather than multiplied into the
		// animated one. It is written only while the bend is in use, never while PPA is driving the chain (PPA animates these same six bones during
		// penetration), and put back only if the bones are still as we left them.
		bool genitalsTouched = false;
		if (genitals && st.genital > 0.0f && !ppaGenitals) {
			for (auto& b : st.genitals) {
				// The pose to bend: what the bone holds now if anything else has moved it since we wrote it (or we never have), else the one we kept.
				if (!(b.has && SameRot(b.node->local.rotate, b.written))) b.rest = b.node->local.rotate;
				b.node->local.rotate = b.rest * AxisRotation(genitalAxis, genitalDeg * st.genital * b.weight);
				b.written = b.node->local.rotate;
				b.has = true;
			}
			genitalsTouched = !st.genitals.empty();
		} else if (RestoreGenitals(st)) {
			genitalsTouched = true;
		}
		if (st.tilt != 0.0f) {
			if (!st.tiltReported) {
				st.tiltReported = true;
				logger::info("Body: head tilt on {:08X} {}: {:.1f} deg about the line to who they look at (neck bone {})", a->GetFormID(), a->GetDisplayFullName(), st.tiltTarget, st.neck != nullptr);
			}
			ApplyTilt(st);
		} else if (st.headHas || st.neckHas) {
			RestoreHead(st);
		}
		// Push the new local rotations to world space now, bone and children (the fingertip
		// segments). If the engine already ran its world pass for this skeleton, a local-only
		// change would be overwritten by the next animation pose before it was ever drawn.
		// Downward only: parents are shared with the rest of the scene.
		RE::NiUpdateData ctx{ 0.0f, RE::NiUpdateData::Flag::kNone };
		if (toe || !st.toeBones.empty()) {
			for (auto* n : st.toes) n->UpdateDownwardPass(ctx, 0);  // covers the per-toe bones below it
		}
		if (handsOn) {
			for (auto* n : st.fingers) n->UpdateDownwardPass(ctx, 0);
		}
		// Only the first bone needs the pass: the rest of the chain are its children. And only when we wrote or put back the chain this frame.
		if (genitalsTouched) st.genitals.front().node->UpdateDownwardPass(ctx, 0);
	}
}
