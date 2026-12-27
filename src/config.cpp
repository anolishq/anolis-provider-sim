/**
 * @file config.cpp
 * @brief Config loading for anolis-provider-sim, driven by the declare-once
 * schema (config_schema.cpp).
 *
 * Validation runs the SDK validator against the SAME schema `--config-schema`
 * advertises, and value extraction uses the SDK's typed helpers (the same
 * scalar resolver as the validator) — so the advertised contract, the enforced
 * validation, and the parsed values cannot drift apart. That includes the
 * per-type device options and the refusal of `devices[].physics_bindings`
 * (#138).
 */

#include "config.hpp"

#include <charconv>
#include <filesystem>
#include <format>
#include <stdexcept>
#include <string_view>
#include <vector>

#include "anolis/provider_sdk/config_validate.hpp"
#include "config_schema.hpp"

namespace anolis_provider_sim {

namespace fs = std::filesystem;
namespace sdkcfg = anolis::provider_sdk::config;

SimulationMode parse_simulation_mode(const std::string &mode_str) {
    if (mode_str == "non_interacting") {
        return SimulationMode::NonInteracting;
    } else if (mode_str == "inert") {
        return SimulationMode::Inert;
    } else if (mode_str == "sim") {
        return SimulationMode::Sim;
    } else {
        throw std::runtime_error("Invalid simulation.mode: '" + mode_str +
                                 "'. Valid values: non_interacting, inert, sim");
    }
}

StartupPolicy parse_startup_policy(const std::string &policy_str) {
    if (policy_str == "strict") {
        return StartupPolicy::Strict;
    }
    if (policy_str == "degraded") {
        return StartupPolicy::Degraded;
    }
    throw std::runtime_error("Invalid startup_policy: '" + policy_str + "'. Valid values: strict, degraded");
}

namespace {

// Validator paths index devices ("devices[1].type"); append the device id, so
// an error names the device as written. The id's own errors already do.
void name_devices(std::vector<sdkcfg::ValidationError> &errors, const YAML::Node &devices) {
    if (!devices.IsSequence()) {
        return;
    }
    constexpr std::string_view prefix = "devices[";
    for (auto &error : errors) {
        const std::string_view path = error.path;
        if (!path.starts_with(prefix) || path.ends_with(".id")) {
            continue;
        }
        std::size_t index = 0;
        const char *const last = path.data() + path.size();
        const auto [end, ec] = std::from_chars(path.data() + prefix.size(), last, index);
        if (ec != std::errc{} || end == last || *end != ']' || index >= devices.size()) {
            continue;
        }
        // A scalar or list entry has no id to read; its own error says what it is.
        if (!devices[index].IsMap()) {
            continue;
        }
        if (const auto id = sdkcfg::as_string(devices[index]["id"])) {
            error.message += std::format(" (device '{}')", *id);
        }
    }
}

FaultOperation parse_fault_operation(const std::string &text) {
    return text == "read" ? FaultOperation::Read : FaultOperation::Call;  // the schema allows only these two
}

// A fault names a device by id; the schema cannot see the device list, so a
// device that is not configured is refused here.
void require_configured_device(const std::string &device_id, const std::vector<DeviceSpec> &devices,
                               const std::string &key, const std::string &path) {
    for (const auto &device : devices) {
        if (device.id == device_id) {
            return;
        }
    }
    throw std::runtime_error(
        std::format("[CONFIG] Invalid config '{}':\n  {}: device '{}' is not configured", path, key, device_id));
}

// Runs after validation, so types, ranges and enums hold here.
FaultsConfig parse_faults(const YAML::Node &faults, const std::vector<DeviceSpec> &devices, const std::string &path) {
    FaultsConfig out;
    if (!faults.IsDefined() || !faults.IsMap()) {
        return out;
    }

    if (const YAML::Node node = faults["wedged_handler"]; node.IsDefined()) {
        WedgedHandlerFault fault;
        fault.device_id = sdkcfg::as_string(node["device"]).value_or("");
        require_configured_device(fault.device_id, devices, "faults.wedged_handler.device", path);
        fault.operation = parse_fault_operation(sdkcfg::as_string(node["operation"]).value_or("call"));
        fault.after = sdkcfg::as_int64(node["after"]).value_or(0);
        fault.hold_ms = sdkcfg::as_int64(node["hold_ms"]).value_or(0);
        out.wedged_handler = fault;
    }

    if (const YAML::Node node = faults["slow_device"]; node.IsDefined()) {
        SlowDeviceFault fault;
        fault.latency_ms = sdkcfg::as_int64(node["latency_ms"]).value_or(0);
        fault.device_id = sdkcfg::as_string(node["device"]);
        if (fault.device_id) {
            require_configured_device(*fault.device_id, devices, "faults.slow_device.device", path);
        }
        if (const YAML::Node ops = node["operations"]; ops.IsDefined() && ops.IsSequence()) {
            fault.calls = false;
            fault.reads = false;
            for (const auto &op : ops) {
                (parse_fault_operation(op.Scalar()) == FaultOperation::Read ? fault.reads : fault.calls) = true;
            }
        }
        out.slow_device = fault;
    }

    if (const YAML::Node node = faults["dropped_responses"]; node.IsDefined()) {
        DroppedResponsesFault fault;
        for (const auto &kind : node["kinds"]) {
            fault.kinds.push_back(kind.Scalar());
        }
        fault.every_nth = sdkcfg::as_int64(node["every_nth"]).value_or(1);
        out.dropped_responses = fault;
    }

    return out;
}

}  // namespace

ProviderConfig load_config(const std::string &path) {
    YAML::Node yaml;

    try {
        yaml = YAML::LoadFile(path);
    } catch (const YAML::Exception &e) {
        throw std::runtime_error(std::format("Failed to load config file '{}': {}", path, e.what()));
    }

    // Declare-once validation: every structural/semantic error, collected at
    // once, against the schema `--config-schema` advertises.
    auto errors = sdkcfg::validate(provider_schema(), yaml);
    if (!errors.empty()) {
        name_devices(errors, yaml["devices"]);
        throw std::runtime_error(std::format("[CONFIG] Invalid config '{}':\n{}", path, sdkcfg::format_errors(errors)));
    }

    ProviderConfig config;
    config.config_file_path = fs::absolute(path).string();

    // Post-validation extraction with the SDK's typed helpers — validation
    // guarantees presence/type for required fields, so absent optionals are
    // the only nullopt cases here.
    if (const auto name = sdkcfg::as_string(yaml["provider"]["name"])) {
        config.provider_name = *name;
    }
    if (const auto policy = sdkcfg::as_string(yaml["startup_policy"])) {
        config.startup_policy = parse_startup_policy(*policy);
    }

    // Device entries pass their type's options (all the schema allows) to the
    // device implementation, which checks their values.
    const YAML::Node devices = yaml["devices"];
    if (devices.IsDefined() && devices.IsSequence()) {
        for (const auto &device_node : devices) {
            DeviceSpec spec;
            if (const auto id = sdkcfg::as_string(device_node["id"])) {
                spec.id = *id;
            }
            if (const auto type = sdkcfg::as_string(device_node["type"])) {
                spec.type = *type;
            }
            for (const auto &kv : device_node) {
                const std::string key = kv.first.Scalar();
                if (key != "id" && key != "type") {
                    spec.config[key] = kv.second;
                }
            }
            config.devices.push_back(spec);
        }
    }

    const YAML::Node simulation = yaml["simulation"];
    if (const auto mode = sdkcfg::as_string(simulation["mode"])) {
        config.simulation_mode = parse_simulation_mode(*mode);
    }
    config.tick_rate_hz = sdkcfg::as_double(simulation["tick_rate_hz"]);
    if (const auto physics_config = sdkcfg::as_string(simulation["physics_config"])) {
        config.physics_config_path = *physics_config;
    }
    config.ambient_temp_c = sdkcfg::as_double(simulation["ambient_temp_c"]);
    if (const auto ambient_signal = sdkcfg::as_string(simulation["ambient_signal_path"])) {
        config.ambient_signal_path = *ambient_signal;
    }

    config.faults = parse_faults(yaml["faults"], config.devices, path);

    return config;
}

}  // namespace anolis_provider_sim
