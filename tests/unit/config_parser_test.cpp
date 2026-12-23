#include <gtest/gtest.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <stdexcept>
#include <string>
#include <vector>

#include "config.hpp"
#include "config_schema.hpp"

namespace anolis_provider_sim {
namespace {

class TempConfigFile {
public:
    explicit TempConfigFile(const std::string &yaml_body) {
        static std::atomic<unsigned long long> counter{0ULL};
        const auto nonce = std::chrono::steady_clock::now().time_since_epoch().count();
        const auto id = counter.fetch_add(1ULL, std::memory_order_relaxed);

        path_ = std::filesystem::temp_directory_path() /
                ("anolis_provider_sim_config_test_" + std::to_string(nonce) + "_" + std::to_string(id) + ".yaml");

        std::ofstream out(path_);
        if (!out.is_open()) {
            throw std::runtime_error("failed to create temp config: " + path_.string());
        }
        out << yaml_body;
        out.flush();
        if (!out.good()) {
            throw std::runtime_error("failed to write temp config: " + path_.string());
        }
    }

    ~TempConfigFile() {
        std::error_code ec;
        std::filesystem::remove(path_, ec);
    }

    const std::filesystem::path &path() const { return path_; }

private:
    std::filesystem::path path_;
};

void expect_config_error(const std::string &yaml_body, const std::string &expected_token) {
    const TempConfigFile config(yaml_body);
    try {
        (void)load_config(config.path().string());
        FAIL() << "Expected load_config() to fail";
    } catch (const std::runtime_error &e) {
        const std::string message = e.what();
        EXPECT_NE(message.find(expected_token), std::string::npos)
            << "expected token: " << expected_token << "\nactual message: " << message;
    }
}

}  // namespace

TEST(ConfigParserTest, StartupPolicyDefaultsToStrict) {
    const TempConfigFile config(R"(
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)");

    const ProviderConfig parsed = load_config(config.path().string());
    EXPECT_EQ(parsed.startup_policy, StartupPolicy::Strict);
}

TEST(ConfigParserTest, StartupPolicyAcceptsDegraded) {
    const TempConfigFile config(R"(
startup_policy: degraded
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)");

    const ProviderConfig parsed = load_config(config.path().string());
    EXPECT_EQ(parsed.startup_policy, StartupPolicy::Degraded);
}

TEST(ConfigParserTest, RejectsDuplicateDeviceId) {
    expect_config_error(R"(
devices:
  - id: tempctl0
    type: tempctl
  - id: tempctl0
    type: motorctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)",
                        "duplicate id");
}

TEST(ConfigParserTest, RejectsDeprecatedSimulationKey) {
    expect_config_error(R"(
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
  update_rate_hz: 20.0
)",
                        "simulation.update_rate_hz is no longer supported");
}

TEST(ConfigParserTest, RejectsUnknownSimulationKey) {
    expect_config_error(R"(
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
  unknown_key: 123
)",
                        "unknown key");
}

TEST(ConfigParserTest, RejectsAmbientSignalPathWithoutAmbientTemperature) {
    expect_config_error(
        R"(
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: sim
  tick_rate_hz: 5.0
  physics_config: physics.yaml
  ambient_signal_path: environment/ambient_temp
)",
        "ambient_temp_c: is required when ambient_signal_path is present");
}

// Nothing reads devices[].physics_bindings, so it is refused in every mode,
// not only outside sim, where accepting it said it was in effect (#138).
TEST(ConfigParserTest, RejectsPhysicsBindingsUnderSim) {
    expect_config_error(R"(
devices:
  - id: chamber
    type: tempctl
    physics_bindings:
      temperature: does.not.exist/at_all
simulation:
  mode: sim
  tick_rate_hz: 10.0
  physics_config: physics.yaml
)",
                        "physics_bindings is not supported");
}

TEST(ConfigParserTest, RejectsPhysicsBindingsOutsideSim) {
    expect_config_error(R"(
devices:
  - id: chamber
    type: tempctl
    physics_bindings:
      temperature: chamber/temp
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)",
                        "physics_bindings is not supported");
}

// A misspelt type is a config error even under degraded, which otherwise
// drops a device that fails to initialize and starts without it.
// A device entry that is not a map keeps its own error; naming the device must
// not read an id from it (yaml-cpp throws on a scalar).
TEST(ConfigParserTest, ADeviceEntryThatIsNotAMapKeepsItsError) {
    expect_config_error(R"(
devices:
  - foo
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)",
                        "devices[0]: must be a map");
}

TEST(ConfigParserTest, RejectsUnknownDeviceTypeUnderDegraded) {
    const std::string yaml = R"(
startup_policy: degraded
devices:
  - id: tempctl0
    type: tempctl
  - id: motorctl0
    type: motrctl
simulation:
  mode: inert
)";
    expect_config_error(yaml, "devices[1].type: invalid value 'motrctl'");
    expect_config_error(yaml, "(device 'motorctl0')");
}

