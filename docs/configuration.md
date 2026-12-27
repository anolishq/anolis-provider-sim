# Provider Configuration

This document defines the `anolis-provider-sim` YAML configuration used at process startup.

## Command-Line Usage

```bash
./anolis-provider-sim --config /path/to/provider.yaml
```

`--config` is required.

## Provider Config Schema

<!-- validate: none -->

```yaml
provider: # Optional
  name: chamber-provider

startup_policy: strict # Optional: strict | degraded (default: strict)

devices: # Recommended (can be empty)
  - id: tempctl0
    type: tempctl

simulation: # Required
  mode: non_interacting
  tick_rate_hz: 10.0
```

### `provider` (optional)

If present, `provider.name` is required.

Rules:

- Pattern: `^[A-Za-z0-9_.-]{1,64}$`
- Used as provider identity in FluxGraph registration for `mode=sim`

### `devices`

Each entry uses:

- `id` (string): device instance id
- `type` (string): `tempctl`, `motorctl`, `relayio`, `analogsensor`. Any other
  value is a config error under either `startup_policy`.
- Additional keys are type-specific options

Each type accepts only its own options. Any other key, including another
type's option, is a config error that names the device and the key, for
example `devices[0].inital_temp: unknown key (device 'tempctl0')`.

| Type | Options |
| --- | --- |
| `tempctl` | `initial_temp` (number, °C); `temp_range` (`[min, max]`, min below max; `initial_temp` must lie within it) |
| `motorctl` | `max_speed` (finite number, RPM, in `(0, 10000]`) |
| `relayio` | none |
| `analogsensor` | none |

`physics_bindings` is refused on every type and in every mode: nothing reads it.

`chaos_control` is always added automatically and must not be configured in `devices`.

### `startup_policy` (optional)

Controls startup behavior when one or more configured devices fail to initialize.

- `strict` (default): abort startup on first initialization failure
- `degraded`: continue startup with successfully initialized devices only

### `simulation` (required)

`simulation.mode` is required and must be one of:

- `inert`
- `non_interacting`
- `sim`

Mode matrix:

| Mode              | `tick_rate_hz` | `physics_config` | `ambient_temp_c` / `ambient_signal_path`                   |
| ----------------- | -------------- | ---------------- | ---------------------------------------------------------- |
| `inert`           | forbidden      | forbidden        | forbidden                                                  |
| `non_interacting` | required       | forbidden        | forbidden                                                  |
| `sim`             | required       | required         | optional (`ambient_signal_path` requires `ambient_temp_c`) |

Additional notes:

- `tick_rate_hz` range: `[0.1, 1000.0]`
- `physics_config` is resolved relative to the provider config file directory
- `sim` mode requires a FluxGraph-enabled build (`ENABLE_FLUXGRAPH=ON`)
- Removed keys (hard errors): `noise_enabled`, `update_rate_hz`

### `faults` (optional)

