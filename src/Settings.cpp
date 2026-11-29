// SPDX-License-Identifier: GPL-3.0-or-later
// OStim Standalone Immersive Sex (OSIS) - Copyright (C) 2026 jturnley
// Free software under the GNU General Public License v3 or later; see LICENSE in this
// repository. Distributed WITHOUT ANY WARRANTY. <https://www.gnu.org/licenses/>

#include "Settings.h"

#include <fstream>
#include <iterator>

#include "Debug.h"

namespace Settings
{
	namespace
	{
		constexpr auto kIniPath = "Data/SKSE/Plugins/OSIS.ini";
		constexpr auto kTablePath = "Data/SKSE/Plugins/OSIS/morphs.json";

		using Ref = std::variant<bool*, int*, float*, std::string*>;

		struct Binding
		{
			const char* section;
			const char* key;
			Ref ref;
		};

		// The moan rules: iMoan<Personality><Phase>Kind and ...Volume, one pair for each of the nine personalities and three phases.
		void AddMoanRuleRows(std::vector<Binding>& a_rows)
		{
			static std::deque<std::string> keys;  // the table holds pointers into these
			static constexpr std::array<const char*, 9> kPers{ "Balanced", "Stoic", "Vocal", "Shy", "Dominant", "Timid", "Submissive", "Wild", "Crazed" };
			static constexpr std::array<const char*, 3> kPhase{ "Early", "Late", "Climax" };
			for (std::size_t p = 0; p < kPers.size(); ++p) {
				for (std::size_t ph = 0; ph < kPhase.size(); ++ph) {
					keys.push_back(std::format("iMoan{}{}Kind", kPers[p], kPhase[ph]));
					a_rows.push_back({ "Audio", keys.back().c_str(), &Audio::rules[p][ph].kind });
					keys.push_back(std::format("iMoan{}{}Volume", kPers[p], kPhase[ph]));
					a_rows.push_back({ "Audio", keys.back().c_str(), &Audio::rules[p][ph].level });
				}
			}
		}

