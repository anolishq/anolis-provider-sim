#include "local_engine.hpp"

#include <algorithm>

#include "devices/common/device_adapter.hpp"
#include "devices/common/device_factory.hpp"

namespace sim_engine {

void LocalEngine::initialize(const std::string &) { last_update_ = std::chrono::steady_clock::now(); }

void LocalEngine::register_devices(const std::vector<std::string> &) {
    // No explicit registration required for local engine.
}

TickResult LocalEngine::tick(const std::map<std::string, double> &) {
    const auto now = std::chrono::steady_clock::now();
    std::chrono::duration<double> elapsed = now - last_update_;
    double dt = elapsed.count();
    if (dt <= 0.0) {
        return TickResult{false, {}, {}};
    }

    dt = std::min(dt, 0.25);
    last_update_ = now;

    // main loads the config, which --config makes required, before physics
    // starts, so the registry is always the device list here.
    for (const auto &dev : anolis_provider_sim::DeviceFactory::get_registered_devices()) {
        if (const auto type = sim_devices::sim_device_type_from_string(dev.type)) {
            sim_devices::adapter_for(*type).update_physics(dev.id, dt);
        }
    }
    return TickResult{true, {}, {}};
}

}  // namespace sim_engine
