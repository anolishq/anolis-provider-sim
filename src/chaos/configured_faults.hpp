#pragma once

/**
 * @file configured_faults.hpp
 * @brief Faults switched on from config (`faults:`), for measuring how the
 * runtime sees a stalled, slow or silent provider (anolis-provider-sim#198).
 *
 * Unlike the chaos control device, which changes faults at run time through
 * ADPP calls, these are fixed at start-up, so they act on requests the
 * control device could not reach: a wedged handler blocks the SDK's one
 * device executor, and every request behind it waits.
 *
 * - wedged handler and slow device run in SimProviderRuntime::read/call, on
 *   the SDK's executor thread, before the device is touched;
 * - dropped responses are decided on the input side, when a request is read,
 *   and carried out on the output side, where the response with that
 *   request_id is discarded whole. The request still runs, so a dropped call
 *   has its effect: the runtime must treat its outcome as unknown.
 *
 * The two stream buffers are installed only when a fault needs them, so a
 * config with no `faults:` runs on std::cin and std::cout as before.
 */

#include <condition_variable>
#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <streambuf>
#include <string>
#include <vector>

#include "anolis/deviceprovider/v1/envelope.pb.h"
#include "config.hpp"

namespace sim_devices {

/** @brief The Request oneof member name ("call", "heartbeat", ...), or empty. */
std::string request_kind(const anolis::deviceprovider::v1::Request &request);

class ConfiguredFaults {
public:
    explicit ConfiguredFaults(anolis_provider_sim::FaultsConfig config);

    const anolis_provider_sim::FaultsConfig &config() const { return config_; }

    /** @brief Whether an input or output stream buffer is needed. */
    bool needs_input_tap() const;
    bool needs_output_filter() const;

    /**
     * @brief Applies the wedge and the latency to one read or call, on the
     * executor thread, before the device is touched. Blocks while wedged.
     */
    void before_device(anolis_provider_sim::FaultOperation operation, const std::string &device_id);

    /** @brief Called by the input tap for each request read (reader thread). */
    void on_request(const anolis::deviceprovider::v1::Request &request);

    /** @brief Called by the input tap at end of input or on a frame the SDK
     * refuses, and by the output filter on a failed write: each ends the
     * session, so it releases a wedge. */
    void on_input_end();

    /** @brief Consumes one pending drop for this request_id (writer side). */
    bool take_drop(uint64_t request_id);

private:
    anolis_provider_sim::FaultsConfig config_;

    std::mutex mutex_;
    std::condition_variable released_cv_;
    bool input_ended_ = false;
    int64_t wedge_seen_ = 0;  // matching requests that reached before_device
    bool wedge_spent_ = false;
    uint64_t drop_seen_ = 0;  // requests of the listed kinds read so far
    std::map<uint64_t, int> pending_drops_;
};

/**
 * @brief Input stream buffer over the provider's stdin: passes every byte
 * through, parses the length-prefixed request frames it carries for
 * ConfiguredFaults::on_request, and reports end of input, or a frame the SDK
 * will refuse, which ends the session as surely.
 *
 * It never reads ahead of what the source has already buffered, so a reader
 * blocked on it is blocked on the pipe, as with std::cin.
 */
class FaultInputTap : public std::streambuf {
public:
    FaultInputTap(std::streambuf *source, ConfiguredFaults &faults);

protected:
    int_type underflow() override;

private:
    void scan(const char *data, std::size_t size);
    void end_session();

    std::streambuf *source_;
    ConfiguredFaults &faults_;
    std::vector<char> buffer_;
    std::string frame_;     // the frame being assembled: header, then payload
    bool scanning_ = true;  // false after a frame the SDK will refuse anyway
    bool ended_ = false;
};

/**
 * @brief Output stream buffer over the provider's stdout: holds each
 * response frame until it is complete, then forwards it whole or drops it
 * whole, so the framing the runtime sees stays intact. A failed write to the
 * sink releases a wedge. Installed for dropped_responses and for a wedge.
 *
 * The SDK serializes its writes, so the buffer is used by one thread at a
 * time.
 */
class FaultOutputFilter : public std::streambuf {
public:
    FaultOutputFilter(std::streambuf *sink, ConfiguredFaults &faults);

protected:
    int_type overflow(int_type ch) override;
    std::streamsize xsputn(const char *data, std::streamsize size) override;
    int sync() override;

private:
    bool drain();
    void fail();

    std::streambuf *sink_;
    ConfiguredFaults &faults_;
    std::string pending_;
    bool failed_ = false;
};

}  // namespace sim_devices
