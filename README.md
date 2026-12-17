# Predictive Input Buffer (Android)

Predictive Input Buffer is a Geometry Dash mod focused on predictive input buffering, timing assistance, and smoother gameplay on Android. Its features are designed for general gameplay rather than being tied to one specific level.

This repository contains the mod source code; it is not an installable `.geode` package.

## Compatibility

- **Geometry Dash:** 2.2091
- **Geode:** 6.x (mod metadata targets Geode 6.0.0)
- **Android architecture:** ARM64 (`android64` / `arm64-v8a`)

Use a Geometry Dash build and Geode installation that match these targets.

## Version 1.3

This source package is intended to be published as **v1.3**. The version metadata in `mod.json` and `CMakeLists.txt` is set to **1.3.0**.

### v1.3 — Development changelog

- **Configurable late-window compensation:** provides an adjustable 0–40 ms window, defaulting to 20 ms, to reduce additional future input delay when the prediction system identifies a recoverable timing opportunity. It cannot retroactively apply an input or undo a death.
- **Input spam stabilization:** preserves rapid press and release events in an ordered input queue to reduce lost or incorrectly merged input edges.
- **Input cadence estimation:** uses recent press-hold and release-gap timing to inform speculative input simulation.
- **Configuration UI:** provides controls for enabling the assistance features and adjusting the late-window value.

These are source-level changes. They must be built and tested in Geometry Dash on the target Android device before their runtime behavior can be considered verified.

## Previous published releases

The repository release history shown in the supplied GitHub screenshot lists:

- **v1.2** — release entry with the v1.2.2 changelog below.
- **v1.1** — previous release.
- **v1.0** — initial listed release.

The screenshot shows **v1.2.2** as the latest published release at the time it was captured.

### v1.2.2 — Changelog

#### Compatibility and gameplay
- **Geometry Dash 2.2091 support:** updated for Geometry Dash 2.2091 and the matching Geode SDK target.
- **Ship prediction refinements:** fine-tuned one-tick predictive delay handling in 1/1 stages to reduce unwanted adjustments during straight-fly sections and rapid micro-taps.
- **Improved ship surface and slope handling:** improved collision evaluation against ceilings, floors, and slopes when simulating curved ship trajectories.
- **Cleaner portal transitions:** preserves buffer state more reliably when entering or exiting ship and gravity portals without stale input behavior.

#### Performance and optimization
- **Lower CPU overhead per click:** reduces redundant state allocations and copies while evaluating candidate delays.
- **Faster early exit:** stops simulation checks earlier when the immediate input already survives the full prediction horizon.
- **Reduced idle touch overhead:** minimizes per-frame touch/button work while the floating indicator is hidden or between inputs.

#### Technical notes
- The Geode loader and mod build must match Geometry Dash **2.2091** (`2.2091` in `mod.json`).
- On lower-end Android devices, stages such as **2/2** or **4/4** are recommended if heavy **16/8** or Wave sections cause stuttering.

## Build for Android ARM64

Install the Geode CLI, Android NDK, and Geode Android binaries. From the project directory, run:

```bash
geode sdk install-binaries -p android64
geode build -p android64
```

The build produces a `.geode` package in the Android64 build output directory. Install it using your Geode setup, or copy it to the Geode mods directory:

```text
/storage/emulated/0/Android/media/com.geode.launcher/game/geode/mods/
```

Restart Geometry Dash or reload mods as required by your Geode installation.

## Validation status

This archive contains **source code**, not a prebuilt `.geode` file. The ZIP structure and version metadata can be checked independently, but a successful local build and on-device test are required before claiming runtime compatibility.

## Credits

- **Afterflow:** used as a code reference during development of predictive input handling.
- **Geode SDK and documentation:** used for the Geometry Dash mod framework and Android build workflow.