		// One row per persisted setting; Load and Save walk the same table.
		const std::vector<Binding>& Bindings()
		{
			static const std::vector<Binding> rows = [] {
			std::vector<Binding> v = {
				{ "General", "bEnabled", &General::bEnabled },
				{ "General", "bIncludeNPCs", &General::bIncludeNPCs },
				{ "General", "bNPCOnlyScenes", &General::bNPCOnlyScenes },
				{ "General", "fNPCSceneRadius", &General::fNPCSceneRadius },
				{ "General", "bPulseBus", &General::bPulseBus },
				{ "General", "bAnimationHooks", &General::bAnimationHooks },
				{ "General", "bDebug", &General::bDebug },
				{ "General", "sLanguage", &General::sLanguage },
				{ "General", "fDebugSnapshotSeconds", &General::fDebugSnapshotSeconds },
				{ "General", "iSettingsRevision", &General::iSettingsRevision },

				{ "Audio", "bPersonalityVolume", &Audio::bPersonalityVolume },
				{ "Audio", "fMoanMaster", &Audio::fMoanMaster },
				{ "Audio", "bMouthFollowsVolume", &Audio::bMouthFollowsVolume },
				{ "Audio", "bLevelMoans", &Audio::bLevelMoans },
				{ "Audio", "fLevelStrength", &Audio::fLevelStrength },
				{ "Audio", "fLevelMaxCut", &Audio::fLevelMaxCut },
				{ "Audio", "bSelectMoans", &Audio::bSelectMoans },
				{ "Audio", "bQuietDuringLines", &Audio::bQuietDuringLines },
				{ "Audio", "fLineDuck", &Audio::fLineDuck },
				{ "Audio", "fSpokenLineVolume", &Audio::fSpokenLineVolume },
				{ "Audio", "fVolumeQuiet", &Audio::fVolumeQuiet },
				{ "Audio", "fVolumeLoud", &Audio::fVolumeLoud },
				{ "Audio", "fVolumeHigh", &Audio::fVolumeHigh },

				{ "Face", "bEnabled", &Face::bEnabled },
				{ "Face", "iMode", &Face::iMode },
				{ "Face", "fGlobalStrength", &Face::fGlobalStrength },
				{ "Face", "fDirectorGain", &Face::fDirectorGain },
				{ "Face", "fOpenness", &Face::fOpenness },
				{ "Face", "bDirectorLibrary", &Face::bDirectorLibrary },
				{ "Face", "fClimaxSeconds", &Face::fClimaxSeconds },
				{ "Face", "fRapidOrgasmSeconds", &Face::fRapidOrgasmSeconds },
				{ "Face", "bClimaxPool", &Face::bClimaxPool },
				{ "Face", "bBuildupFaces", &Face::bBuildupFaces },
				{ "Face", "fBuildupShare", &Face::fBuildupShare },
				{ "Face", "fBaseInterval", &Face::fBaseInterval },
				{ "Face", "fIntervalJitter", &Face::fIntervalJitter },
				{ "Face", "fTransition", &Face::fTransition },
				{ "Face", "iProfile", &Face::iProfile },
				{ "Face", "fStyle", &Face::fStyle },
				{ "Face", "fEyeStrength", &Face::fEyeStrength },
				{ "Face", "bTakeOverFace", &Face::bTakeOverFace },
				{ "Face", "bRoleAware", &Face::bRoleAware },
				{ "Face", "bActTypeAware", &Face::bActTypeAware },
				{ "Face", "bPaceBoost", &Face::bPaceBoost },
				{ "Face", "bCinematic", &Face::bCinematic },
				{ "Face", "bBreathing", &Face::bBreathing },
				{ "Face", "bNaturalDetail", &Face::bNaturalDetail },
				{ "Face", "bGaze", &Face::bGaze },
#if !OSIS_LITE
				{ "Face", "bGazeConsentOnly", &Face::bGazeConsentOnly },
#endif
				{ "Face", "bClimaxChoreo", &Face::bClimaxChoreo },
#if OSIS_BIO_TABLES
				{ "Face", "bBioPersonality", &Face::bBioPersonality },
#endif
				{ "Face", "bVoiceArchetype", &Face::bVoiceArchetype },
				{ "Face", "bPositionalDomSub", &Face::bPositionalDomSub },
				{ "Face", "bRichEmotions", &Face::bRichEmotions },
				{ "Face", "bMouthVariety", &Face::bMouthVariety },
				{ "Face", "bDeviceAware", &Face::bDeviceAware },
				{ "Face", "bSleepingEyesClosed", &Face::bSleepingEyesClosed },
				{ "Face", "bExposureAware", &Face::bExposureAware },
				{ "Face", "bYieldOralMouth", &Face::bYieldOralMouth },
				{ "Face", "bYieldMouthToPPA", &Face::bYieldMouthToPPA },
				{ "Face", "bDialogueMouthYield", &Face::bDialogueMouthYield },
				{ "Face", "bBodyDemo", &Face::bBodyDemo },
				{ "Face", "bExcitementGradient", &Face::bExcitementGradient },
				{ "Face", "bSpeedSync", &Face::bSpeedSync },
				{ "Face", "bRoleMetadata", &Face::bRoleMetadata },
#if !OSIS_LITE
				{ "Face", "bAggressorGrammar", &Face::bAggressorGrammar },
				{ "Face", "bSpellNonConsent", &Face::bSpellNonConsent },
				{ "Face", "bNCSceneLock", &Face::bNCSceneLock },
				{ "Face", "fNCAutoInterval", &Face::fNCAutoInterval },
#endif
				{ "Face", "bPhraseGrammar", &Face::bPhraseGrammar },
#if !OSIS_LITE
				{ "Face", "bConsentGuardrails", &Face::bConsentGuardrails },
				{ "Face", "bHardExclusionGate", &Face::bHardExclusionGate },
				{ "Face", "bNoDistressOverwhelm", &Face::bNoDistressOverwhelm },
				{ "Face", "bBrokenAfterClimax", &Face::bBrokenAfterClimax },
				{ "Face", "bConsentExcitement", &Face::bConsentExcitement },
				{ "Face", "fVictimExcitementMult", &Face::fVictimExcitementMult },
				{ "Face", "fAggressorExcitementMult", &Face::fAggressorExcitementMult },
#endif
				{ "Face", "bHeadflow", &Face::bHeadflow },
				{ "Face", "bGroupConductor", &Face::bGroupConductor },
				{ "Face", "bScenarioCycler", &Face::bScenarioCycler },
				{ "Face", "bOverwhelmFace", &Face::bOverwhelmFace },
				{ "Face", "bNormalState", &Face::bNormalState },
				{ "Face", "fNormalIntensity", &Face::fNormalIntensity },
				{ "Face", "fNormalGazeFrequency", &Face::fNormalGazeFrequency },
				{ "Face", "bNormalPreWarm", &Face::bNormalPreWarm },
				{ "Face", "bNormalGlancePlayer", &Face::bNormalGlancePlayer },
				{ "Face", "bWatcher", &Face::bWatcher },
				{ "Face", "bAhegaoModYield", &Face::bAhegaoModYield },
				{ "Face", "bAhegaoAutoYield", &Face::bAhegaoAutoYield },
				{ "Face", "bResetGuard", &Face::bResetGuard },
				{ "Face", "bAnimeTongue", &Face::bAnimeTongue },
				{ "Face", "bAnimeTongueFull", &Face::bAnimeTongueFull },
				{ "Face", "bTongueLife", &Face::bTongueLife },
				{ "Face", "fAnimeStart", &Face::fAnimeStart },
				{ "Face", "fAnimeEnd", &Face::fAnimeEnd },
				{ "Face", "bSPIDPersonality", &Face::bSPIDPersonality },
				{ "Face", "bRolePersonality", &Face::bRolePersonality },
				{ "Face", "bOBlushSync", &Face::bOBlushSync },
				{ "Face", "iPlayerPersonality", &Face::iPlayerPersonality },
				{ "Face", "fNewPersonalityShare", &Face::fNewPersonalityShare },
				{ "Face", "bPersonalityExcitement", &Face::bPersonalityExcitement },
				{ "Face", "fWildExcitementMult", &Face::fWildExcitementMult },
				{ "Face", "fStoicExcitementMult", &Face::fStoicExcitementMult },
				{ "Face", "bPersonalityControl", &Face::bPersonalityControl },
				{ "Face", "fControlMaxHold", &Face::fControlMaxHold },
				{ "Face", "fRepeatOrgasmGap", &Face::fRepeatOrgasmGap },
				{ "Face", "fCrazedDriveMult", &Face::fCrazedDriveMult },
				{ "Face", "fCrazedBlinkSeconds", &Face::fCrazedBlinkSeconds },
				{ "Face", "fDominantExcitementMult", &Face::fDominantExcitementMult },
#if !OSIS_LITE
				{ "Face", "fSubmissiveRoughMult", &Face::fSubmissiveRoughMult },
#endif

				{ "Body", "bEnabled", &Body::bEnabled },
				{ "Body", "fStrength", &Body::fStrength },
				{ "Body", "bToe", &Body::bToe },
				{ "Body", "bHand", &Body::bHand },
				{ "Body", "bStyleGated", &Body::bStyleGated },
				{ "Body", "fToeDegrees", &Body::fToeDegrees },
				{ "Body", "fPerToe", &Body::fPerToe },
				{ "Body", "fFingerDegrees", &Body::fFingerDegrees },
				{ "Body", "bFootFlex", &Body::bFootFlex },
				{ "Body", "fFootFlexScale", &Body::fFootFlexScale },
				{ "Body", "iCurlAxis", &Body::iCurlAxis },
				{ "Body", "bGenitals", &Body::bGenitals },
				{ "Body", "fGenitalDegrees", &Body::fGenitalDegrees },
				{ "Body", "iGenitalAxis", &Body::iGenitalAxis },
				{ "Body", "bYieldToPPA", &Body::bYieldToPPA },
				{ "Body", "bHeadTilt", &Body::bHeadTilt },
				{ "Body", "fHeadTiltDegrees", &Body::fHeadTiltDegrees },

				{ "Skin", "bEnabled", &Skin::bEnabled },
				{ "Skin", "fStrength", &Skin::fStrength },
				{ "Skin", "bBlush", &Skin::bBlush },
#if !OSIS_LITE
				{ "Skin", "bTears", &Skin::bTears },
				{ "Skin", "bEmoTears", &Skin::bEmoTears },
#endif
				{ "Skin", "bSaliva", &Skin::bSaliva },
				{ "Skin", "bStyleGated", &Skin::bStyleGated },
				{ "Skin", "bFemaleOnly", &Skin::bFemaleOnly },
				{ "Skin", "bMatteOverlays", &Skin::bMatteOverlays },
				{ "Skin", "iFaceFirstSlot", &Skin::iFaceFirstSlot },
				{ "Skin", "sBlushPath", &Skin::sBlushPath },
#if !OSIS_LITE
				{ "Skin", "sTearPath", &Skin::sTearPath },
#endif
				{ "Skin", "sSalivaPath", &Skin::sSalivaPath },

				{ "LipSync", "bEnabled", &LipSync::bEnabled },
				{ "LipSync", "fGain", &LipSync::fGain },
				{ "LipSync", "fAttack", &LipSync::fAttack },
				{ "LipSync", "fRelease", &LipSync::fRelease },
				{ "LipSync", "fMaxOpen", &LipSync::fMaxOpen },
				{ "LipSync", "bHoldEyes", &LipSync::bHoldEyes },
				{ "LipSync", "bShapeMouth", &LipSync::bShapeMouth },
				{ "LipSync", "fBrows", &LipSync::fBrows },
				{ "LipSync", "iTongueMode", &LipSync::iTongueMode },
				{ "LipSync", "fTongueMinOpen", &LipSync::fTongueMinOpen },
				{ "LipSync", "bYieldToDDF", &LipSync::bYieldToDDF },
				{ "Exclude", "bSkipUniqueVoice", &Exclude::bSkipUniqueVoice },
				{ "Exclude", "bSkipModVoice", &Exclude::bSkipModVoice },
				{ "Virginity", "bEnabled", &Virginity::bEnabled },
				{ "Virginity", "bOpeners", &Virginity::bOpeners },
				{ "Virginity", "bMaleVirginRate", &Virginity::bMaleVirginRate },
				{ "Virginity", "fMaleVirginRateMult", &Virginity::fMaleVirginRateMult },
				{ "Virginity", "iShyChance", &Virginity::iShyChance },
				{ "Virginity", "iTimidChance", &Virginity::iTimidChance },
				{ "Virginity", "iBalancedChance", &Virginity::iBalancedChance },
				{ "Virginity", "iNegativeStoicChance", &Virginity::iNegativeStoicChance },
				{ "Virginity", "iSpeedLimit", &Virginity::iSpeedLimit },
				{ "Virginity", "iExtraordinaryOrgasms", &Virginity::iExtraordinaryOrgasms },
				{ "Virginity", "iExtraordinaryChance", &Virginity::iExtraordinaryChance },
				{ "Virginity", "iExtraordinaryStep", &Virginity::iExtraordinaryStep },

				{ "Evolution", "bEnabled", &Evolution::bEnabled },
				{ "Evolution", "iStoicSessions", &Evolution::iStoicSessions },
				{ "Evolution", "iStoicOrgasms", &Evolution::iStoicOrgasms },
				{ "Evolution", "iShySessions", &Evolution::iShySessions },
				{ "Evolution", "iShyOrgasms", &Evolution::iShyOrgasms },
				{ "Evolution", "iTimidSessions", &Evolution::iTimidSessions },
				{ "Evolution", "iTimidOrgasms", &Evolution::iTimidOrgasms },
				{ "Evolution", "iVocalSessions", &Evolution::iVocalSessions },
				{ "Evolution", "iVocalOrgasms", &Evolution::iVocalOrgasms },
				{ "Evolution", "iCrazedSessions", &Evolution::iCrazedSessions },
				{ "Evolution", "iCrazedOrgasms", &Evolution::iCrazedOrgasms },
				{ "SceneLimits", "bEnabled", &SceneLimits::bEnabled },
				{ "SceneLimits", "bPlayer", &SceneLimits::bPlayer },
				{ "SceneLimits", "bTakeOverAuto", &SceneLimits::bTakeOverAuto },
				{ "SceneLimits", "bRedirect", &SceneLimits::bRedirect },
				{ "SceneLimits", "bNotify", &SceneLimits::bNotify },
				{ "SceneLimits", "fAutoInterval", &SceneLimits::fAutoInterval },

#if !OSIS_LITE
				{ "Voice", "bEnabled", &Voice::bEnabled },
				{ "Voice", "bVictimNoMoans", &Voice::bVictimNoMoans },
				{ "Voice", "bDirectorMuteMoans", &Voice::bDirectorMuteMoans },
				{ "Voice", "bDirectorOwnMoans", &Voice::bDirectorOwnMoans },
				{ "Voice", "bDirectorOwnClimax", &Voice::bDirectorOwnClimax },
				{ "Voice", "bUseOStimMoanSettings", &Voice::bUseOStimMoanSettings },
				{ "Voice", "fOwnMoanVolume", &Voice::fOwnMoanVolume },
				{ "Voice", "fOwnMoanIntervalMin", &Voice::fOwnMoanIntervalMin },
				{ "Voice", "fOwnMoanIntervalMax", &Voice::fOwnMoanIntervalMax },
				{ "Voice", "bOwnMoanPersonality", &Voice::bOwnMoanPersonality },
				{ "Voice", "iStageShiftStoic", &Voice::iStageShiftStoic },
				{ "Voice", "iStageShiftVocal", &Voice::iStageShiftVocal },
				{ "Voice", "iStageShiftShy", &Voice::iStageShiftShy },
				{ "Voice", "iStageShiftDominant", &Voice::iStageShiftDominant },
				{ "Voice", "iStageShiftTimid", &Voice::iStageShiftTimid },
				{ "Voice", "iStageShiftSubmissive", &Voice::iStageShiftSubmissive },
				{ "Voice", "iStageShiftWild", &Voice::iStageShiftWild },
				{ "Voice", "iStageShiftCrazed", &Voice::iStageShiftCrazed },
				{ "Voice", "iVictimVoice", &Voice::iVictimVoice },
				{ "Voice", "fInterval", &Voice::fInterval },
				{ "Voice", "bMuteDialogue", &Voice::bMuteDialogue },
				{ "Voice", "bCallForHelp", &Voice::bCallForHelp },
				{ "Voice", "iResponders", &Voice::iResponders },
				{ "Voice", "fResponderRange", &Voice::fResponderRange },
				{ "Voice", "bBreakScream", &Voice::bBreakScream },
				{ "Voice", "fShockSeconds", &Voice::fShockSeconds },
#endif

				{ "Arousal", "bEnabled", &Arousal::bEnabled },
				{ "Arousal", "bAffectPlayer", &Arousal::bAffectPlayer },
				{ "Arousal", "bAffectNPCs", &Arousal::bAffectNPCs },
				{ "Arousal", "bOutsideScenes", &Arousal::bOutsideScenes },
				{ "Arousal", "bFadeAfterScene", &Arousal::bFadeAfterScene },
				{ "Arousal", "bPauseOnOral", &Arousal::bPauseOnOral },
				{ "Arousal", "iSource", &Arousal::iSource },
				{ "Arousal", "bOStimExcitement", &Arousal::bOStimExcitement },
				{ "Arousal", "bSceneFactors", &Arousal::bSceneFactors },
				{ "Arousal", "bPersonality", &Arousal::bPersonality },
				{ "Arousal", "fClimaxHold", &Arousal::fClimaxHold },
				{ "Arousal", "iMaxNPCs", &Arousal::iMaxNPCs },
				{ "Arousal", "fIntensity", &Arousal::fIntensity },
				{ "Arousal", "fInterval", &Arousal::fInterval },
				{ "Arousal", "fRadius", &Arousal::fRadius },
				{ "Arousal", "fRiseHalfLife", &Arousal::fRiseHalfLife },
				{ "Arousal", "fFallHalfLife", &Arousal::fFallHalfLife },
				{ "Arousal", "bShapedResponse", &Arousal::bShapedResponse },
				{ "Arousal", "fResponseFloor", &Arousal::fResponseFloor },
				{ "Arousal", "fResponseCeiling", &Arousal::fResponseCeiling },
				{ "Arousal", "fPeakWindow", &Arousal::fPeakWindow },
				{ "Arousal", "fStoicRest", &Arousal::fStoicRest },
				{ "Arousal", "fStoicPeak", &Arousal::fStoicPeak },
				{ "Arousal", "bBlush", &Arousal::bBlush },
				{ "Arousal", "iOverlayFirstSlot", &Arousal::iOverlayFirstSlot },
				{ "Arousal", "iOverlaySlots", &Arousal::iOverlaySlots },
				};
				AddMoanRuleRows(v);
				return v;
				}();
				return rows;
		}