TEST(ConfigParserTest, SchemaEnumeratesDeviceTypes) {
    const anolis::provider_sdk::config::Object::Member *devices = nullptr;
    for (const auto &member : provider_schema().root().spec().members) {
        if (member.key == "devices") {
            devices = &member;
        }
    }
    ASSERT_NE(devices, nullptr);
    ASSERT_NE(devices->array, nullptr);
    ASSERT_NE(devices->array->spec().item_object, nullptr);
    std::vector<std::string> types;
    for (const auto &member : devices->array->spec().item_object->spec().members) {
        if (member.key == "type" && member.field.has_value()) {
            for (const auto &value : member.field->spec().enum_values) {
                types.push_back(value.value);
            }
        }
    }
    EXPECT_EQ(types, (std::vector<std::string>{"tempctl", "motorctl", "relayio", "analogsensor"}));
}

// Each type accepts only the options it reads; anything else is refused,
// naming the device and the key, instead of being ignored.
TEST(ConfigParserTest, RejectsUnknownKeyOnTempctl) {
    expect_config_error(R"(
devices:
  - id: tempctl0
    type: tempctl
    inital_temp: 30.0
simulation:
  mode: inert
)",
                        "devices[0].inital_temp: unknown key (device 'tempctl0')");
}

TEST(ConfigParserTest, RejectsAnotherTypesOptionOnTempctl) {
    expect_config_error(R"(
devices:
  - id: tempctl0
    type: tempctl
    max_speed: 3000.0
simulation:
  mode: inert
)",
                        "devices[0].max_speed: is not valid when type is 'tempctl' (device 'tempctl0')");
}

TEST(ConfigParserTest, RejectsAnyOptionOnRelayioAndAnalogsensor) {
    expect_config_error(R"(
devices:
  - id: relayio0
    type: relayio
    relay_count: 2
simulation:
  mode: inert
)",
                        "devices[0].relay_count: unknown key (device 'relayio0')");
    expect_config_error(R"(
devices:
  - id: analogsensor0
    type: analogsensor
    initial_temp: 20.0
simulation:
  mode: inert
)",
                        "devices[0].initial_temp: is not valid when type is 'analogsensor' (device 'analogsensor0')");
}

TEST(ConfigParserTest, AcceptsEachTypesOptions) {
    const TempConfigFile config(R"(
devices:
  - id: tempctl0
    type: tempctl
    initial_temp: 25.0
    temp_range: [0.0, 100.0]
  - id: motorctl0
    type: motorctl
    max_speed: 3000.0
  - id: relayio0
    type: relayio
  - id: analogsensor0
    type: analogsensor
simulation:
  mode: inert
)");
    const ProviderConfig parsed = load_config(config.path().string());
    ASSERT_EQ(parsed.devices.size(), 4U);
    EXPECT_EQ(parsed.devices[0].config.count("temp_range"), 1U);
    EXPECT_EQ(parsed.devices[1].config.count("max_speed"), 1U);
}

// --config-schema must advertise what load_config enforces: a closed device
// item (additionalProperties: false), so external validators refuse unknown
// keys too.
TEST(ConfigParserTest, SchemaDeclaresDeviceItemsClosed) {
    for (const auto &member : provider_schema().root().spec().members) {
        if (member.key == "devices") {
            ASSERT_NE(member.array, nullptr);
            ASSERT_NE(member.array->spec().item_object, nullptr);
            EXPECT_EQ(member.array->spec().item_object->spec().openness,
                      anolis::provider_sdk::config::Openness::Closed);
        }
    }
}

TEST(ConfigParserTest, RejectsInvalidStartupPolicyValue) {
    expect_config_error(R"(
startup_policy: permissive
devices:
  - id: tempctl0
    type: tempctl
simulation:
  mode: non_interacting
  tick_rate_hz: 10.0
)",
                        "invalid value");
}

TEST(ConfigParserTest, SchemaDefaultsAgreeWithBinaryDefaults) {
    // The schema's advertised startup_policy default must be what the binary
    // does when the key is absent (a workbench form renders from the schema).
    const TempConfigFile config(R"(
simulation:
  mode: inert
)");
    const ProviderConfig parsed = load_config(config.path().string());
    EXPECT_EQ(parsed.startup_policy, StartupPolicy::Strict);

    bool checked_policy = false;
    for (const auto &member : provider_schema().root().spec().members) {
        if (member.key == "startup_policy" && member.field.has_value()) {
            ASSERT_TRUE(member.field->spec().default_string.has_value());
            EXPECT_EQ(parse_startup_policy(*member.field->spec().default_string), parsed.startup_policy);
            checked_policy = true;
        }
    }
    EXPECT_TRUE(checked_policy);
}

}  // namespace anolis_provider_sim
