# Changelog

## v1.6.0
- Exact Thinking Space level fingerprint gate and six Wave-section profile.
- Configurable 0–40 ms late-window compensation (default 20 ms), limited to reducing future delay.
- Wave spam stabilization using ordered input edges.
- Rolling median learning of Wave press-hold and release-gap cadence; speculative opposite-edge simulation only.
- UI toggles and late-window adjustment.

# Changelog

## v1.5.2
- Preserve rapid press/release edges with an ordered queue.
- Start speculative simulation from the currently applied input state.
- Clear queued edges on reset, stage changes, and death.
- Remove unused dependency and add Android64 CI build configuration.
