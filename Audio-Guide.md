# Gears of War Reloaded audio preview

For Windows x64 single-player campaign, Steam 1.0.381.6947 or Xbox / Game Pass 1.0.260.0. Use Dolby Atmos for home theater on the default output. This preview has passed isolated audio tests and still needs in-game listening tests. The game and Dolby software are separate downloads.

## Quick start

1. Close the game. Extract the entire audio ZIP to a writable folder. Keep the private runtime beside the launcher. No system Python installation is necessary.
2. Run **Setup.cmd** and press **C** for a diagnostic check. Choose **I** for an optional per-user installation or use the extracted folder directly.
3. Start **Gears Reloaded + Atmos.exe** from your chosen folder. Keep the launcher running until game exit. Start the game normally to play without the mod.
4. Close the game before changing **SpatialAudio.ini** beside the DLL. Restart after edits.

Setup installs into a separate folder and leaves the game files alone. On update it preserves your INI and launcher preferences, and saves the previous folder. Use **R** from the extracted setup to roll back. The current folder is kept under a retired name. On first-install rollback there is no previous version to restore. Portable mode needs no rollback.

## Listening controls

- HeightGain adjusts the four upper speaker channels together. FrontHeightGain and RearHeightGain multiply the corresponding pair. Each control accepts 0 to 2. Leave at 1 for the native level.
- HeightAmbience sends high-passed side and rear audio to the top speakers when the native height mix is quiet. Start at 0.10. This is synthesized ambience and can carry music. Zero disables it.
- CenterFill moves shared, same-polarity front content toward an inactive center. Try 0.18. Zero disables it. Neither control uses the LFE channel.
- PeakLimiter defaults to 1. LimiterCeiling defaults to 0.98 (range 0.25 to 1). The limiter uses linked gain with a 100 ms release. Hard clipping protection remains when disabled.

## Reloaded

On first launch, confirm the detected Steam game or choose the Xbox install. Use Configure Game.cmd to change it. Leave ReShade unchecked for audio only. No ReShade binaries or graphics addons ship with this preview. Use only for offline campaign.

- DynamicObjects=1 requests up to MaxDynamicObjects (0 to 32). The first 32 eligible mono voices can use discrete lanes. The renderer favors audible, nearby and elevated sources and retains assignments through short gaps. Other voices continue through the speaker mix. The native reverb sends are retained.
- Height controls affect the speaker mix. Windows positions dynamic objects separately. Set DynamicObjects=0 for speaker-only comparisons. PositionSmoothingMs=0 disables direction smoothing. Default 25 ms.
- PlayerRadius uses listener distance in game units, not a player identifier. Zero disables forced front placement. An excessive radius can pull nearby enemies forward. Tune only after checking nearby footsteps.
- SpatialCheck.exe --objects checks the default output with a near-silent 32-voice signal. Logs include object_capacity, active_objects, peak_objects and object_fallback_frames. Falling back is expected on devices with fewer than 32 objects.

Compare a moving source during fast turns with objects on and off, then check close player sounds, rear enemies, reverb tails, dialogue, and the transition into a cutscene.