		void Sanitize()
		{
			Face::iMode = std::clamp(Face::iMode, 0, 2);
			Face::fGlobalStrength = std::clamp(Face::fGlobalStrength, 0.0f, 2.0f);
			Face::fDirectorGain = std::clamp(Face::fDirectorGain, 0.0f, 2.0f);
			Face::fOpenness = std::clamp(Face::fOpenness, 0.0f, 1.0f);
			Face::fClimaxSeconds = std::clamp(Face::fClimaxSeconds, 4.0f, 30.0f);
			Face::fRapidOrgasmSeconds = std::clamp(Face::fRapidOrgasmSeconds, 10.0f, 120.0f);
			Face::fBuildupShare = std::clamp(Face::fBuildupShare, 0.0f, 1.0f);
			Face::fBaseInterval = std::clamp(Face::fBaseInterval, 1.0f, 12.0f);
			Face::fIntervalJitter = std::clamp(Face::fIntervalJitter, 0.0f, 4.0f);
			Face::fTransition = std::clamp(Face::fTransition, 0.05f, 3.0f);
			Face::iProfile = std::clamp(Face::iProfile, 0, 2);
			Face::fStyle = std::clamp(Face::fStyle, 0.0f, 2.0f);
			Face::fEyeStrength = std::clamp(Face::fEyeStrength, 0.0f, 1.5f);
			Face::iPlayerPersonality = std::clamp(Face::iPlayerPersonality, -1, 8);
			Face::fNewPersonalityShare = std::clamp(Face::fNewPersonalityShare, 0.0f, 1.0f);
			Face::fWildExcitementMult = std::clamp(Face::fWildExcitementMult, 0.5f, 2.0f);
			General::fDebugSnapshotSeconds = std::clamp(General::fDebugSnapshotSeconds, 0.25f, 30.0f);
			Audio::fMoanMaster = std::clamp(Audio::fMoanMaster, 0.1f, 1.0f);
			Audio::fLineDuck = std::clamp(Audio::fLineDuck, 0.0f, 1.0f);
			Audio::fSpokenLineVolume = std::clamp(Audio::fSpokenLineVolume, 0.1f, 1.0f);
			Audio::fLevelStrength = std::clamp(Audio::fLevelStrength, 0.0f, 1.0f);
			Audio::fLevelMaxCut = std::clamp(Audio::fLevelMaxCut, 0.0f, 30.0f);
			Audio::fVolumeQuiet = std::clamp(Audio::fVolumeQuiet, 0.1f, 1.0f);
			Audio::fVolumeLoud = std::clamp(Audio::fVolumeLoud, 1.0f, 3.0f);
			Audio::fVolumeHigh = std::clamp(Audio::fVolumeHigh, Audio::fVolumeLoud, 4.0f);
			for (auto& personality : Audio::rules) {
				for (auto& rule : personality) {
					rule.kind = std::clamp(rule.kind, 0, 4);
					rule.level = std::clamp(rule.level, 0, 3);
				}
			}
			Face::fStoicExcitementMult = std::clamp(Face::fStoicExcitementMult, 0.1f, 1.0f);
			Face::fSubmissiveRoughMult = std::clamp(Face::fSubmissiveRoughMult, 0.5f, 2.0f);
			Face::fControlMaxHold = std::clamp(Face::fControlMaxHold, 20.0f, 600.0f);
			Face::fRepeatOrgasmGap = std::clamp(Face::fRepeatOrgasmGap, 0.0f, 600.0f);
			Face::fCrazedDriveMult = std::clamp(Face::fCrazedDriveMult, 1.0f, 4.0f);
			Face::fCrazedBlinkSeconds = std::clamp(Face::fCrazedBlinkSeconds, 0.0f, 60.0f);
			Face::fDominantExcitementMult = std::clamp(Face::fDominantExcitementMult, 0.5f, 2.0f);
			Face::fNCAutoInterval = std::clamp(Face::fNCAutoInterval, 5.0f, 120.0f);
			if (Face::fAnimeEnd > Face::fAnimeStart) Face::fAnimeEnd = Face::fAnimeStart;
			Body::iCurlAxis = std::clamp(Body::iCurlAxis, 0, 2);
			Body::fStrength = std::clamp(Body::fStrength, 0.0f, 1.0f);
			Body::fToeDegrees = std::clamp(Body::fToeDegrees, 0.0f, 90.0f);
			Body::fFingerDegrees = std::clamp(Body::fFingerDegrees, 0.0f, 120.0f);
			Body::fPerToe = std::clamp(Body::fPerToe, 0.0f, 3.0f);
			Body::fFootFlexScale = std::clamp(Body::fFootFlexScale, 0.0f, 1.0f);
			Body::fGenitalDegrees = std::clamp(Body::fGenitalDegrees, 0.0f, 120.0f);
			Body::iGenitalAxis = std::clamp(Body::iGenitalAxis, 0, 2);
			Body::fHeadTiltDegrees = std::clamp(Body::fHeadTiltDegrees, 0.0f, 30.0f);
			Skin::iFaceFirstSlot = std::clamp(Skin::iFaceFirstSlot, 0, 15);
			Arousal::iSource = std::clamp(Arousal::iSource, 0, 3);
			Arousal::fInterval = std::clamp(Arousal::fInterval, 0.25f, 30.0f);
			Arousal::fRiseHalfLife = std::max(0.5f, Arousal::fRiseHalfLife);
			Arousal::fFallHalfLife = std::max(0.5f, Arousal::fFallHalfLife);
			Arousal::fClimaxHold = std::clamp(Arousal::fClimaxHold, 0.0f, 60.0f);
			Arousal::fResponseFloor = std::clamp(Arousal::fResponseFloor, 0.0f, 1.0f);
			Arousal::fResponseCeiling = std::clamp(Arousal::fResponseCeiling, Arousal::fResponseFloor, 0.95f);
			Arousal::fPeakWindow = std::clamp(Arousal::fPeakWindow, 1.0f, 30.0f);
			Arousal::fStoicRest = std::clamp(Arousal::fStoicRest, 0.0f, 0.6f);
			Arousal::fStoicPeak = std::clamp(Arousal::fStoicPeak, Arousal::fStoicRest, 0.95f);
			Arousal::iOverlayFirstSlot = std::max(0, Arousal::iOverlayFirstSlot);
			Arousal::iOverlaySlots = std::clamp(Arousal::iOverlaySlots, 0, 32);
			LipSync::fAttack = std::clamp(LipSync::fAttack, 0.005f, 0.5f);
			LipSync::fBrows = std::clamp(LipSync::fBrows, 0.0f, 1.0f);
			for (int* v : { &Virginity::iShyChance, &Virginity::iTimidChance, &Virginity::iBalancedChance, &Virginity::iNegativeStoicChance, &Virginity::iExtraordinaryChance, &Virginity::iExtraordinaryStep }) *v = std::clamp(*v, 0, 100);
			Virginity::iSpeedLimit = std::clamp(Virginity::iSpeedLimit, 0, 10);
			Virginity::fMaleVirginRateMult = std::clamp(Virginity::fMaleVirginRateMult, 1.0f, 20.0f);
			Virginity::iExtraordinaryOrgasms = std::clamp(Virginity::iExtraordinaryOrgasms, 1, 50);
			if (Virginity::iShyChance + Virginity::iTimidChance > 100) Virginity::iTimidChance = 100 - Virginity::iShyChance;
			for (int* v : { &Evolution::iStoicSessions, &Evolution::iShySessions, &Evolution::iTimidSessions, &Evolution::iVocalSessions, &Evolution::iCrazedSessions }) *v = std::clamp(*v, 1, 200);
			for (int* v : { &Evolution::iStoicOrgasms, &Evolution::iShyOrgasms, &Evolution::iTimidOrgasms, &Evolution::iVocalOrgasms, &Evolution::iCrazedOrgasms }) *v = std::clamp(*v, 1, 100);
			SceneLimits::fAutoInterval = std::clamp(SceneLimits::fAutoInterval, 5.0f, 120.0f);
			LipSync::fRelease = std::clamp(LipSync::fRelease, 0.02f, 1.0f);
			LipSync::iTongueMode = std::clamp(LipSync::iTongueMode, 0, 2);
			LipSync::fTongueMinOpen = std::clamp(LipSync::fTongueMinOpen, 0.0f, 1.0f);
			Voice::iVictimVoice = std::clamp(Voice::iVictimVoice, 0, 2);
			Voice::iResponders = std::clamp(Voice::iResponders, 0, 2);
			Voice::fInterval = std::clamp(Voice::fInterval, 3.0f, 60.0f);
			Voice::fResponderRange = std::clamp(Voice::fResponderRange, 256.0f, 8192.0f);
			Voice::fShockSeconds = std::clamp(Voice::fShockSeconds, 0.0f, 10.0f);
			Voice::fOwnMoanVolume = std::clamp(Voice::fOwnMoanVolume, 0.0f, 1.0f);
			Voice::fOwnMoanIntervalMin = std::clamp(Voice::fOwnMoanIntervalMin, 0.1f, 20.0f);
			Voice::fOwnMoanIntervalMax = std::clamp(Voice::fOwnMoanIntervalMax, Voice::fOwnMoanIntervalMin, 30.0f);
			for (int* v : { &Voice::iStageShiftStoic, &Voice::iStageShiftVocal, &Voice::iStageShiftShy, &Voice::iStageShiftDominant, &Voice::iStageShiftTimid, &Voice::iStageShiftSubmissive, &Voice::iStageShiftWild, &Voice::iStageShiftCrazed }) {
				*v = std::clamp(*v, -3, 3);
			}
		}

