# Atmos mix research and the Reloaded 0.6 changes

Researched November 2, 2026. This report distinguishes developer statements from this mod's design choices. No reference game's audio assets or proprietary implementation were copied.

## What the developers describe

**Call of Duty: Modern Warfare (2019).** In Dolby's interview, Infinity Ward describes adapting its existing engine's object spread and specialized panning to Microsoft's Spatial Audio API, including a 7.1.4.4 render layout. Camera-relative elevation is used for upstairs footsteps, aircraft and other offscreen action. They emphasize maintaining the creative mix on different playback systems. The interview does not publish panning coefficients, source-selection rules, gain curves or an exact home-theater object allocation. It supports height-aware, width-aware panning as a principle, not a numerical preset we can reproduce. [Infinity Ward audio-team Q&A, hosted by Dolby](https://professional.dolby.com/en-in/gaming/blog/call-of-duty-modern-warfare/).

**Gears 5.** Sound designer Josh Osiris and music/cinematics lead Crispin Hands describe incorporating Atmos from the beginning, using deliberately designed vertical moments such as the helicopter descent and waterfall. Osiris also discusses multiband sidechain processing and speech balancing to keep important material audible during dense action. These techniques depend on access to game categories, authored content and mix controls. They are not achieved by simply boosting four height speakers. The interview provides design intent, not a transferable set of runtime mix parameters. [Interview with the Gears audio designers, hosted by Yamaha](https://hub.yamaha.com/audio/gaming/gaming-in-dolby-atmos-an-interview-with-josh-osiris/).

**Gears of War: E-Day.** Xbox's product listing includes Dolby Atmos. The Coalition's published GDC session description covers dense procedural ambience and voxel-based material-response systems, with environmental details managed within performance and streaming limits. The listed event is March 2027 and the recording is marked TBD; this report uses the public abstract, not an unavailable presentation. Neither source discloses exact Atmos panning, object budgets, gain curves or a preset suitable for Reloaded. Recreating that ambience density would require new scene emitters/content and engine systems. [Xbox product listing](https://www.xbox.com/en-US/games/store/gears-of-war-e-day-pre-order/9pltg5dj32xq), [The Coalition's GDC session abstract](https://schedule.gdconf.com/session/gears-of-war-e-day-building-immersive-worlds-through-ambience-and-interactive-audio/921591).

## Which parts fit this injector

Microsoft documents both 7.1.4 bed panning and dynamic-object delivery as legitimate spatial-audio integration paths. It leaves distance attenuation, Doppler, occlusion and reverberation to the game engine. The existing Reloaded bridge uses a 7.1.4 bed alongside the native path. Retaining that design avoids a new per-source object-priority and voice-lifetime system in this release. This does not claim that every reference game uses the same delivery path. [Microsoft Spatial Sound integration guidance](https://learn.microsoft.com/en-us/windows/win32/coreaudio/spatial-sound).

Dolby's guidance advises accounting for listener orientation, recognizing that bass localizes poorly, and avoiding indiscriminate duplication of ambience into height channels. The new profile transfers source energy into height according to verified elevation. It leaves LFE unchanged and preserves native horizontal material for sources at or below ear level. The game already supplies listener-relative direction at the inspected call site, so this update adds no speculative world-up or camera-pitch correction. [Dolby spatial-sound best practices](https://professional.dolby.com/en-in/gaming/tutorial/best-practices-for-using-spatial-sound/).

Microsoft's X3DAudio documentation explains how inner radius and inner-radius angle spread sources across speakers near or above the listener. Reloaded's final output matrix contains the result of its panner and subsequent creative weighting. Using that matrix for ceiling width is a practical way to retain more of the original presentation without guessing asset categories or physical emitter sizes. This is an engineering inference applied in this mod. [X3DAUDIO_EMITTER and source spreading](https://learn.microsoft.com/en-us/windows/win32/api/x3daudio/ns-x3daudio-x3daudio_emitter).

## What version 0.6 implements

The **Immersive** profile projects native full-range channel powers into four ceiling channels. Front/rear corners map to their corresponding ceiling corners; center splits between front heights; each side splits between its front/rear height pair. This retains a broader image when the game supplies one, and a narrow corner image when the native matrix contains one.

Elevation uses a custom smoothstep/equal-power transition from 5 to 55 degrees. Above 55 degrees, ceiling power gradually centers toward the zenith, where azimuth becomes undefined. The floor and ceiling squared-coefficient energies sum to the original full-range energy. LFE is untouched. Constant electrical channel energy does not imply equal perceived loudness on every physical system.

These angle thresholds and the projection are **our tuning**, not documented settings from Gears 5, E-Day or Modern Warfare. The previous **Directional** profile remains selectable. A listening comparison is needed to determine which presentation works better in the user's room.

The routing safety fixes from 0.5 remain in place. Existing sends/reverb, supported filters, voice stop/flush behavior and native restoration are preserved. Dialogue-aware ducking is not implemented: the verified interface does not reliably identify speech categories, and applying gain changes based on a guess could harm intelligibility. Geometry-aware reflections, E-Day-style environmental emitters, new sound assets, below-listener authored channels and individually prioritized dynamic Atmos objects are outside this release.

## Validation and listening

Automated checks cover real X3DAudio matrices across direction, elevation and spreading settings, power/LFE conservation, corner/center/side mapping, transition continuity and preservation of the earlier panner. Isolated muted-engine tests cover actual XAudio2 capture and restoration. Launcher tests verify saved profile migration and independent audio/ReShade preferences. Build and live results are in **TEST-RESULTS-0.6.json**.

For a listening check, compare a repeatable scene with an elevated source at the same volume. Listen for front/rear movement, source width, upstairs/overhead placement and complete dialogue. Passing the engineering checks establishes the intended signal routing; it does not establish a perceptual match to another game's studio-authored Atmos mix.
