#include "chaos/configured_faults.hpp"

#include <algorithm>
#include <chrono>
#include <format>
#include <thread>
#include <utility>

#include "anolis/provider_sdk/transport.hpp"
#include "logging/logger.hpp"

namespace sim_devices {

namespace adpp = anolis::deviceprovider::v1;
using anolis_provider_sim::FaultOperation;

namespace {

constexpr std::size_t kHeaderBytes = 4;

uint32_t frame_length(const std::string &bytes) {
    return static_cast<uint32_t>(static_cast<unsigned char>(bytes[0])) |
           (static_cast<uint32_t>(static_cast<unsigned char>(bytes[1])) << 8) |
           (static_cast<uint32_t>(static_cast<unsigned char>(bytes[2])) << 16) |
           (static_cast<uint32_t>(static_cast<unsigned char>(bytes[3])) << 24);
}

const char *operation_name(FaultOperation operation) { return operation == FaultOperation::Read ? "read" : "call"; }

}  // namespace

std::string request_kind(const adpp::Request &request) {
    if (request.has_hello()) {
        return "hello";
    }
    if (request.has_wait_ready()) {
        return "wait_ready";
    }
    if (request.has_list_devices()) {
        return "list_devices";
    }
    if (request.has_describe_device()) {
        return "describe_device";
    }
    if (request.has_read_signals()) {
        return "read_signals";
    }
    if (request.has_call()) {
        return "call";
    }
    if (request.has_get_health()) {
        return "get_health";
    }
    if (request.has_set_will()) {
        return "set_will";
    }
    if (request.has_heartbeat()) {
        return "heartbeat";
    }
    return {};
}

ConfiguredFaults::ConfiguredFaults(anolis_provider_sim::FaultsConfig config) : config_(std::move(config)) {}

bool ConfiguredFaults::needs_input_tap() const {
    return config_.wedged_handler.has_value() || config_.dropped_responses.has_value();
}

// A wedge needs the filter too: a failed write must release it (see
// FaultOutputFilter::fail).
bool ConfiguredFaults::needs_output_filter() const {
    return config_.wedged_handler.has_value() || config_.dropped_responses.has_value();
}

void ConfiguredFaults::before_device(FaultOperation operation, const std::string &device_id) {
    if (const auto &slow = config_.slow_device) {
        const bool applies = (operation == FaultOperation::Read ? slow->reads : slow->calls) &&
                             (!slow->device_id || *slow->device_id == device_id);
        if (applies) {
            std::this_thread::sleep_for(std::chrono::milliseconds(slow->latency_ms));
        }
    }

    const auto &wedge = config_.wedged_handler;
    if (!wedge || wedge->operation != operation || wedge->device_id != device_id) {
        return;
    }
    std::unique_lock<std::mutex> lock(mutex_);
    if (wedge_spent_ || wedge_seen_++ < wedge->after) {
        return;
    }
    wedge_spent_ = true;
    PSIM_LOG_WARN("Faults", std::format("wedged handler: {} on {} blocks {}", operation_name(operation), device_id,
                                        wedge->hold_ms == 0 ? std::string("until the session ends")
                                                            : std::format("for {} ms", wedge->hold_ms)));
    const auto released = [this] { return input_ended_; };
    if (wedge->hold_ms == 0) {
        released_cv_.wait(lock, released);
    } else {
        released_cv_.wait_for(lock, std::chrono::milliseconds(wedge->hold_ms), released);
    }
    PSIM_LOG_WARN("Faults", std::format("wedged handler: {} on {} released", operation_name(operation), device_id));
}

void ConfiguredFaults::on_request(const adpp::Request &request) {
    const auto &dropped = config_.dropped_responses;
    if (!dropped) {
        return;
    }
    const std::string kind = request_kind(request);
    if (std::find(dropped->kinds.begin(), dropped->kinds.end(), kind) == dropped->kinds.end()) {
        return;
    }
    const std::lock_guard<std::mutex> lock(mutex_);
    if (++drop_seen_ % static_cast<uint64_t>(dropped->every_nth) == 0) {
        ++pending_drops_[request.request_id()];
    }
}

void ConfiguredFaults::on_input_end() {
    {
        const std::lock_guard<std::mutex> lock(mutex_);
        input_ended_ = true;
    }
    released_cv_.notify_all();
}

bool ConfiguredFaults::take_drop(uint64_t request_id) {
    const std::lock_guard<std::mutex> lock(mutex_);
    const auto it = pending_drops_.find(request_id);
    if (it == pending_drops_.end()) {
        return false;
    }
    if (--it->second == 0) {
        pending_drops_.erase(it);
    }
    return true;
}

FaultInputTap::FaultInputTap(std::streambuf *source, ConfiguredFaults &faults)
    : source_(source), faults_(faults), buffer_(4096) {}

FaultInputTap::int_type FaultInputTap::underflow() {
    if (gptr() < egptr()) {
        return traits_type::to_int_type(*gptr());
    }
    if (ended_) {
        return traits_type::eof();
    }
    // One byte blocks until the pipe has data; the rest is only what the
    // source already holds, so this never waits for bytes that may not come.
    const int_type first = source_->sbumpc();
    if (traits_type::eq_int_type(first, traits_type::eof())) {
        ended_ = true;
        faults_.on_input_end();
        return traits_type::eof();
    }
    buffer_[0] = traits_type::to_char_type(first);
    std::size_t count = 1;
    const std::streamsize available = source_->in_avail();
    if (available > 0) {
        const auto want = std::min<std::streamsize>(available, static_cast<std::streamsize>(buffer_.size() - 1));
        count += static_cast<std::size_t>(source_->sgetn(buffer_.data() + 1, want));
    }
    scan(buffer_.data(), count);
    setg(buffer_.data(), buffer_.data(), buffer_.data() + count);
    return traits_type::to_int_type(buffer_[0]);
}

// The SDK ends the session on a frame it cannot read (exit 2 or 3) and then
// waits for the executor; it reads no more input, so end of input would
// never reach this tap. Release the wedge here as at end of input.
void FaultInputTap::end_session() {
    scanning_ = false;
    faults_.on_input_end();
}

void FaultInputTap::scan(const char *data, std::size_t size) {
    while (scanning_ && size > 0) {
        const std::size_t need = frame_.size() < kHeaderBytes ? kHeaderBytes - frame_.size()
                                                              : kHeaderBytes + frame_length(frame_) - frame_.size();
        const std::size_t take = std::min(need, size);
        frame_.append(data, take);
        data += take;
        size -= take;
        if (frame_.size() < kHeaderBytes) {
            continue;
        }
        const uint32_t length = frame_length(frame_);
        // Checked as soon as the header is complete: the SDK refuses it then,
        // and may read nothing after it.
        if (length == 0 || length > anolis::provider_sdk::transport::kMaxFrameBytes) {
            end_session();  // the SDK refuses this frame and stops reading
            return;
        }
        if (frame_.size() == kHeaderBytes + length) {
            adpp::Request request;
            if (!request.ParseFromArray(frame_.data() + kHeaderBytes, static_cast<int>(length))) {
                end_session();  // the SDK refuses this frame and stops reading
                return;
            }
            faults_.on_request(request);
            frame_.clear();
        }
    }
}

FaultOutputFilter::FaultOutputFilter(std::streambuf *sink, ConfiguredFaults &faults) : sink_(sink), faults_(faults) {}

FaultOutputFilter::int_type FaultOutputFilter::overflow(int_type ch) {
    if (traits_type::eq_int_type(ch, traits_type::eof())) {
        return traits_type::not_eof(ch);
    }
    pending_.push_back(traits_type::to_char_type(ch));
    return drain() ? ch : traits_type::eof();
}

std::streamsize FaultOutputFilter::xsputn(const char *data, std::streamsize size) {
    pending_.append(data, static_cast<std::size_t>(size));
    return drain() ? size : 0;
}

int FaultOutputFilter::sync() {
    if (failed_) {
        return -1;
    }
    if (sink_->pubsync() != 0) {
        fail();
        return -1;
    }
    return 0;
}

// After a failed write the SDK stops reading and waits for the executor, so
// end of input would never reach the input tap. Release the wedge here.
void FaultOutputFilter::fail() {
    failed_ = true;
    faults_.on_input_end();
}

bool FaultOutputFilter::drain() {
    while (!failed_ && pending_.size() >= kHeaderBytes) {
        const std::size_t total = kHeaderBytes + frame_length(pending_);
        if (pending_.size() < total) {
            break;
        }
        adpp::Response response;
        const bool parsed =
            response.ParseFromArray(pending_.data() + kHeaderBytes, static_cast<int>(total - kHeaderBytes));
        if (parsed && faults_.take_drop(response.request_id())) {
            PSIM_LOG_WARN("Faults", std::format("dropped response: request_id={} status={}", response.request_id(),
                                                static_cast<int>(response.status().code())));
        } else if (sink_->sputn(pending_.data(), static_cast<std::streamsize>(total)) !=
                   static_cast<std::streamsize>(total)) {
            fail();
        }
        pending_.erase(0, total);
    }
    return !failed_;
}

}  // namespace sim_devices