		void ReadIni(const CSimpleIniA& ini)
		{
			for (const auto& b : Bindings()) {
				const char* raw = ini.GetValue(b.section, b.key, nullptr);
				if (!raw) continue;
				// Values may carry inline "; comment" tails; strip them before parsing.
				std::string v = raw;
				if (auto semi = v.find(';'); semi != std::string::npos) v.erase(semi);
				while (!v.empty() && std::isspace(static_cast<unsigned char>(v.back()))) v.pop_back();
				std::visit(
					[&](auto* p) {
						using T = std::remove_pointer_t<decltype(p)>;
						if constexpr (std::is_same_v<T, bool>) {
							*p = v == "1" || _stricmp(v.c_str(), "true") == 0;
						} else if constexpr (std::is_same_v<T, int>) {
							*p = std::atoi(v.c_str());
						} else if constexpr (std::is_same_v<T, float>) {
							*p = static_cast<float>(std::atof(v.c_str()));
						} else {
							*p = v;
						}
					},
					b.ref);
			}
		}
	}

	namespace Arousal
	{
		std::vector<Morph> DefaultMorphs()
		{
			// GT Softbody (CBBE) slider names. Excitement: nipple erection, areola
			// tightening, early labial/clitoral swelling. Plateau: areola puffing,
			// labia parting and protruding, slight breast volume increase.
			std::vector<Morph> rows{
				{ "NipBGone", 0.05f, 0.35f, 0.00f, true, 0.30f },
				{ "NippleShy_v2", 0.05f, 0.35f, 0.00f, true, 0.30f },
				{ "NipplePerkiness", 0.05f, 0.40f, 0.45f },
				{ "NippleTube_v2", 0.10f, 0.50f, 0.25f },
				{ "NippleThicc_v2", 0.15f, 0.60f, 0.30f },
				{ "NippleManga", 0.10f, 0.50f, 0.80f },
				{ "NippleSize", 0.15f, 0.60f, -0.10f },  // inverted slider: negative = larger
				{ "AreolaSize", 0.10f, 0.50f, -0.20f },
				{ "AreolaPull_v2", 0.10f, 0.50f, -0.15f },
				{ "NipplePuffy_v2", 0.55f, 0.90f, 0.60f },
				{ "Breasts", 0.40f, 1.00f, 0.06f },
				{ "LabiaNeat_v2", 0.10f, 0.50f, 0.00f, true, 0.30f },
				{ "Innieoutie", 0.10f, 0.50f, 0.00f, true, 0.30f },
				{ "Labiapuffyness", 0.10f, 0.60f, 0.15f },
				{ "ClitSwell_v2", 0.20f, 0.70f, 0.60f },
				{ "Clit", 0.20f, 0.70f, 0.60f },
				{ "LabiaMorePuffyness_v2", 0.25f, 0.80f, 0.40f },
				{ "Cutepuffyness", 0.30f, 0.90f, 0.40f },
				{ "LabiaBulgogi_v2", 0.45f, 0.95f, 0.35f },
				{ "Labiaprotrude2", 0.40f, 0.90f, 0.35f },
				{ "Labiaspread", 0.45f, 0.95f, 0.40f },
				{ "VaginaHole", 0.65f, 1.00f, 0.15f },
			};
			for (auto& m : rows) m.type = kStandardType;
			for (auto& m : UbeMorphs()) rows.push_back(std::move(m));
			return rows;
		}

