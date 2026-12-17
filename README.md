# Predictive Input Buffer — PRO 40/20 (Android)

Android-focused source port for Geometry Dash 2.2091 / Geode 6. The PRO stage uses a maximum search delay of 40 ticks for ordinary modes and 20 ticks for Wave. These are search limits, not guaranteed delays: the predictor still requires a safe candidate and must finish within its configured CPU budget.

## What changed in 1.6.0

- Added a strict Thinking Space profile gate using the supplied level name, encoded level-string length, and FNV-1a fingerprint; the advanced Wave features activate only in the six Wave sections found in that level file.
- Added a configurable 0–40 ms late-window compensation (20 ms default). It estimates lateness against the learned cadence and reduces only future queued delay; it cannot rewind physics or revive a player who has already died.
- Added a Wave spam stabilizer that preserves rapid alternating touch edges in the ordered queue rather than dropping into raw-input bypass. It is restricted to the matched level's Wave sections.
- Added per-section rolling timing samples for press-hold and release-gap durations. The median estimate is used as a speculative opposite-edge probe on the first delayed Wave candidate (to bound mobile CPU cost); it does not synthesize live presses/releases.
- Added menu toggles for all three features and a late-window adjustment control.

## What changed in 1.5.2

- Replaced the single pending-input slot with an ordered press/release queue. Rapid touch edges are retained rather than collapsed into one boolean flag. Opposite edges are separated by at least one physics update.
- The ghost simulation now starts from the actually applied button state (`prevDown`) rather than assuming every candidate begins from the opposite state.
- Queue state is cleared on stage changes, player death, and runtime resets.
- Removed the unused `geode.node-ids` dependency.
- Added an Android64 CI build workflow.

## Build for Android ARM64

Install the Geode CLI, Android NDK, and Geode Android binaries, then run from this project directory:

```bash
geode sdk install-binaries -p android64
geode build -p android64
```

The output `.geode` package is produced in the `build-android64` directory. Copy it to the Geode mods folder on the device:

```text
/storage/emulated/0/Android/media/com.geode.launcher/game/geode/mods/
```

The project targets the ARM64 Android build (`arm64-v8a`) and GD 2.2091.

## Important validation status

This is a source archive, not an installable `.geode` package. It has not been compiled against the user's exact Geode SDK/NDK or run in-game. The uploaded Geode documentation archive was used to align the build instructions with Geode's documented Android64 workflow. A successful build and on-device tests are still required before treating the port as runtime-verified.

## Known gaps versus Afterflow

This is not feature-identical to Afterflow. In particular, the full orb-intent evaluator, complete object-state isolation, multi-mode smart evaluators, and the original mobile input interception path are not fully ported. The current queue is still a minimal ordered-edge implementation; it does not reproduce Afterflow's full mobile interception, orb-intent, and input-ownership model. The new cadence probe is predictive only and cannot guarantee a save if the touch arrives after the collision has already killed the player.
