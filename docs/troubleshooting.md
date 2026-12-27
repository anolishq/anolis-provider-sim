# Troubleshooting

The provider logs to stderr. Under the runtime, its lines appear in the runtime's log.
For more detail, set `ANOLIS_PROVIDER_SIM_LOG_LEVEL=debug`.

To check a config without starting the provider:

```bash
anolis-provider-sim --check-config /path/to/provider.yaml
```

It ends with `Config valid: …` and exit code 0, or prints the reason and exits 1.
It creates the devices but not the simulation engine, so of the [FluxGraph problems](#fluxgraph-mode-sim) below it catches only a binary built without FluxGraph.

## The provider exits at startup

A failed start ends with one line that begins `FATAL: Failed to initialize simulation:` and then gives the reason.

### `Failed to load config file '…'`

The file is missing, or is not valid YAML.
The rest of the line says which: `bad file` for a path that cannot be opened, or the line and column of the YAML error.

### `[CONFIG] Invalid config '…'`

The lines after it name each wrong key and what is wrong with it.
Common ones:

| Message | Fix |
| --- | --- |
| `simulation.mode: invalid value '…'; valid values: non_interacting, inert, sim` | Use one of the listed modes. |
| `simulation.tick_rate_hz: is not valid when mode is 'inert'` | Remove the key. [Configuration](configuration.md) has a table of the keys each mode takes. |
| `simulation.tick_rate_hz: must be <= 1000` | Use a rate from 0.1 to 1000. |
| `simulation.update_rate_hz: unknown key` | Remove the key. [Configuration](configuration.md) lists the keys `simulation` takes. `noise_enabled` and `update_rate_hz`, removed before 0.1.0, are refused this way. |
| `devices[1].id: duplicate id '…'` | Give each device its own id. |
| `devices[0].id: devices[].id 'chaos_control' is reserved and cannot be configured explicitly` | Rename the device. `chaos_control` is always served. |
| `devices[1].type: invalid value 'tempctrl'; valid values: tempctl, motorctl, relayio, analogsensor (device 'chamber')` | Use one of the listed types. |
| `devices[0].inital_temp: unknown key (device 'tempctl0')` | The type has no such option. [Configuration](configuration.md) lists the options each type takes. |
| `devices[0].max_speed: is not valid when type is 'tempctl' (device 'tempctl0')` | The option belongs to another type. Remove it. |
| `(root): must be a map` | The file is empty, or its top level is not a set of keys. |

### `startup_policy=strict: failed to initialize '…'`

The config is well formed, but a device could not be created.
The end of the line gives the reason, for example `max_speed -1.000000 out of valid range (0, 10000] RPM`.

## A device is missing

With `startup_policy: degraded`, a device that cannot be created is left out and the provider starts without it.
The log has one line for each: `degraded init failure: device_id=… type=… reason=…`.

`--check-config` also succeeds in this case.
Read the number of devices at the end of its `Config valid` line, or use the default, `startup_policy: strict`, to make it an error.

## An option has no effect

`--sim-server ignored for non-sim mode` means the flag was given with `inert` or `non_interacting`.
The provider still starts.

## FluxGraph (`mode: sim`)

`--check-config` reports only the first of these, on a binary built without FluxGraph; it never creates the engine, so it cannot see the others.

| Message | Cause and fix |
| --- | --- |
| `mode=sim requires FluxGraph support. Rebuild with -DENABLE_FLUXGRAPH=ON` | This binary was built without FluxGraph, as the release binaries are. Build from source with a `*-fluxgraph` preset, or use `non_interacting`. |
| `mode=sim requires --sim-server <host:port>` | Add the server's address to the provider's `args`. |
| `Failed to connect to FluxGraph server at …` | Nothing answered at that address within 5 seconds. Start the server before the provider, and check the port. |
| `Failed to open physics config: …` | `physics_config` is resolved from the directory of the provider's config file, not from where you started it. |

While it runs, `Tick failed or timed out` or `Tick error: …` means the server did not complete a step.
The devices keep their last values, and the provider tries again at the next tick.
Each step has a time limit of 20 tick periods: 2 seconds at 10 Hz.
With several providers on one server, a provider that has stopped can hold up the others until that limit.

## Calls or reads fail, but nothing looks wrong

A fault may still be injected.
`injected fault` in an error message confirms it, but not every fault leaves one: a hidden device, a slow call or a signal marked `FAULT` does not.
Call `clear_faults` on the `chaos_control` device to remove them all.
[Fault injection](https://github.com/anolishq/anolis-provider-sim/blob/main/README.md#fault-injection) describes each fault.

## Choosing a tick rate

`tick_rate_hz` sets how often the physics advances, from 0.1 to 1000.

- **Keep it at 4 Hz or more in `non_interacting` mode.** One step never advances the physics by more than 0.25 seconds, so below 4 Hz simulated time runs slower than real time. At 1 Hz it runs at a quarter of real speed.
- **Ticking faster than the runtime polls shows nothing new.** The runtime polls every 500 ms by default (`polling.interval_ms`). A higher rate only makes the physics steps finer.
- **Work grows with the rate and the number of devices.** In `non_interacting` mode every device is stepped on every tick. `inert` has no ticks at all.
- **In `sim` mode every tick is a round trip to the server.** A higher rate also shortens the time limit above: at 100 Hz it is 200 ms.