		// UBE's own BodySlide sliders (UBE SE 2.0 Release Body). The same behaviour as the CBBE/3BA rows above: nipple and areola erection,
		// the clitoris, a little breast volume and, at the plateau, a puffier areola and a wider vulva. The values are a first estimate,
		// not tuned in the game; they only touch UBE actors.
		std::vector<Morph> UbeMorphs()
		{
			std::vector<Morph> rows{
				{ "NipplesPerkiness", 0.05f, 0.40f, 0.45f },
				{ "NippleLength", 0.10f, 0.55f, 0.30f },
				{ "NippleDiameter n|p", 0.15f, 0.60f, 0.20f },
				{ "AreolaeSizeBig", 0.10f, 0.50f, 0.20f },
				{ "AreolaErection", 0.55f, 0.90f, 0.55f },
				{ "BreastsBigger", 0.40f, 1.00f, 0.06f },
				{ "ClitorisErection", 0.20f, 0.70f, 0.60f },
				{ "Vagina_shape_wider", 0.45f, 0.95f, 0.25f },
			};
			for (auto& m : rows) m.type = kUBEType;
			return rows;
		}

		// Tuned so the flush reads about the same on every skin. Pale races need less alpha than
		// the tint already gives them; ashen, green and dark-brown skin need considerably more.
		std::vector<RaceBlush> DefaultRaceBlush()
		{
			return {
				{ "nord", 0.85f },
				{ "imperial", 0.85f },
				{ "breton", 0.85f },
				{ "highelf", 0.90f },
				{ "elder", 0.90f },
				{ "woodelf", 1.05f },
				{ "darkelf", 1.35f },
				{ "orc", 1.40f },
				{ "redguard", 1.60f },
			};
		}

		std::vector<Blush> DefaultBlushes()
		{
			// Sexual flush spreads from the upper chest outward. The textures' own
			// alpha is only ~20-33%, so these run near full opacity.
			std::vector<Blush> rows{
				{ "Blush_Chest_Upper", 0.25f, 0.70f, 1.00f },
				{ "Blush_Chest_Center", 0.30f, 0.75f, 1.00f },
				{ "Blush_Breast", 0.35f, 0.85f, 0.90f },
				{ "Blush_Coochie", 0.35f, 0.85f, 1.00f },
				{ "Blush_Thigh_Inside", 0.45f, 0.95f, 0.90f },
				{ "Blush_Shoulder", 0.55f, 1.00f, 0.80f },
			};
			for (auto& b : rows) b.type = kStandardType;
			for (auto& b : UbeBlushes()) rows.push_back(std::move(b));
			return rows;
		}

		// The same regions for UBE, from textures painted on UBE's UV map. Body Blushing has none: convert its textures with the UBE
		// texture conversion tool and put the results in this folder, so the CBBE/3BA textures are left as they are. A row whose texture
		// is not there is skipped, with one line in the log.
		std::vector<Blush> UbeBlushes()
		{
			std::vector<Blush> rows{
				{ "UBE Blush_Chest_Upper", 0.25f, 0.70f, 1.00f },
				{ "UBE Blush_Chest_Center", 0.30f, 0.75f, 1.00f },
				{ "UBE Blush_Breast", 0.35f, 0.85f, 0.90f },
				{ "UBE Blush_Coochie", 0.35f, 0.85f, 1.00f },
				{ "UBE Blush_Thigh_Inside", 0.45f, 0.95f, 0.90f },
				{ "UBE Blush_Shoulder", 0.55f, 1.00f, 0.80f },
			};
			for (auto& b : rows) {
				b.type = kUBEType;
				b.texture = "actors\\Character\\Overlays\\CheeseBlushOverlays_UBE\\" + b.name.substr(4) + ".dds";
			}
			return rows;
		}
	}

	namespace
	{
		bool SaveIni();  // below
	}

	void Load()
	{
		bool migratedStoic = false;
		bool migratedRevision = false;
		bool migratedVolumes = false;
		{
			std::scoped_lock l(lock);
			CSimpleIniA ini;
			ini.SetUnicode();
			if (ini.LoadFile(kIniPath) < 0) {
				logger::warn("Could not load {} - using defaults.", kIniPath);
			} else {
				ReadIni(ini);
				// Revision 1 (2.0 beta 3): the player is Balanced again. The rules used to pick a personality for the player, and one of the picks was a timid player
				// whose eyes were always shut. An INI from before the revision key existed has the player's choice (automatic or not) reset to Balanced once; the
				// Personality page still offers every personality, and Auto.
				if (!ini.GetValue("General", "iSettingsRevision")) {
					Face::iPlayerPersonality = 0;
					migratedRevision = true;
				}
				// Revision 2: the passive personalities (balanced, shy before the climax, timid, submissive) moan at the quiet volume, so vocal's loud one is heard as louder; the
				// loudest a moan can be is OStim's own, so the others have to come down. An INI below revision 2 has those three phases' volumes set once.
				if (ini.GetLongValue("General", "iSettingsRevision", 0) < 2) {
					for (const std::size_t p : { std::size_t(0), std::size_t(5), std::size_t(6) })
						for (auto& rule : Audio::rules[p]) rule.level = Audio::kLevelQuiet;
					for (std::size_t ph = 0; ph < 2; ++ph) Audio::rules[3][ph].level = Audio::kLevelQuiet;
					General::iSettingsRevision = 2;
					migratedVolumes = true;
				}
				// A stoic's rate was 0.70 until 2.0 beta 2, hotfix 2, and an INI written by those still says so: 0.70 was the default, not a choice.
				if (std::abs(Face::fStoicExcitementMult - 0.70f) < 0.0015f) {
					Face::fStoicExcitementMult = 0.20f;
					migratedStoic = true;
				}
			}
			Sanitize();
			I18n::SetLanguage(General::sLanguage);
		}
		if (migratedRevision) {
			General::bResetPlayerPin = true;
			logger::info("Face: this INI predates the settings revision: the player's personality is Balanced now (Face > Personality changes it)");
			if (!migratedStoic) SaveIni();
		}
		if (migratedVolumes) {
			logger::info("Audio: balanced, timid, submissive and (before the climax) shy moan at the quiet volume now, so that vocal's loud volume stands out");
			SaveIni();
		}
		if (migratedStoic) {
			logger::info("Face: fStoicExcitementMult was the old default 0.70; it is 0.20 now, so a stoic takes much more effort to bring to the edge.");
			SaveIni();
		}
		LoadTables();
		Debug::SetEnabled(General::bDebug);
	}