Faults fixed at start-up, for measuring how the runtime sees a provider that
stalls, slows down or goes silent (controller-loss stage 1,
anolishq/anolis#985). Each one is off unless its section is present, and a
config without `faults` runs exactly as before. They work with and without
capability will. The `chaos_control` device changes faults at run time
instead; these act where it cannot reach, such as a handler that blocks every
request behind it.

<!-- validate: none -->

```yaml
faults:
  wedged_handler:
    device: tempctl0   # required: a configured device
    operation: call    # call | read (default: call)
    after: 0           # matching requests answered first (default: 0)
    hold_ms: 0         # 0: until the provider's input ends (default); else ms, up to 86400000
  slow_device:
    latency_ms: 250    # required, 1 to 600000
    device: tempctl0   # optional: every device when absent
    operations: [call, read]  # optional: both when absent
  dropped_responses:
    kinds: [read_signals, heartbeat]  # required
    every_nth: 1       # drop the Nth, 2Nth, ... request of those kinds (default: 1, all)
```

- **`wedged_handler`** blocks one call or read on `device`: the first matching
  request after `after` matching ones. The SDK runs requests one at a time on
  its device executor thread, so every request behind it waits, as behind a
  handler stuck on a hung bus. With `hold_ms: 0` it holds until the session
  ends: at end of input, at a frame the SDK refuses, or at a failed write to
  stdout. Otherwise it holds for `hold_ms`, or until the session ends if that
  comes first. Once released, the request completes normally and the
  provider exits with the SDK's code: 0 at EOF, 2 or 3 after a refused
  frame, 5 after a failed write. With capability will, SetWill and Heartbeat are answered on the
  SDK's reading thread and silence is timed on its own thread, so a wedged
  handler delays neither.
- **`slow_device`** sleeps `latency_ms` before each matching call or read, on
  the executor thread, so the requests behind it wait too.
- **`dropped_responses`** handles the request and discards its response
  whole, so the runtime sees a timeout with the framing intact. Requests of
  the listed `kinds` are counted in arrival order, and every `every_nth` one
  is dropped. A dropped call still runs: its effect is real, and only the
  reply is lost. A reply is matched to its request by `request_id`, so this
  assumes ids are unique, as the runtime's are; with a reused id the wrong
  reply, even Hello's, could be dropped. `kinds` is any of `wait_ready`, `list_devices`,
  `describe_device`, `read_signals`, `call`, `get_health`, `set_will` and
  `heartbeat`. A dropped `heartbeat` reply loses any loss report it carried;
  `set_will` and `heartbeat` are dropped only when listed. `hello` cannot be
  dropped: a provider that never answers Hello tells the runtime nothing a
  crash would not.

Each fault logs a `[WARN]` line to stderr at start-up and when it acts.

## Example Configs In-Repo

Default provider config:

<!-- validate: none -->

```yaml
# config/provider-sim.yaml
devices:
  - id: tempctl0
    type: tempctl
    initial_temp: 25.0
  - id: motorctl0
    type: motorctl
    max_speed: 3000.0
  - id: relayio0
    type: relayio
  - id: analogsensor0
    type: analogsensor

simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
```

Minimal inert config:

<!-- validate: none -->

```yaml
# config/minimal.yaml
devices:
  - id: tempctl0
    type: tempctl
    initial_temp: 20.0

simulation:
  mode: inert
```

FluxGraph sim config:

<!-- validate: none -->

```yaml
# config/provider-chamber.yaml
provider:
  name: chamber-provider

devices:
  - id: tempctl0
    type: tempctl
    initial_temp: 22.0

simulation:
  mode: sim
  tick_rate_hz: 10.0
  physics_config: multi-provider-extrusion.yaml
  ambient_temp_c: 22.0
```

## FluxGraph Physics Config Boundary (`mode=sim`)

`physics_config` points to a FluxGraph graph file (for example `config/multi-provider-extrusion.yaml` or `examples/sim_mode/physics.yaml`).

Provider-sim does not define or validate the FluxGraph graph schema. It sends
the file content to FluxGraph, parses the file itself to collect `edges[].target`
values as the output signal paths it reads back, and consumes resulting signal
updates/commands.

Use these files for concrete examples in this repo:

- [examples/sim_mode/physics.yaml](https://github.com/anolishq/anolis-provider-sim/blob/main/examples/sim_mode/physics.yaml)
- [config/multi-provider-extrusion.yaml](https://github.com/anolishq/anolis-provider-sim/blob/main/config/multi-provider-extrusion.yaml)

Use FluxGraph docs as the authoritative schema source:

- `https://github.com/anolishq/fluxgraph/blob/main/docs/schema-yaml.md`

## Runtime Integration

The runtime passes the provider config path through provider process args:

<!-- validate: runtime-config -->

```yaml
providers:
  - id: sim0
    command: /path/to/anolis-provider-sim
    args: ["--config", "/path/to/provider.yaml"]
```

The runtime does not parse provider YAML content.

## Logging Controls

Logging is configured via environment variable (not YAML):

- `ANOLIS_PROVIDER_SIM_LOG_LEVEL=debug|info|warn|error|none`

Behavior:

- Default level: `info`
- Parsing is case-insensitive
- Invalid value: one warning is emitted and level falls back to `info`
- Logs are written to `stderr` only

`stdout` is reserved for ADPP framed protocol traffic and must not be used for
diagnostics.

## Startup Behavior

Startup behavior is policy-controlled:

- Config/schema errors are always fail-fast:
  - invalid YAML/schema
  - duplicate `devices[].id`
  - a `devices[].type` that is not one of the four types
  - invalid simulation key matrix
- Device initialization failures:
  - `startup_policy=strict`: fail-fast
  - `startup_policy=degraded`: startup continues with successful devices only

## Validation Commands

```bash
# Local run
./build/dev-release/anolis-provider-sim --config config/provider-sim.yaml

# Provider baseline tests
ctest --preset dev-release
```
