# Overview

`anolis-provider-sim` is an ADPP provider that serves simulated devices: a temperature controller, a motor controller, a relay module and an analog sensor.
Use it to run the Anolis runtime, try a config or a behavior tree, and test failure handling, all without hardware.

## How it fits

```text
Anolis runtime
   |  ADPP: protobuf over stdin/stdout
   v
anolis-provider-sim
   |- anolis-provider-sdk    transport, request handling, config validation
   |- devices                what the runtime sees as signals and functions
   |- fault injection        the chaos_control device
   '- simulation engine      inert, local physics, or FluxGraph
                                                        |  gRPC, sim mode only
                                                        v
                                                 fluxgraph-server
```

The runtime starts the provider as a child process, polls its signals and sends it calls.
It treats the simulator like any other provider: nothing in the runtime knows the devices are simulated.

## What every provider does, and what only this one does

Every Anolis provider:

- is a separate process that speaks ADPP to the runtime;
- describes its devices, with their signals and functions;
- answers reads and calls, and reports its health;
- reads its own config file, which the runtime passes on without parsing;
- answers `--version` and `--check-config`.

Only the simulator:

- makes its signal values up, from one of the engines below, instead of reading a bus;
- always serves `chaos_control`, a device that injects faults on request;
- can share one physics model with other simulator processes, through a FluxGraph server;
- can crash on purpose, with `--crash-after <seconds>`, to test restart handling.

## Simulation modes

`simulation.mode` picks the engine:

- `inert`: no physics. Devices answer reads and calls, and nothing changes by itself.
- `non_interacting`: each device runs its own physics inside the provider. Devices do not affect each other.
- `sim`: a FluxGraph server runs the physics, so devices can affect each other, across providers too. This needs a build with FluxGraph; the release binaries do not have it.

[Configuration](configuration.md) lists the keys each mode requires and forbids.

## Source layout

| Directory | What it holds |
| --- | --- |
| `src/core/` | the entry point, the command line, and the link to the SDK |
| `src/devices/` | one directory per device type, and the code they share in `common/` |
| `src/simulation/` | the engines, and the FluxGraph adapter |
| `src/chaos/` | fault injection and the `chaos_control` device |

[Signal registry](architecture-signal-registry.md) explains how the engine and the devices exchange values.

## Next

- [Simulator quickstart](https://anolishq.github.io/repos/anolis/quickstart-simulator): run the simulator under the runtime.
- [Configuration](configuration.md): every config key.
- [Troubleshooting](troubleshooting.md): what the error messages mean, and how to choose a tick rate.