	namespace
	{
		// The comment above a section in a file the plugin writes itself. Every line starts with the
		// comment character, which is how SimpleIni takes a comment. The first section of a brand
		// new file also says what the file is.
		std::string SectionNote(const std::string& section, bool fileIsNew)
		{
			static const std::unordered_map<std::string, std::string> notes = {
				{ "General",
					"; Master switches. Everything here is also on the SKSE Menu Framework pages (default key F1).\n"
					"; bAnimationHooks is read at startup: leave it on unless another mod's hook on the same calls conflicts.\n"
					"; bDebug writes OSIS-Debug.log next to OSIS.log: everything OSIS does or decides, one line each, and a line per actor every fDebugSnapshotSeconds. The last session's file is kept as OSIS-Debug.previous.log." },
				{ "Audio",
					"; What each personality's moans are, by phase. iMoan<Personality><Phase>Kind: 0 as they come, 1 none, 2 the quiet third of the voice files, 3 the normal third, 4 the loud third (every voice file was measured\n"
					"; when it was decoded and all of them sorted into thirds by loudness). iMoan<Personality><Phase>Volume: 0 quiet, 1 normal, 2 loud, 3 high, times fMoanMaster, never above 1. Phases: Early is the first three stages,\n"
					"; Late the fourth stage, Climax the orgasm. A stage is the voice set's own where it has stages, else the scene's speed in quarters.\n"
					"; fMoanMaster is below 1 so that a louder volume has room above a normal one: with OStim's own moan volume at 1 and fMoanMaster 0.8, a normal moan plays at 0.8, a loud one (fVolumeLoud 1.3) at 1.\n"
					"; Which moans: with the Director takeover (Voice > bDirectorOwnMoans) OSIS plays only files of the class asked for (bSelectMoans: it tries again with another file) and plays no moans where the rule says none. OStim's own\n"
					"; moans cannot be chosen, so there they are muted where the rule says none and, with bLevelMoans, brought toward the typical loudness of the class (fLevelStrength 0 to 1 says how far, in dB; fLevelMaxCut is the most, in dB, a moan is turned down to get there: a loud voice set taken all the way to a quiet class's level is 15 dB under its own).\n"
					"; bMouthFollowsVolume: lip-sync opens the mouth less for a quiet volume and more for a loud one." },
				{ "Face", "; Face engine. iMode: 0 Assist, 1 Enhanced, 2 Director (OSED owns the face). fStyle: 0 realistic, 1 cinematic, 2 anime." },
				{ "Body", "; Toe curl / hand grip at climax. iCurlAxis: 0 X, 1 Y, 2 Z (bone-local)." },
				{ "Skin",
					"; Face overlays (\"Face [Ovl#]\"). Texture paths are relative to Data\textures; an empty blush path auto-uses Female Makeup Suite's cheek blush if installed."
#if !OSIS_LITE
					" Tears only appear in non-consensual scenes, on the victim."
#endif
				},
				{ "LipSync",
					"; Mouth follows the moan OStim plays (decoded from your voice-set .wav files at startup).\n"
					"; bShapeMouth: the mouth's shape follows the sound too (a hum closes the lips, an \"oh\" rounds them, a bright cry spreads them, breath parts them). fBrows 0..1: the brows follow the moan (up with a rising pitch, together with a loud one); 0 is off.\n"
					"; bYieldToDDF: while Dynamic Dialogue Framework is speaking a line on an actor, leave that actor's mouth to it (both drive the mouth); the moans between its lines are lip-synced as usual." },
				{ "Virginity",
					"; First times, for women OVirginity Reflowered says are virgins (it must be installed; its ovirginity_config.json lists decide some by name). A virgin's first consensual scene gives her shy (iShyChance percent) or timid (iTimidChance), the rest whatever the usual rules give; a religious one is always shy, one who worships Dibella is balanced, vocal or wild.\n"
					"; iBalancedChance: a scene with an orgasm that does not end her virginity may make her balanced. A bad first time (no orgasm before the penetration, a rough scene, or the speed past iSpeedLimit before she has an orgasm) makes her stoic with iNegativeStoicChance percent. An extraordinary one (iExtraordinaryOrgasms or more orgasms) makes her balanced, vocal or wild, iExtraordinaryChance percent each, moved by iExtraordinaryStep per orgasm above that number.\n"
					"; bOpeners: a virgin says one of five lines for her personality at the start of a consensual scene (\"Please be gentle, it's my first time\"), in her voice type. The clips are the OSIS Virgin Openers voice pack (Data/Sound/OSIS/Openers); without it nothing is said. The women of the Companions are left out.\n"
					"; bMaleVirginRate: a man OVirginity Reflowered says is a virgin (the player too; its ovirginity_config.json lists decide some by name, OVirginity rolls the rest the first time it is asked) builds excitement fMaleVirginRateMult times as fast as usual in a consensual scene. OVirginity's own scene handler ends only the virginity of the one a vaginal act is done to, so OSIS tells it when a man does one; his rate for that scene stands, and the next scene reads him as not a virgin.\n"
					"; Who is religious: the base game's temple and priest factions, and the names in Data/SKSE/Plugins/OSIS/npc_religion_user.txt (name|religious, name|dibella, or name|none to take one out)." },
				{ "Exclude",
					"; Actors OSIS leaves alone: nothing of OSIS's is done to them (no face, lip-sync, personality, moan rules, body or blush effects), so what another mod made for them is not shut out. The list is Data/SKSE/Plugins/OSIS/excluded_actors.txt (the menu, General > Actors OSIS leaves alone, keeps it; names or plugin|FormID lines). A change takes effect from the next scene.\n"
					"; bSkipUniqueVoice: every NPC whose voice type is a unique one of the base game (Delphine, Maven, Astrid, Brynjolf...) too. bSkipModVoice: every NPC whose voice type comes from another mod." },
				{ "Evolution",
					"; A personality OSIS settled on by itself grows with experience; one you set by hand, and the player's own, never does. A session is one scene; each rule is a number of sessions with at least that many orgasms by the actor in each (the counts are kept in the save).\n"
					"; Stoic to balanced, shy to timid, timid to balanced, vocal to wild. iCrazedSessions / iCrazedOrgasms: sessions of that many orgasms with the same partner make the actor crazed about that one partner, in every scene they are in together, and nobody else; their own personality is untouched." },
				{ "SceneLimits",
					"; Until an actor's own first orgasm in a scene, a passive personality (shy, timid, submissive) plays only scenes that do not put it on top or in charge (no cowgirl, riding, face-sitting...), and an aggressive one (dominant, crazed) only scenes that do. Scenes that give neither a role (foreplay, kissing, oral, a handjob) are always allowed. Consensual scenes only.\n"
					"; Who is on top comes from OStim's scene data: actor tags, scene tags (cowgirl, missionary, doggy...), postures and the actions. Where it is wrong, put your own lines in Data/SKSE/Plugins/OSIS/scene_roles_user.txt (scene|id|roles or tag|tag|roles; roles: a (active), p (passive) or n (neutral), one per actor, comma separated).\n"
					"; bPlayer: the player's own personality limits their scene menu too. bTakeOverAuto (off by default): replace OStim's auto mode, on a thread with a limit, with one that picks among scenes that fit, one every fAutoInterval seconds; OStim's own pacing (speed, ending at the climax) is lost, so scenes may drag on. Off: OStim's auto mode runs and a scene that does not fit is redirected. bRedirect: a scene that does not fit is navigated away from. bNotify: say so on screen when the player's scene is redirected." },
#if !OSIS_LITE
				{ "Voice",
					"; The victim of a non-consensual scene: OStim moans muted, a cry for help that guards/allies answer, personality lines, a scream at the breaking climax, then hard breathing. Vanilla Skyrim.esm lines only.\n"
					"; iVictimVoice: 0 silent, 1 breathing only, 2 full. iResponders: 0 nobody, 1 guards, 2 guards and allies.\n"
					"; bDirectorMuteMoans: with Face > iMode = 2 (Director), mute OStim's voice-set sounds (moans, climax, reactions) on every actor whose face OSIS paints. Off by default.\n"
					"; bDirectorOwnMoans: with the Director, OSIS plays the moans itself from OStim's voice sets (the entry the scene's speed picks, the muffled list when an action says so) and mutes only OStim's plain moans: climax sounds and reactions such as a spank are still OStim's. Intervals in seconds, counted from the end of a moan. Off by default.\n"
					"; bDirectorOwnClimax: with bDirectorOwnMoans, OSIS also plays the climax sound at each orgasm (the voice set's climax list, muffled while an action says so) and mutes OStim's. A set whose climax has dialogue is left to OStim.\n"
					"; bUseOStimMoanSettings: the time between moans and their volume are OStim's own (its MCM: Moan interval min / max and Moan volume, read from OStim.esp), the same for every actor. Off, or if they cannot be read: fOwnMoanVolume, fOwnMoanIntervalMin and fOwnMoanIntervalMax. A vocal actor ignores the interval and moans back to back." },
#endif
				{ "Arousal",
					"; Softbody Arousal. iSource: 0 auto (OSL first), 1 OSL Aroused, 2 SLO Aroused NG, 3 OStim excitement only.\n"
					"; Body blush uses \"Body [Ovl#]\" slots iOverlayFirstSlot .. +iOverlaySlots-1; set skee64.ini [Overlays/Body] iNumOverlays to at least 12." },
			};
			std::string note;
			if (fileIsNew && section == "General") {
				note = "; OStim Standalone Immersive Sex - edit in game via SKSE Menu Framework (OSIS section).\n"
				       "; The plugin creates this file, adds any setting a newer version introduces, and rewrites it when you press Save,\n"
				       "; so updating the mod never replaces your settings.\n";
			}
			if (const auto it = notes.find(section); it != notes.end()) note += it->second;
			return note;
		}


