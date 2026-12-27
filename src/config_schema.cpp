#include "config_schema.hpp"

/**
 * @file config_schema.cpp
 * @brief The declare-once config schema for anolis-provider-sim.
 *
 * Titles, defaults, and placeholders carry the form-authoring knowledge the
 * workbench previously hardcoded in its provider catalog — a client renders
 * config forms from this schema alone (anolis-workbench#270).
 */

namespace anolis_provider_sim {

namespace cfg = anolis::provider_sdk::config;

namespace {

cfg::Schema build_schema() {
    // The provider section is optional, but when present its name is required
    // (it may appear in multi-provider simulation setups). The section stays
    // OPEN like the rest of sim's historically-lenient top level.
    cfg::Object provider(cfg::Openness::Open);
    provider.field(cfg::string_field("name")
                       .required()
                       .title("Provider name")
                       .description("Stable identifier for this provider instance.")
                       .pattern("^[A-Za-z0-9_.-]{1,64}$"));

    // Device entries are CLOSED: every option a type reads is declared here,
    // and a `when` per type forbids the other types' options, so a misspelt
    // or unsupported key is refused instead of ignored. relayio and
    // analogsensor read no options.
    cfg::Object device(cfg::Openness::Closed);
    device.field(cfg::string_field("id")
                     .required()
                     .unique()
                     .non_empty()
                     .title("Device id")
                     .forbid_value("chaos_control",
                                   "devices[].id 'chaos_control' is reserved and cannot be configured explicitly"));
    // The closed set sim_device_type_from_string knows: a misspelt type is a
    // config error, not a device that fails to initialize (which degraded
    // startup would drop).
    device.field(cfg::string_field("type")
                     .required()
                     .title("Device type")
                     .enum_value("tempctl", "Temperature controller")
                     .enum_value("motorctl", "Motor controller")
                     .enum_value("relayio", "Relay and digital I/O")
                     .enum_value("analogsensor", "Analog sensor"));
    device.field(cfg::number_field("initial_temp")
                     .title("Initial temperature (°C)")
                     .description("tempctl only: starting temperature of both channels."));
    device.array("temp_range",
                 cfg::Array::of_scalars(cfg::number_field("temp_range"))
                     .min_items(2)
                     .max_items(2)
                     .title("Temperature range (°C)")
                     .description("tempctl only: [min, max], min below max; initial_temp must lie within it."));
    device.field(cfg::number_field("max_speed")
                     .title("Maximum speed (RPM)")
                     .description("motorctl only: speed at full duty, in (0, 10000]."));
    device.when("type", "tempctl", cfg::When().forbid("max_speed"));
    device.when("type", "motorctl", cfg::When().forbid("initial_temp").forbid("temp_range"));
    device.when("type", "relayio", cfg::When().forbid("initial_temp").forbid("temp_range").forbid("max_speed"));
    device.when("type", "analogsensor", cfg::When().forbid("initial_temp").forbid("temp_range").forbid("max_speed"));
    // Nothing reads physics_bindings, in any mode: accepting it would say a
    // binding is in effect when none is (#138).
    device.deprecated_key("physics_bindings", "physics_bindings is not supported; nothing reads it in any mode");

    cfg::Object simulation(cfg::Openness::Closed);
    simulation.field(cfg::string_field("mode")
                         .required()
                         .title("Simulation mode")
                         .enum_value("non_interacting", "Local physics (fixed tick)")
                         .enum_value("inert", "No automatic updates")
                         .enum_value("sim", "External simulation engine"));
    simulation.field(cfg::number_field("tick_rate_hz")
                         .title("Tick rate (Hz)")
                         .description("Required for the ticking modes (non_interacting, sim).")
                         .min_number(0.1)
                         .max_number(1000.0)
                         .placeholder("10"));
    simulation.field(cfg::string_field("physics_config")
                         .non_empty()
                         .title("Physics config path")
                         .description("Path to the external physics config; required for mode sim, "
                                      "resolved relative to this config file."));
    simulation.field(cfg::number_field("ambient_temp_c").title("Ambient temperature (°C)"));
    simulation.field(cfg::string_field("ambient_signal_path")
                         .non_empty()
                         .title("Ambient signal path")
                         .description("Signal path that publishes the ambient temperature; requires "
                                      "ambient_temp_c."));
    simulation.dependent_required("ambient_signal_path", {"ambient_temp_c"});
    // Mode-dependent keys, mirroring the historical per-mode allow-lists:
    // inert accepts only `mode`; non_interacting adds a required tick;
    // sim runs the external engine (ambient pair optional).
    simulation.when("mode", "inert",
                    cfg::When()
                        .forbid("tick_rate_hz")
                        .forbid("physics_config")
                        .forbid("ambient_temp_c")
                        .forbid("ambient_signal_path"));
    simulation.when("mode", "non_interacting",
                    cfg::When()
                        .require("tick_rate_hz")
                        .forbid("physics_config")
                        .forbid("ambient_temp_c")
                        .forbid("ambient_signal_path"));
    simulation.when("mode", "sim", cfg::When().require("tick_rate_hz").require("physics_config"));
    simulation.deprecated_key("noise_enabled", "simulation.noise_enabled is no longer supported");
    simulation.deprecated_key("update_rate_hz", "simulation.update_rate_hz is no longer supported");

    // Faults switched on from config (anolis-provider-sim#198), for measuring
    // how the runtime sees a stalled, slow or silent provider. Each one is off
    // unless its section is present; load_config checks that a named device
    // is configured.
    cfg::Object wedged(cfg::Openness::Closed);
    wedged.title("Wedged handler")
        .description("One call or read on a device blocks, as a handler stuck on a hung bus would.");
    wedged.field(cfg::string_field("device").required().non_empty().title("Device id"));
    wedged.field(cfg::string_field("operation")
                     .title("Operation")
                     .enum_value("call", "A function call")
                     .enum_value("read", "A signal read")
                     .default_string("call"));
    wedged.field(cfg::integer_field("after")
                     .title("Answered first")
                     .description("Matching requests answered normally before the one that blocks.")
                     .min_int(0)
                     .default_int(0));
    wedged.field(cfg::integer_field("hold_ms")
                     .title("Hold (ms)")
                     .description("How long the request blocks; 0 holds it until the provider's input ends.")
                     .min_int(0)
                     .max_int(86'400'000)
                     .default_int(0));

    cfg::Object slow(cfg::Openness::Closed);
    slow.title("Slow device").description("A fixed latency before each matching call or read.");
    slow.field(cfg::integer_field("latency_ms").required().title("Latency (ms)").min_int(1).max_int(600'000));
    slow.field(cfg::string_field("device")
                   .non_empty()
                   .title("Device id")
                   .description("The device to slow; every device when absent."));
    slow.array(
        "operations",
        cfg::Array::of_scalars(
            cfg::string_field("operations").enum_value("call", "Function calls").enum_value("read", "Signal reads"))
            .min_items(1)
            .unique()
            .title("Operations")
            .description("Calls, reads or both; both when absent."));

    cfg::Object dropped(cfg::Openness::Closed);
    dropped.title("Dropped responses")
        .description(
            "Every Nth request of the listed kinds is handled but not answered, so the runtime "
            "sees a timeout with the framing intact.");
    dropped.array("kinds",
                  cfg::Array::of_scalars(cfg::string_field("kinds")
                                             .enum_value("wait_ready")
                                             .enum_value("list_devices")
                                             .enum_value("describe_device")
                                             .enum_value("read_signals")
                                             .enum_value("call")
                                             .enum_value("get_health")
                                             .enum_value("set_will")
                                             .enum_value("heartbeat"))
                      .min_items(1)
                      .unique()
                      .title("Request kinds")
                      .description("Kinds whose responses may be dropped; Hello is never dropped."),
                  cfg::Presence::Required);
    dropped.field(cfg::integer_field("every_nth")
                      .title("Every Nth")
                      .description("Drop the Nth, 2Nth, ... request of those kinds; 1 drops them all.")
                      .min_int(1)
                      .default_int(1));

    cfg::Object faults(cfg::Openness::Closed);
    faults.title("Fault injection").description("Faults switched on from config; each is off unless present.");
    faults.child("wedged_handler", std::move(wedged));
    faults.child("slow_device", std::move(slow));
    faults.child("dropped_responses", std::move(dropped));

    // Root stays OPEN: sim has never rejected unknown top-level keys, and
    // multi-provider config files may carry sections for other tools.
    cfg::Object root(cfg::Openness::Open);
    root.child("provider", std::move(provider));
    root.field(cfg::string_field("startup_policy")
                   .title("Startup policy")
                   .enum_value("strict", "Abort on first device init failure")
                   .enum_value("degraded", "Continue with the devices that initialized")
                   .default_string("strict"));
    root.array("devices", cfg::Array::of_objects(std::move(device)));
    root.child("simulation", std::move(simulation), cfg::Presence::Required);
    root.child("faults", std::move(faults));

    return cfg::Schema(std::move(root))
        .title("anolis-provider-sim configuration")
        .description("Simulated devices for development and testing.");
}

}  // namespace

const cfg::Schema &provider_schema() {
    static const cfg::Schema schema = build_schema();
    return schema;
}

}  // namespace anolis_provider_sim
