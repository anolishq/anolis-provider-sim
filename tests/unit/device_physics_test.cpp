#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "devices/analogsensor/analogsensor_device.hpp"
#include "devices/common/device_manager.hpp"
#include "devices/common/signal_registry.hpp"
#include "devices/tempctl/tempctl_device.hpp"

// The device modules read the provider's signal registry through this pointer,
// which device_manager.cpp defines; tests that need it install one.
namespace sim_devices {
sim_coordination::SignalRegistry *g_signal_registry = nullptr;
}  // namespace sim_devices

namespace {

using anolis::deviceprovider::v1::Status;
using anolis::deviceprovider::v1::Value;
using anolis::deviceprovider::v1::ValueType;

namespace tempctl = sim_devices::tempctl;
namespace analogsensor = sim_devices::analogsensor;

Value str_value(const std::string &s) {
    Value v;
    v.set_type(ValueType::VALUE_TYPE_STRING);
    v.set_string_value(s);
    return v;
}

Value double_value(double d) {
    Value v;
    v.set_type(ValueType::VALUE_TYPE_DOUBLE);
    v.set_double_value(d);
    return v;
}

Value int_value(int64_t i) {
    Value v;
    v.set_type(ValueType::VALUE_TYPE_INT64);
    v.set_int64_value(i);
    return v;
}

Value bool_value(bool b) {
    Value v;
    v.set_type(ValueType::VALUE_TYPE_BOOL);
    v.set_bool_value(b);
    return v;
}

Value read_one(const std::vector<sim_devices::SignalValue> &values, const std::string &id) {
    for (const auto &sv : values) {
        if (sv.signal_id() == id) {
            return sv.value();
        }
    }
    ADD_FAILURE() << "signal " << id << " not read";
    return Value{};
}

double tc1(const std::string &dev) {
    return read_one(tempctl::read_signals(dev, {"tc1_temp"}), "tc1_temp").double_value();
}

// The registry as initialize_physics sets it up under simulation.mode:
// non_interacting: nothing is physics-driven, so a read falls through to the
// device's own signal, here tempctl's.
class LocalRegistry {
public:
    LocalRegistry() {
        registry_.set_device_reader([](const std::string &path) -> std::optional<double> {
            const auto slash = path.find('/');
            const auto values = tempctl::read_signals(path.substr(0, slash), {path.substr(slash + 1)});
            if (values.empty() || values[0].value().type() != ValueType::VALUE_TYPE_DOUBLE) {
                return std::nullopt;
            }
            return values[0].value().double_value();
        });
        sim_devices::g_signal_registry = &registry_;
    }
    ~LocalRegistry() { sim_devices::g_signal_registry = nullptr; }
    LocalRegistry(const LocalRegistry &) = delete;
    LocalRegistry &operator=(const LocalRegistry &) = delete;

private:
    sim_coordination::SignalRegistry registry_;
};

bool relay(const std::string &dev, int index) {
    const std::string id = "relay" + std::to_string(index) + "_state";
    return read_one(tempctl::read_signals(dev, {id}), id).bool_value();
}

// One provider tick in non_interacting mode: control, then physics.
void tick_tempctl(const std::string &dev, double dt) {
    tempctl::update_control(dev);
    tempctl::update_physics(dev, dt);
}

void set_mode(const std::string &dev, const std::string &mode) {
    ASSERT_EQ(tempctl::call_function(dev, 1, {{"mode", str_value(mode)}}).code, Status::CODE_OK);
}

void set_setpoint(const std::string &dev, double value) {
    ASSERT_EQ(tempctl::call_function(dev, 2, {{"value", double_value(value)}}).code, Status::CODE_OK);
}

// #141: in closed loop the relays are what heat; the controller switches them
// to hold the setpoint. One relay levels off at 68 C, so above that the
// controller keeps both on until it is near the setpoint.
class TempctlHoldTest : public ::testing::TestWithParam<double> {};

TEST_P(TempctlHoldTest, ClosedLoopHoldsTheSetpointThroughTheRelays) {
    LocalRegistry registry;
    const double setpoint = GetParam();
    const std::string dev = "tempctl_hold_" + std::to_string(static_cast<int>(setpoint));
    tempctl::init(dev);
    set_mode(dev, "closed");
    set_setpoint(dev, setpoint);

    tick_tempctl(dev, 0.1);
    EXPECT_TRUE(relay(dev, 1)) << "25 C is far below the setpoint: relay 1 on";
    EXPECT_TRUE(relay(dev, 2)) << "25 C is far below the setpoint: relay 2 on";

    // 60 s is ten time constants; then the controller holds the setpoint
    // within its 2 C dead band, plus one tick of overshoot.
    for (int i = 0; i < 600; ++i) {
        tick_tempctl(dev, 0.1);
    }
    double lo = tc1(dev);
    double hi = lo;
    for (int i = 0; i < 300; ++i) {
        tick_tempctl(dev, 0.1);
        lo = std::min(lo, tc1(dev));
        hi = std::max(hi, tc1(dev));
    }
    EXPECT_GT(lo, setpoint - 3.5);
    EXPECT_LT(hi, setpoint + 3.5);
}

INSTANTIATE_TEST_SUITE_P(Setpoints, TempctlHoldTest, ::testing::Values(40.0, 60.0, 72.0, 80.0, 95.0));

TEST(TempctlPhysicsTest, ClosedLoopSetpointAboveRelayHeatingIsNotReached) {
    LocalRegistry registry;
    const std::string dev = "tempctl_unreachable";
    tempctl::init(dev);
    set_mode(dev, "closed");
    set_setpoint(dev, 230.0);
    for (int i = 0; i < 600; ++i) {
        tick_tempctl(dev, 0.1);
    }
    // Two relays heat to ambient (23 C) + 75 C at most.
    EXPECT_LT(tc1(dev), 98.5);
    EXPECT_GT(tc1(dev), 90.0);
}

// Under simulation.mode: sim, FluxGraph drives tc1_temp, and the local
// plateaus do not apply: within 10 C of the setpoint the controller stays on
// one relay, as it always did.
TEST(TempctlPhysicsTest, ExternalSimulationKeepsSingleStageNearTheSetpoint) {
    sim_coordination::SignalRegistry registry;
    struct Installed {
        explicit Installed(sim_coordination::SignalRegistry &r) { sim_devices::g_signal_registry = &r; }
        ~Installed() { sim_devices::g_signal_registry = nullptr; }
        Installed(const Installed &) = delete;
        Installed &operator=(const Installed &) = delete;
    } installed(registry);
    const std::string dev = "tempctl_external";
    tempctl::init(dev);
    set_mode(dev, "closed");
    set_setpoint(dev, 230.0);
    registry.write_signal(dev + "/tc1_temp", 225.0);  // marks it physics-driven

    tempctl::update_control(dev);
    EXPECT_TRUE(relay(dev, 1));
    EXPECT_FALSE(relay(dev, 2));
}

// #141: leaving closed loop turns the relays the controller had on off.
TEST(TempctlPhysicsTest, ClosedToOpenTurnsTheRelaysOff) {
    LocalRegistry registry;
    const std::string dev = "tempctl_mode_switch";
    tempctl::init(dev);
    set_mode(dev, "closed");
    set_setpoint(dev, 80.0);
    tick_tempctl(dev, 0.1);
    ASSERT_TRUE(relay(dev, 1));
    ASSERT_TRUE(relay(dev, 2));

    set_mode(dev, "open");
    EXPECT_FALSE(relay(dev, 1));
    EXPECT_FALSE(relay(dev, 2));

    const double before = tc1(dev);
    for (int i = 0; i < 300; ++i) {
        tick_tempctl(dev, 0.1);
    }
    EXPECT_LE(tc1(dev), before) << "with the relays off the card cools toward ambient";
}

TEST(TempctlPhysicsTest, OpenToOpenKeepsHostRelays) {
    const std::string dev = "tempctl_open_open";
    tempctl::init(dev);
    ASSERT_EQ(tempctl::call_function(dev, 3, {{"relay_index", int_value(1)}, {"state", bool_value(true)}}).code,
              Status::CODE_OK);
    set_mode(dev, "open");
    EXPECT_TRUE(relay(dev, 1)) << "only a closed -> open switch clears the relays";
}

std::string quality(const std::string &dev) {
    return read_one(analogsensor::read_signals(dev, {"sensor_quality"}), "sensor_quality").string_value();
}

void inject_noise(const std::string &dev, bool enabled) {
    ASSERT_EQ(analogsensor::call_function(dev, 2, {{"enabled", bool_value(enabled)}}).code, Status::CODE_OK);
}

// #141: the quality timer runs only while noise is enabled, so noise turned on
// after a long uptime still takes 30 s to degrade quality.
TEST(AnalogsensorPhysicsTest, QualityTimerStartsWhenNoiseIsEnabled) {
    const std::string dev = "analog_timer";
    analogsensor::init(dev);
    for (int i = 0; i < 1200; ++i) {
        analogsensor::update_physics(dev, 0.1);  // 120 s with noise off
    }
    inject_noise(dev, true);
    analogsensor::update_physics(dev, 0.1);
    analogsensor::update_physics(dev, 0.1);
    EXPECT_EQ(quality(dev), "GOOD");

    for (int i = 0; i < 300; ++i) {
        analogsensor::update_physics(dev, 0.1);
    }
    EXPECT_EQ(quality(dev), "NOISY");
}

double mean_voltage(const std::string &dev, const std::string &id) {
    double sum = 0.0;
    const int n = 400;
    for (int i = 0; i < n; ++i) {
        sum += read_one(analogsensor::read_signals(dev, {id}), id).double_value();
    }
    return sum / n;
}

// #141: calibrate_channel zeroes only the channel it names.
TEST(AnalogsensorPhysicsTest, CalibrateChannelResetsOnlyThatChannel) {
    const std::string dev = "analog_calibrate";
    analogsensor::init(dev);
    inject_noise(dev, true);
    for (int i = 0; i < 250; ++i) {
        analogsensor::update_physics(dev, 0.1);  // 25 s: 50 mV drift, still GOOD
    }
    ASSERT_EQ(quality(dev), "GOOD");

    ASSERT_EQ(analogsensor::call_function(dev, 1, {{"channel", int_value(2)}}).code, Status::CODE_OK);

    // Base values are 2.5 V and 5.0 V; noise is 10 mV, so a 400-read mean
    // separates a 50 mV drift cleanly.
    EXPECT_NEAR(mean_voltage(dev, "voltage_ch1"), 2.55, 0.01);
    EXPECT_NEAR(mean_voltage(dev, "voltage_ch2"), 5.00, 0.01);
}

}  // namespace