		std::string ValueText(const Ref& a_ref)
		{
			return std::visit(
				[](auto* p) -> std::string {
					using T = std::remove_pointer_t<decltype(p)>;
					if constexpr (std::is_same_v<T, bool>) return *p ? "true" : "false";
					else if constexpr (std::is_same_v<T, float>) return std::format("{:.3f}", *p);
					else if constexpr (std::is_same_v<T, std::string>) return *p;
					else return std::to_string(*p);
				},
				a_ref);
		}

		// What the trace last said each setting was, so a change made in the menu is one line: "Face.fWildExcitementMult: 1.500 -> 1.300".
		std::map<std::string, std::string> g_traced;

		void LogChanges()
		{
			if (!Debug::On()) return;
			std::scoped_lock l(lock);
			for (const auto& b : Bindings()) {
				const std::string key = std::string(b.section) + "." + b.key;
				auto value = ValueText(b.ref);
				auto it = g_traced.find(key);
				if (it == g_traced.end()) {
					g_traced.emplace(key, std::move(value));
				} else if (it->second != value) {
					Debug::Log(Debug::Cat::Settings, "{}: {} -> {}", key, it->second, value);
					it->second = std::move(value);
				}
			}
		}

		bool SaveIni()
		{
			CSimpleIniA ini;
			ini.SetUnicode();
			const bool existed = ini.LoadFile(kIniPath) >= 0;  // keeps the comments, and any key we do not know
			{
				std::scoped_lock l(lock);
				Sanitize();
				for (const auto& b : Bindings()) {
					// A section new to this file gets its comment. One that is already there keeps whatever
					// it has, the user's own edits included.
					if (!ini.GetSection(b.section)) {
						const auto note = SectionNote(b.section, !existed);
						ini.SetValue(b.section, nullptr, nullptr, note.empty() ? nullptr : note.c_str());
					}
					std::visit(
						[&](auto* p) {
							using T = std::remove_pointer_t<decltype(p)>;
							if constexpr (std::is_same_v<T, bool>) {
								ini.SetBoolValue(b.section, b.key, *p);
							} else if constexpr (std::is_same_v<T, int>) {
								ini.SetLongValue(b.section, b.key, *p);
							} else if constexpr (std::is_same_v<T, float>) {
								ini.SetValue(b.section, b.key, std::format("{:.3f}", *p).c_str());
							} else {
								ini.SetValue(b.section, b.key, p->c_str());
							}
						},
						b.ref);
				}
			}
			std::error_code ec;
			std::filesystem::create_directories(std::filesystem::path(kIniPath).parent_path(), ec);
			if (ini.SaveFile(kIniPath) < 0) {
				logger::error("Failed to write {}", kIniPath);
				return false;
			}
			// MO2's virtual filesystem can shadow writes: the profile API reports success while
			// the file on disk never changes, and the settings silently revert on restart. Verify
			// the write with plain file I/O and fail loudly if it did not land.
			{
				std::ifstream check(kIniPath, std::ios::binary);
				const std::string written((std::istreambuf_iterator<char>(check)), std::istreambuf_iterator<char>());
				if (written.find("[General]") == std::string::npos) {
					logger::error("The write to {} could not be verified by reading it back ({} bytes on disk) - under MO2 the write may be going to a shadow copy, and the settings will not survive a restart.", kIniPath, written.size());
					return false;
				}
			}
			LogChanges();
			return true;
		}
	}

	std::vector<std::pair<std::string, std::string>> DumpAll()
	{
		std::scoped_lock l(lock);
		std::vector<std::pair<std::string, std::string>> out;
		for (const auto& b : Bindings()) {
			out.emplace_back(std::string(b.section) + "." + b.key, ValueText(b.ref));
			g_traced[out.back().first] = out.back().second;
		}
		return out;
	}

	bool Save()
	{
		return SaveIni() && SaveTables();
	}

	// The release ships neither OSIS.ini nor morphs.json: installing a mod folder over an old one
	// replaces both, and with them whatever the user had chosen. The plugin makes them itself. A
	// missing INI is written with the defaults; one from an older version has the settings this
	// version introduced added to it, its values and comments left alone. The tables are only
	// written when absent, since an existing one is the user's to edit.
	void EnsureFiles()
	{
		CSimpleIniA ini;
		ini.SetUnicode();
		const bool existed = ini.LoadFile(kIniPath) >= 0;
		std::size_t missing = 0;
		for (const auto& b : Bindings()) {
			if (!ini.GetValue(b.section, b.key)) ++missing;
		}
		if (missing && SaveIni()) {
			if (existed) logger::info("{}: added {} setting(s) introduced by this version.", kIniPath, missing);
			else logger::info("{}: created with the default settings.", kIniPath);
		}
		std::error_code ec;
		if (!std::filesystem::exists(kTablePath, ec) && SaveTables()) {
			logger::info("{}: created with the default morph and blush tables.", kTablePath);
		}
	}

