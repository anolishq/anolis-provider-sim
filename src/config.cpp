/**
 * @file config.cpp
 * @brief Config loading for anolis-provider-sim, driven by the declare-once
 * schema (config_schema.cpp).
 *
 * Validation runs the SDK validator against the SAME schema `--config-schema`
 * advertises, and value extraction uses the SDK's typed helpers (the same
 * scalar resolver as the validator) — so the advertised contract, the enforced
 * validation, and the parsed values cannot drift apart. One rule stays here,
 * since per-type device subtrees are open: `devices[].physics_bindings` is
 * refused in every mode, because nothing reads it (#138).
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
        if (const auto id = sdkcfg::as_string(devices[index]["id"])) {
            error.message += std::format(" (device '{}')", *id);
        }
    }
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

    // Device entries preserve all type-specific keys so the corresponding
    // device implementation can validate and consume its own subtree.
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

    // Nothing reads physics_bindings, in any mode: accepting it would say a
    // binding is in effect when none is (#138). Device subtrees are open in
    // the schema, so the refusal is here.
    for (const auto &device : config.devices) {
        if (device.config.find("physics_bindings") != device.config.end()) {
            throw std::runtime_error(std::format(
                "[CONFIG] Device '{}': physics_bindings is not supported; nothing reads it in any mode", device.id));
        }
    }

    return config;
}

}  // namespace anolis_provider_sim
