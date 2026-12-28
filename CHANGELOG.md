# Changelog

All notable changes to `anolis-provider-sim` are documented in this file.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project follows [Semantic Versioning](https://semver.org/spec/v2.0.0.html).

Historical note: this changelog was written retrospectively from git history at the
time of the first tagged release (`v0.1.0`). Earlier development was tracked in
commit messages only.

---

## [Unreleased]

### Changed

- `simulation.noise_enabled` and `simulation.update_rate_hz` are refused as
  unknown keys, like any key `simulation` does not take:
  `simulation.update_rate_hz: unknown key`. The message used to be
  `simulation.update_rate_hz: simulation.update_rate_hz is no longer
  supported`. Both keys have been
  refused since before 0.1.0, so a config that loads today is unaffected
  (anolishq/.github#205).
- A release fails when a binary lacks the hardening its compiler adds by
  default: a position-independent executable, full RELRO, a non-executable
  stack, the stack protector and fortified libc calls (anolishq/anolis#97).
  The released binaries have all of these. The dry run on a pull request
  checks them too.

## [0.5.0] - 2026-12-27

0.5.0 is a minor release because configs it used to accept are refused, a
closed-loop `tempctl` under `non_interacting` behaves differently, and the
provider now runs on SDK 0.9.0's threaded run loop and advertises capability
`will`. The upgrade notes below list each change.

Upgrade notes:

- A config that carries `devices[].physics_bindings` no longer loads in any
  mode. Remove the key: it never had an effect.
- `inject_call_failure` refuses a `function_id` with leading zeros (`"01"`,
  `"00"`) or above 4294967295 with `INVALID_ARGUMENT`. Send the plain decimal
  (`"1"`): the zero-padded form was acknowledged and never fired.
- A `devices[].type` other than `tempctl`, `motorctl`, `relayio` and
  `analogsensor` fails config validation under `startup_policy: degraded`
  too. It used to drop the device and start without it.
- A `motorctl` device with a non-finite `max_speed` (`.nan`, `.inf`) fails
  config validation. It used to start, and both speed signals read NaN with
  good quality.
- A device option its type does not read is refused, naming the device and
  the key: a misspelling such as `inital_temp`, another type's option such
  as `max_speed` on a `tempctl`, and any option on `relayio` or
  `analogsensor`. Remove the key: it never had an effect. Device options
  must also have their declared type, so a quoted number such as
  `max_speed: "3000"` is refused.
- Under `simulation.mode: non_interacting`, a closed-loop `tempctl` heats
  only through its relays, so it holds a setpoint up to ambient + 75 C
  (98 C) and no higher. It used to reach any setpoint whatever its relays did.
- Hello advertises `supports_will = "true"`, and SetWill and Heartbeat are
  answered instead of `CODE_UNIMPLEMENTED`. A runtime that sends neither
  sees no other change.
- The provider SDK now reads requests on one thread and runs them on another,
  so a provider whose stdout breaks exits with code 5 on its next input or at
  EOF rather than at once.

### Added

- Capability `will`, observe regime (ADPP semantics §13, provisional; #198,
  anolishq/anolis#985). The SDK times the runtime's heartbeat silence and
  reports a loss in the next Heartbeat reply; sim revokes and runs nothing,
  and its actuation is unchanged. `config/conformance.toml` lists
  `capabilities = ["will"]` and a `[deadline_probe]` (`tempctl0`
  `set_setpoint`, signal `setpoint`).
- Faults switched on from config, under an optional `faults` section, each
  off unless present (#198): `wedged_handler` blocks one call or read on a
  device until stdin closes or for `hold_ms`; `slow_device` adds a fixed
  latency to calls and/or reads; `dropped_responses` handles every Nth
  request of the listed kinds and discards its response whole, so the
  runtime sees a timeout with the framing intact. A dropped call still runs.
  Heartbeat and SetWill replies are dropped only when `kinds` lists them.
  They work with and without capability `will`, and with it a wedged handler
  delays neither Heartbeat replies nor the silence timer. See
  `docs/configuration.md`.

### Changed

- anolis-provider-sdk 0.7.0 -> 0.9.0, which carries the observe regime
  (anolis-provider-sdk#111). The SDK runs every
  `ProviderRuntime` method and the `on_wait_ready` hook, which starts the
  physics ticker, on one executor thread instead of the main thread; an
  exception from them ends the process with `std::terminate`, as an uncaught
  one did before.
- The Python test dependency anolis-protocol 1.3.0 -> 1.11.0, for the `will`
  messages the config-fault tests send.

### Fixed

- sim's log lines no longer set `std::cerr`'s fill and width, which the
  provider SDK's logger sets under its own lock from its own threads; the
  two raced under ThreadSanitizer (#198).
- `devices[].physics_bindings` is refused in every mode (#138). Nothing has
  ever read it: under `simulation.mode: sim` it passed `--check-config` and
  had no effect, and outside sim it was refused as mode-specific.
- `inject_call_failure` refuses a `function_id` that no call can match. Calls
  look the fault up by the plain decimal id, so `"01"` returned OK and never
  made function 1 fail, and `"00"` got past the `>= 1` check.
- `--help` and `-h` print the usage to stdout and exit 0; they were refused
  as unknown arguments with exit 1. The usage now lists `--check-config`,
  `--config-schema` and `--version`, and the unknown-argument and
  missing-`--config` paths print the same text to stderr.
- `--check-config` exits 1 for a `simulation.mode: sim` config on a binary
  built without FluxGraph, as the release binaries are, with the reason
  startup gives (`mode=sim requires FluxGraph support`). It exited 0, so the
  config passed preflight and then the provider refused to start.
- The config schema enumerates `devices[].type`, so a misspelt type fails
  `--check-config` as `devices[N].type: invalid value '…'`, naming the device,
  and `--config-schema` lists the four types. Under `startup_policy:
  degraded` the typo passed the check and the device was dropped at startup.
  Config errors under `devices[N]` now name the device id.
- A non-finite `max_speed` is refused as a config error
  (`devices[N].max_speed: must be a finite number`), and motorctl init refuses
  it too. NaN passed the range check, so `motor1_speed` and `motor2_speed`
  read NaN with `QUALITY_OK`; infinity was already refused as out of range.
- Device config keys a type does not read are refused instead of ignored
  (`tempctl`: `initial_temp`, `temp_range`; `motorctl`: `max_speed`;
  `relayio` and `analogsensor`: none). The config schema declares the device
  entry closed with these per-type options, so `--config-schema` advertises
  what `--check-config` enforces. `examples/inert_mode/provider.yaml` no
  longer sets `relay_count` and `channel_count`, which did nothing.
- The `non_interacting` example gives the motor time constant as 0.8 s, the
  value `motorctl` uses; its comment said 2 s.
- A closed-loop `tempctl` under `simulation.mode: non_interacting` heats
  through its relays (#141). The local physics drove the temperature to the
  setpoint whatever the relays did, so the controller's relay switching had
  no effect. Near a setpoint above what one relay reaches (68 C), the
  controller now keeps both relays on, so it holds setpoints up to 98 C.
- Switching a `tempctl` from closed to open turns both relays off. The
  relays the controller had on stayed on and heated past the setpoint
  (#141).
- `analogsensor` runs its quality timer only while noise injection is on,
  so `inject_noise(true)` after a minute of uptime takes 30 s to reach
  NOISY. It used to reach NOISY and then FAULT in two ticks (#141).
- `calibrate_channel` zeroes the drift of the channel it names only; it
  reset all four (#141).
- The multi-provider FluxGraph scenario waits at most its stated timeout for
  both providers to become ready, and names the ones that did not. It joined
  each provider's thread with the full timeout in turn, so it could wait
  twice as long and report the single timeout; the threads are now daemon
  threads, so a provider that never answers cannot keep the script alive.
- Concurrent FluxGraph test runs that share a temp directory no longer pick
  the same port. The test helper closed its probe socket before
  `fluxgraph-server` bound the port, and `fluxgraph-server` refuses
  `--port 0`, so it now also holds a per-port lock file in the temp directory
  until the run exits. On Windows the probe no longer sets `SO_REUSEADDR`,
  which there lets it bind a port in use.

### CI

- The conformance lane runs the anolis-protocol 1.11.0 harness, will tests
  included (66 passed; the same 3 skips as under 1.10.0).
- `version-sync` checks that the FluxGraph release in the `CMakeLists.txt`
  FetchContent tarball matches the `ref` in `.ci/dependency-pins.yml`, the
  one the Linux FluxGraph lane builds `fluxgraph-server` from. Nothing
  checked that the two hand-kept pins agreed.
- The ThreadSanitizer job is named `ThreadSanitizer (Ubuntu)`; its name said
  Ubuntu 24.04 while it ran on `ubuntu-26.04`.

## [0.4.0] - 2026-12-20

0.4.0 is a minor release because `chaos_control`, the fault-injection device,
refuses values it used to accept. The simulated devices behave as in 0.3.0.

Upgrade notes:

- `inject_call_latency` refuses `latency_ms` above 10000 (10 s) with
  `INVALID_ARGUMENT`. The delay runs on the provider's only request thread,
  so a larger value held up every request, `clear_faults` included (#183).
- The timed faults (`inject_device_unavailable`, `inject_device_unreachable`
  and `inject_signal_fault`) refuse `duration_ms` above 3600000 (1 hour) with
  `INVALID_ARGUMENT`. A value near the int64 limit overflowed and the fault
  never took effect. `inject_device_unavailable` and
  `inject_device_unreachable` also refuse `chaos_control` as their target
  (#184).

### Changed

- A release appears only once all its files are attached. It used to be
  published first, and `SHA256SUMS` left out the arm64 tarball until a later
  step replaced it, so an arm64 install in between failed.
- Releases no longer include `manifest.json` and `manifest-linux-arm64.json`.
  `SHA256SUMS` has the same checksums, and now covers the config schema
  files too.
- CI conformance harness: anolis-protocol 1.9.0 -> 1.10.0.

### Fixed

- `chaos_control` refuses `inject_call_failure` aimed at itself, as it already
  refuses its other faults. A call failure has no expiry, so one on
  `clear_faults` left no way to clear faults but a restart.

## [0.3.0] - 2026-11-11

0.3.0 is a minor release because calls sim used to accept can now be refused,
and some refusals change code: the SDK it builds on, now 0.7.0, checks a call's
arguments against the declared spec before sim's handler runs, refuses a call
whose deadline has passed, and answers a call to a device made unavailable by
fault injection itself.

Upgrade notes:

- **Calls through the anolis runtime are refused as before.** The runtime
  checks every call against the same spec before sending it and sets no
  deadline. The one change it passes on is a call to a device made unavailable
  with `inject_device_unavailable`: `CODE_NOT_FOUND`, HTTP 404 on
  `POST /v0/call`, where it was `CODE_INVALID_ARGUMENT`, 400.
- **A client that talks ADPP to sim directly** gets `CODE_INVALID_ARGUMENT` for
  an undeclared argument, which sim used to ignore, for a NaN `failure_rate`,
  and for a number or bool whose type tag and field disagree, which sim ran on
  a zero value (a setpoint of 0, a relay switched off). A call with bad
  arguments that also fails a precondition gets the argument error,
  `CODE_INVALID_ARGUMENT` or `CODE_OUT_OF_RANGE`, where it got
  `CODE_FAILED_PRECONDITION`. It gets `CODE_DEADLINE_EXCEEDED` for a call past
  the deadline it sent.
- A test that asserts one of the old codes needs updating.

### Changed

- anolis-provider-sdk 0.2.0 -> 0.7.0. What a client of sim sees:
  - A call's arguments are checked against the function's declared spec
    before sim's handler runs (semantics §8.3). Sim used to ignore an
    undeclared argument, and the SDK now refuses it as
    `CODE_INVALID_ARGUMENT`. A call that has bad arguments and also fails a
    precondition, such as `set_relay` outside open mode, gets the argument
    error where it got `CODE_FAILED_PRECONDITION`, and a NaN `failure_rate`
    is refused. The anolis runtime already checks calls against
    the same spec, so calls through it are refused as before.
  - A call to a device made unavailable with `inject_device_unavailable` is
    `CODE_NOT_FOUND` from the SDK, where sim answered
    `CODE_INVALID_ARGUMENT`. Through the anolis runtime's `POST /v0/call`,
    that is HTTP 404 where it was 400.
  - Hello advertises `supports_deadlines` (semantics §8.4). A call whose
    deadline has already passed is `CODE_DEADLINE_EXCEEDED` before it reaches
    a device, and a malformed deadline is `CODE_INVALID_ARGUMENT`. A call that
    succeeds after its deadline, for example under `inject_call_latency`, is
    also answered `CODE_DEADLINE_EXCEEDED`, with `side_effects = possible`
    and no results; one that fails keeps its own error. The anolis runtime
    sets no deadline, so this reaches only a client that sends one.
  - A reply over the 1 MiB frame cap is answered `CODE_RESOURCE_EXHAUSTED`,
    and sim keeps serving instead of exiting.
  - The SDK is now Apache-2.0. Sim stays AGPL-3.0.

- CI: the ThreadSanitizer triplet links vcpkg libraries statically. vcpkg
  builds abseil static on Linux, so with protobuf shared the process held two
  abseil copies with different hash seeds, and the SDK's argument check missed
  arguments that were sent. (#175)

- FluxGraph builds (`ENABLE_FLUXGRAPH=ON`) fetch the fluxgraph v1.0.6
  source tarball for its proto, and the Linux FluxGraph CI lane builds
  fluxgraph-server at v1.0.6 (was v1.0.2). fluxgraph v1.0.2's unit tests
  call `std::find` without `<algorithm>`, which GCC 15 on ubuntu-26.04
  rejects; v1.0.6 includes it. `proto/fluxgraph.proto` is byte-identical
  between the two releases.

- CI conformance harness: anolis-protocol 1.6.0 -> 1.9.0, which adds the
  `--config-schema` envelope check (1.7.0) and the `--check-host` check (1.8.0,
  skipped: sim does not implement the verb), and from 1.9.0 gates `GetHealth`,
  fails a crash on `--config-schema` or `--check-host`, checks Hello/manifest
  level agreement at L1 and checks that `--check-config` rejects an invalid
  config. (#135)

- CI runs the gtest unit tests. The Linux and Windows release lanes ran
  `ctest -L provider`, which selects only the five integration tests, so the
  `unit`-labelled `provider.unit.*` cases ran in no lane. Both lanes now run
  `ctest -L '^(provider|unit)$'`. The ThreadSanitizer lane still runs
  `-L provider`: the unit tests start no threads. (#128)

## [0.2.8] - 2026-10-18

### Added

- `chaos_control` function `inject_device_unreachable` (function id 6,
  args `device_id`, `duration_ms`): for the duration, `ReadSignals` and
  `CallFunction` on that device return `CODE_UNAVAILABLE`, as a board that
  has gone dark on its bus. The device stays in `ListDevices` and
  `DescribeDevice` still answers. It expires on its own and `clear_faults`
  clears it. `inject_device_unavailable` is unchanged (`NOT_FOUND`).
  Part of anolishq/anolis#429.

### Changed

- The release's `SHA256SUMS` lists every arch tarball. Before, the
  x86_64 job wrote it alone and v0.2.7's had no line for the arm64
  tarball, so `install.sh` installed it with a warning instead of
  verifying it (#125).

### Docs

- Windows presets need Visual Studio 2026 and CMake 4.2 (#124); the
  vcpkg baseline is the dependency lock (#122).

## [0.2.7] - 2026-08-01

### Added

- `--config-schema` (#115, executable profile v1 §2): prints the provider's
  config JSON Schema in the versioned envelope, emitted from the SDK v0.2.0
  declare-once toolkit. The SAME declaration now drives `--check-config`
  validation (all errors reported at once, with dotted paths) and typed value
  extraction — the advertised schema and the enforced validation cannot drift.
  The simulation-mode key matrix (inert / non_interacting / sim) is declared
  as schema conditionals; per-device-type config subtrees remain open and are
  passed through to the device implementations unchanged. The one
  non-declarable rule (devices[].physics_bindings only under mode=sim) stays
  in load_config, documented in the schema header.

### Changed

- Config validation is schema-honest and STRICTER in corners the old
  hand-written parser let through (all shipped configs unaffected): quoted
  numerics (`tick_rate_hz: "10"`) and stoi-style trailing junk are type
  errors; plain non-string scalars against string fields are type errors
  (notably numeric-looking `devices[].id: 123` must now be quoted); duplicated
  map keys are rejected outright; complex (non-scalar) YAML map keys are
  rejected. The historically-open surfaces
  stay open: unknown ROOT keys and unknown per-device keys are still
  accepted (multi-provider files and free-form device subtrees rely on it).
- SDK pin v0.1.2 → v0.2.0 (picks up the config toolkit; the 0.1.4/0.1.5
  health/i2c additions are defaulted hooks sim does not use).


## [0.2.6] - 2026-07-03

### Added

- linux-arm64 release assets (native arm64 build + tests) — sim was the only
  provider not installable on Raspberry Pi from releases; found by the
  workbench deploy-parity gate's arm64 lane. (#108)


## [0.2.5] - 2026-06-22

### Added

- **ADPP conformance level 2.** Declare `conformance_level = 2` in
  `config/conformance.toml` (no waivers). The provider satisfies the L2 clauses
  of the ADPP semantics: reject a non-Hello request received before a successful
  Hello with `CODE_FAILED_PRECONDITION` (§3.2), enforce declared numeric bounds
  as `CODE_OUT_OF_RANGE`, and reject non-finite doubles (`NaN`/`±Inf`) with
  `CODE_INVALID_ARGUMENT` (§8.3).
- `--version` flag: print the provider version and exit 0, per the Anolis
  executable profile.

### Fixed

- Resolve the harness-surfaced ADPP divergences: emit a single consistent
  unknown-signal policy (§7.4) and prefer `function_id` over `function_name`
  when both are supplied in a `Call` (§6.2).

### CI

- Add the ADPP `provider.conformance` lane: run the pinned
  `anolis-adpp-conformance` harness against the built binary using the
  provider-owned `config/conformance.toml` manifest.
- Add a ThreadSanitizer lane and the shared Valgrind leak-check hardening
  workflow, and a keyless dependency/CVE scan (`cve-bin-tool`) lane.

### Changed

- Routine dependency maintenance: refresh pinned GitHub Actions and Python
  dependencies to current revisions.

## [0.2.4] - 2026-06-16

### Changed

- Bump the vcpkg baseline to the vcpkg `2026.06.01` release: protobuf
  `5.29.5` → `6.33.4`, grpc `1.71.0` → `1.76.0` (FluxGraph feature), abseil and
  the rest refreshed. No source changes required.
- Centralize the vcpkg pin: the shared `setup-vcpkg` action now derives the
  vcpkg commit from `vcpkg-configuration.json`, so the per-workflow
  `VCPKG_COMMIT` env was removed.

### CI

- Migrate Windows build to Visual Studio 2026 / `v145`. The hosted `windows-2025`
  image moved from VS 2022 to VS 2026, breaking the hardcoded `Visual Studio 17
  2022` generator at CMake `project()`. Update the `base-windows-msvc` preset
  generator → `Visual Studio 18 2026`, toolset `v143` → `v145`, rename the
  overlay triplet `x64-windows-v143` → `x64-windows-v145` (and its
  `VCPKG_PLATFORM_TOOLSET`), and update the `triplet:` inputs to the
  `setup-vcpkg` steps in `ci.yml`.
- Add CI OK aggregator gate: removed `paths-ignore`, added `dorny/paths-filter`
  to detect code-vs-docs changes, gated all jobs behind the filter, and added a
  final `ok` job as the sole required status check for `main` branch protection.

## [0.2.3] - 2026-04-24

### Changed

- Updated `anolis-protocol` dependency from v1.1.4 to v1.2.0. The new release
  adds `optional` presence to `ArgSpec` bounds fields. No source changes
  required in this provider.

## [0.2.2] - 2026-04-23

### CI

- Fixed binary portability: added custom `triplets/x64-linux-static.cmake` vcpkg triplet
  (`VCPKG_LIBRARY_LINKAGE=static`, `VCPKG_CRT_LINKAGE=dynamic`, `VCPKG_CMAKE_SYSTEM_NAME=Linux`)
  and applied it to the `ci-linux-release` configure preset via `VCPKG_OVERLAY_TRIPLETS`.
  All vcpkg dependencies (protobuf, yaml-cpp, gtest) are now statically linked into the
  released binary. glibc remains dynamic. The tarball contains a single self-contained executable.

## [0.2.1] - 2026-04-23

### Fixed

- FluxGraph `v1.0.2` source tarball SHA256 corrected in FetchContent pin.

### Changed

- Bump `anolis-protocol` FetchContent pin from `v1.1.3` to `v1.1.4`.

### CI

- Version-sync check wired: `version-locations.txt` now tracks `CMakeLists.txt`
  and `vcpkg.json`; CI calls reusable `version-sync` workflow from `anolishq/.github`.
- `.anpkg` added to `.gitignore`.

### Docs

- Corrected description of `anolis-protocol` coupling.

## [0.2.0] - 2026-04-21

### Fixed

- Use `importlib.import_module` in plugin loader to satisfy mypy `no-any-return` rule.

### Changed

- Bump `anolis-protocol` FetchContent reference from `v1.0.0` to `v1.1.3`.
- Cut FluxGraph optional dependency to FetchContent release pin (`v1.0.2`, SHA256-verified). `FLUXGRAPH_DIR` source-override variable is still supported for local development.

### CI

- Pin org reusable workflow refs from `@main` to `@v1`.
- Add metrics collection to release workflow; `metrics.json` uploaded as release asset on each `v*` tag.

## [0.1.0] - 2026-04-20

First tagged release. The simulator was developed in full before tagging; this
entry summarizes the meaningful work that landed prior to `v0.1.0`.

### Added

- Full ADPP v1 device provider implementation over gRPC: `Handshake`, `Health`,
  `ListDevices`, `DescribeDevice`, `ReadDevice`, `CallDevice`, `StreamTelemetry`.
- Simulated device family: configurable multi-device inventory loaded from YAML
  config, with per-device capability surface matching RLHT and DCMT contracts.
- FluxGraph integration path: optional `ANOLIS_PROVIDER_SIM_ENABLE_FLUXGRAPH`
  build flag wires a FluxGraph engine into the sim tick loop for signal-graph
  driven simulation. Kept as explicit opt-in; baseline binary has no FluxGraph
  dependency.
- Strict/degraded startup policy: provider validates config and device
  initialization before accepting connections; rejects partial startup with clear
  diagnostics.
- `--check-config` flag for config validation without starting the server.
- Dedicated logging infrastructure with structured log levels; migrated all
  diagnostic output from raw stdout.
- C++ unit tests via GoogleTest (vcpkg); integration tests via pytest with a
  shared test harness and CTest registration.
- Provider-label CTest filtering (`-L provider`) for isolated test execution.
- Warnings-as-errors enforced on `ci-linux-release-strict` preset.
- TSAN build support via dedicated preset for data-race validation.
- CI: Linux build/test/strict lane and Windows build lane; shared org workflows.
- Release workflow: on `v*` tag, builds `ci-linux-release-strict`, packages
  binary + source tarball + `manifest.json` + `SHA256SUMS`.

### Changed

- Migrated protocol source from `external/anolis` to `external/anolis-protocol`
  submodule after protocol repository extraction.
- Preset naming consolidated to `ci-linux-release-strict` as the primary CI
  lane; FluxGraph advisory lane remains separate.
- Wrapper scripts removed; all build/test commands use CMake/CTest presets
  directly.
- License changed to AGPL-3.0.
- Org renamed from `FEASTorg` to `anolishq` throughout.