	void LoadTables()
	{
		using namespace Arousal;
		std::vector<Morph> loaded;
		std::vector<Blush> loadedBlush;
		std::vector<RaceBlush> loadedRace;
		bool haveBlush = false;
		bool haveRace = false;
		try {
			std::ifstream f(kTablePath);
			if (f) {
				const auto doc = json::parse(f);
				if (doc.contains("blush")) {
					haveBlush = true;
					for (const auto& j : doc.at("blush")) {
						Blush b;
						b.name = j.at("name").get<std::string>();
						b.start = j.value("start", 0.0f);
						b.full = j.value("full", 1.0f);
						b.texture = j.value("texture", std::string{});
						b.sex = std::clamp(j.value("sex", static_cast<int>(kFemaleBody)), 0, 2);
						// No type written: a stock row (its texture is Body Blushing's, on the CBBE UV) is Standard; a row with a texture of its own is Any.
						b.type = std::clamp(j.value("type", b.texture.empty() ? static_cast<int>(kStandardType) : static_cast<int>(kAnyType)), 0, 2);
						b.tint = j.value("tint", -1);
						b.max = std::clamp(j.value("max", 1.0f), 0.0f, 1.0f);
						b.enabled = j.value("enabled", true);
						if (b.full <= b.start) b.full = b.start + 0.01f;
						loadedBlush.push_back(std::move(b));
					}
				}
				if (doc.contains("raceBlush")) {
					haveRace = true;
					for (const auto& j : doc.at("raceBlush")) {
						RaceBlush r;
						r.race = j.at("race").get<std::string>();
						std::ranges::transform(r.race, r.race.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
						r.mult = std::clamp(j.value("mult", 1.0f), 0.0f, 3.0f);
						if (!r.race.empty()) loadedRace.push_back(std::move(r));
					}
				}
				for (const auto& j : doc.at("morphs")) {
					Morph m;
					m.name = j.at("name").get<std::string>();
					m.start = j.value("start", 0.0f);
					m.full = j.value("full", 1.0f);
					m.max = j.value("max", 0.0f);
					m.enabled = j.value("enabled", true);
					m.sex = std::clamp(j.value("sex", static_cast<int>(kFemaleBody)), 0, 2);
					m.type = std::clamp(j.value("type", static_cast<int>(kAnyType)), 0, 2);
					m.rest = j.value("rest", 0.0f);
					if (m.full <= m.start) m.full = m.start + 0.01f;
					loaded.push_back(std::move(m));
				}
			}
		} catch (const std::exception& e) {
			logger::error("{}: {} - using built-in morph table.", kTablePath, e.what());
			loaded.clear();
			loadedBlush.clear();
			loadedRace.clear();
			haveBlush = false;
			haveRace = false;
		}
		if (loaded.empty()) loaded = DefaultMorphs();
		if (!haveBlush) loadedBlush = DefaultBlushes();
		if (!haveRace) loadedRace = DefaultRaceBlush();

		std::scoped_lock l(lock);
		morphs = std::move(loaded);
		blushes = std::move(loadedBlush);
		raceBlush = std::move(loadedRace);
		logger::info("{} softbody morphs, {} body-blush regions, {} per-race blush multiplier(s) configured.",
			morphs.size(), blushes.size(), raceBlush.size());
	}

	bool SaveTables()
	{
		json arr = json::array();
		json blushArr = json::array();
		json raceArr = json::array();
		{
			std::scoped_lock l(lock);
			for (const auto& m : Arousal::morphs) {
				arr.push_back({ { "name", m.name }, { "sex", m.sex }, { "type", m.type }, { "start", m.start }, { "full", m.full }, { "max", m.max }, { "rest", m.rest },
					{ "enabled", m.enabled } });
			}
			for (const auto& b : Arousal::blushes) {
				blushArr.push_back({ { "name", b.name }, { "texture", b.texture }, { "sex", b.sex }, { "type", b.type }, { "tint", b.tint }, { "start", b.start },
					{ "full", b.full }, { "max", b.max }, { "enabled", b.enabled } });
			}
			for (const auto& r : Arousal::raceBlush) {
				raceArr.push_back({ { "race", r.race }, { "mult", r.mult } });
			}
		}
		std::error_code ec;
		std::filesystem::create_directories(std::filesystem::path(kTablePath).parent_path(), ec);
		std::ofstream f(kTablePath);
		if (!f) {
			logger::error("Failed to write {}", kTablePath);
			return false;
		}
		f << json{ { "morphs", arr }, { "blush", blushArr }, { "raceBlush", raceArr } }.dump(4);
		return true;
	}

	void RestoreDefaults()
	{
		std::scoped_lock l(lock);
		General::bEnabled = true;
		General::bIncludeNPCs = true;
		General::bNPCOnlyScenes = true;
		General::fNPCSceneRadius = 4000.0f;
		General::bPulseBus = true;
		General::bDebug = false;
		Exclude::bSkipUniqueVoice = false;
		Exclude::bSkipModVoice = false;
		ApplyPreset(0);
	}

	// Ported from OSExpressionFaces.ApplyPreset. Presets only touch the face engine.
	void ApplyPreset(int p)
	{
		std::scoped_lock l(lock);
		using namespace Face;
		const bool full = p != 4;
		fIntervalJitter = 1.0f;
		bDeviceAware = full;
		bPositionalDomSub = full;
		bRichEmotions = full;
		bMouthVariety = full;
		bExposureAware = full;
		bYieldOralMouth = true;
		bYieldMouthToPPA = true;
		bDialogueMouthYield = true;
		bBodyDemo = false;
		bExcitementGradient = true;
		bSpeedSync = true;
		bRoleMetadata = true;
		bAggressorGrammar = true;
		bSpellNonConsent = true;
		bNCSceneLock = true;
		bPhraseGrammar = full;
		bConsentGuardrails = true;
		bHardExclusionGate = true;
		bNoDistressOverwhelm = true;
		bBrokenAfterClimax = true;
		bConsentExcitement = true;
		bHeadflow = full;
		bGroupConductor = full;
		bScenarioCycler = full;
		bOverwhelmFace = full;
		bNormalState = true;
		fNormalIntensity = 0.35f;
		fNormalGazeFrequency = 0.55f;
		bNormalPreWarm = true;
		bNormalGlancePlayer = true;
		bWatcher = false;
		bAhegaoModYield = false;
		bAhegaoAutoYield = true;
		bResetGuard = true;
		fStyle = 0.0f;
		fEyeStrength = 0.45f;
		iMode = kDirector;
		fDirectorGain = 1.0f;
		fOpenness = 0.5f;
		bDirectorLibrary = true;
		fClimaxSeconds = 14.0f;
		fRapidOrgasmSeconds = 40.0f;
		bClimaxPool = true;
		bBuildupFaces = true;
		fBuildupShare = 0.7f;
		bTakeOverFace = false;
		bAnimeTongue = false;
		bAnimeTongueFull = false;
		bTongueLife = false;
		bSPIDPersonality = true;
		bRolePersonality = true;
		bOBlushSync = true;
		fNewPersonalityShare = 0.20f;
		bPersonalityExcitement = true;
		fWildExcitementMult = 1.30f;
		fStoicExcitementMult = 0.20f;
		fSubmissiveRoughMult = 1.35f;
		bPersonalityControl = true;
		fControlMaxHold = 150.0f;
		fRepeatOrgasmGap = 45.0f;
		fCrazedDriveMult = 2.5f;
		fCrazedBlinkSeconds = 14.0f;
		fDominantExcitementMult = 1.25f;
		fAnimeStart = 85.0f;
		fAnimeEnd = 70.0f;

		bRoleAware = full;
		bActTypeAware = full;
		bPaceBoost = full;
		bCinematic = full;
		bBreathing = false;
		bNaturalDetail = p != 3 && p != 4;
		bGaze = p != 3 && p != 4;
		bClimaxChoreo = full;

		switch (p) {
		case 1:  // Subtle
			fGlobalStrength = 0.65f;
			fBaseInterval = 3.5f;
			fTransition = 0.60f;
			iProfile = 0;
			fEyeStrength = 0.35f;
			break;
		case 2:  // Cinematic
			fGlobalStrength = 1.00f;
			fBaseInterval = 2.5f;
			fTransition = 0.45f;
			iProfile = 2;
			fStyle = 1.0f;
			fEyeStrength = 0.50f;
			break;
		case 3:  // Performance
			fGlobalStrength = 0.85f;
			fBaseInterval = 4.5f;
			fTransition = 0.60f;
			iProfile = 1;
			fEyeStrength = 0.40f;
			break;
		case 4:  // Minimal
			fGlobalStrength = 0.80f;
			fBaseInterval = 3.0f;
			fTransition = 0.50f;
			iProfile = 1;
			fEyeStrength = 0.35f;
			break;
		default:  // Recommended
			fGlobalStrength = 0.85f;
			fBaseInterval = 3.0f;
			fTransition = 0.50f;
			iProfile = 1;
			break;
		}
	}
}
