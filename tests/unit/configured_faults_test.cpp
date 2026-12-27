#include "chaos/configured_faults.hpp"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <future>
#include <istream>
#include <ostream>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

namespace sim_devices {
namespace {

namespace adpp = anolis::deviceprovider::v1;
using anolis_provider_sim::DroppedResponsesFault;
using anolis_provider_sim::FaultOperation;
using anolis_provider_sim::FaultsConfig;
using anolis_provider_sim::SlowDeviceFault;
using anolis_provider_sim::WedgedHandlerFault;
using Clock = std::chrono::steady_clock;

std::string frame(const std::string &payload) {
    const auto size = static_cast<uint32_t>(payload.size());
    std::string out;
    out.push_back(static_cast<char>(size & 0xFFu));
    out.push_back(static_cast<char>((size >> 8) & 0xFFu));
    out.push_back(static_cast<char>((size >> 16) & 0xFFu));
    out.push_back(static_cast<char>((size >> 24) & 0xFFu));
    return out + payload;
}

std::string call_request(uint64_t id) {
    adpp::Request request;
    request.set_request_id(id);
    request.mutable_call()->set_device_id("tempctl0");
    return frame(request.SerializeAsString());
}

std::string heartbeat_request(uint64_t id) {
    adpp::Request request;
    request.set_request_id(id);
    request.mutable_heartbeat();
    return frame(request.SerializeAsString());
}

std::string response_frame(uint64_t id) {
    adpp::Response response;
    response.set_request_id(id);
    response.mutable_status()->set_code(adpp::Status::CODE_OK);
    return frame(response.SerializeAsString());
}

int64_t elapsed_ms(Clock::time_point start) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - start).count();
}

FaultsConfig wedge(int64_t hold_ms, int64_t after = 0) {
    FaultsConfig config;
    config.wedged_handler = WedgedHandlerFault{"tempctl0", FaultOperation::Call, after, hold_ms};
    return config;
}

// A source that holds back all but one byte, as std::cin does: in_avail() is
// 0 after each byte, so the tap takes its one-byte path.
class OneByteAtATime : public std::streambuf {
public:
    explicit OneByteAtATime(std::string bytes) : bytes_(std::move(bytes)) {}

protected:
    int_type underflow() override {
        if (next_ >= bytes_.size()) {
            return traits_type::eof();
        }
        current_ = bytes_[next_++];
        setg(&current_, &current_, &current_ + 1);
        return traits_type::to_int_type(current_);
    }

private:
    std::string bytes_;
    std::size_t next_ = 0;
    char current_ = 0;
};

// A stdout whose writes fail, as a pipe with no reader does when SIGPIPE is
// ignored: either the write itself (`fail_write`) or the flush.
class FailingSink : public std::streambuf {
public:
    explicit FailingSink(bool fail_write) : fail_write_(fail_write) {}

protected:
    std::streamsize xsputn(const char *, std::streamsize size) override { return fail_write_ ? 0 : size; }
    int_type overflow(int_type ch) override { return fail_write_ ? traits_type::eof() : ch; }
    int sync() override { return -1; }

private:
    bool fail_write_;
};

// Starts a wedged call on another thread, as the SDK's executor would run it.
std::future<void> start_wedged_call(ConfiguredFaults &faults) {
    auto blocked = std::async(std::launch::async, [&] { faults.before_device(FaultOperation::Call, "tempctl0"); });
    EXPECT_EQ(blocked.wait_for(std::chrono::milliseconds(200)), std::future_status::timeout);
    return blocked;
}

// Reads the whole stream through the tap, as the SDK's reader would.
std::string drain(std::istream &in) {
    std::string out;
    char c = 0;
    while (in.get(c)) {
        out.push_back(c);
    }
    return out;
}

}  // namespace

TEST(ConfiguredFaultsTest, NoFaultsChangeNothing) {
    ConfiguredFaults faults{FaultsConfig{}};
    EXPECT_FALSE(faults.needs_input_tap());
    EXPECT_FALSE(faults.needs_output_filter());
    const auto start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");
    faults.before_device(FaultOperation::Read, "tempctl0");
    EXPECT_LT(elapsed_ms(start), 50);
    adpp::Request request;
    request.set_request_id(1);
    request.mutable_call();
    faults.on_request(request);
    EXPECT_FALSE(faults.take_drop(1));
}

TEST(ConfiguredFaultsTest, SlowDeviceDelaysOnlyMatchingRequests) {
    FaultsConfig config;
    config.slow_device = SlowDeviceFault{120, std::string("tempctl0"), true, false};
    ConfiguredFaults faults(config);

    auto start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");
    EXPECT_GE(elapsed_ms(start), 120);

    start = Clock::now();
    faults.before_device(FaultOperation::Read, "tempctl0");   // reads not listed
    faults.before_device(FaultOperation::Call, "motorctl0");  // another device
    EXPECT_LT(elapsed_ms(start), 60);
}

TEST(ConfiguredFaultsTest, SlowDeviceWithoutADeviceSlowsEveryDevice) {
    FaultsConfig config;
    config.slow_device = SlowDeviceFault{80, std::nullopt, true, true};
    ConfiguredFaults faults(config);
    const auto start = Clock::now();
    faults.before_device(FaultOperation::Read, "motorctl0");
    faults.before_device(FaultOperation::Call, "relayio0");
    EXPECT_GE(elapsed_ms(start), 160);
}

TEST(ConfiguredFaultsTest, WedgeHoldsOneRequestForItsTime) {
    ConfiguredFaults faults(wedge(200, 1));
    auto start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");  // `after: 1` answers the first
    faults.before_device(FaultOperation::Read, "tempctl0");  // not the wedged operation
    EXPECT_LT(elapsed_ms(start), 60);

    start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");
    EXPECT_GE(elapsed_ms(start), 200);

    start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");  // spent
    EXPECT_LT(elapsed_ms(start), 60);
}

TEST(ConfiguredFaultsTest, WedgeWithoutHoldWaitsForEndOfInput) {
    ConfiguredFaults faults(wedge(0));
    EXPECT_TRUE(faults.needs_input_tap());
    auto blocked = std::async(std::launch::async, [&] { faults.before_device(FaultOperation::Call, "tempctl0"); });
    EXPECT_EQ(blocked.wait_for(std::chrono::milliseconds(300)), std::future_status::timeout);
    faults.on_input_end();
    EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready);
}

TEST(ConfiguredFaultsTest, EndOfInputCutsAHoldShort) {
    ConfiguredFaults faults(wedge(60'000));
    auto blocked = std::async(std::launch::async, [&] { faults.before_device(FaultOperation::Call, "tempctl0"); });
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    faults.on_input_end();
    EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready);
}

TEST(ConfiguredFaultsTest, DropsEveryNthRequestOfTheListedKinds) {
    FaultsConfig config;
    config.dropped_responses = DroppedResponsesFault{{"call"}, 2};
    ConfiguredFaults faults(config);
    EXPECT_TRUE(faults.needs_input_tap());
    EXPECT_TRUE(faults.needs_output_filter());

    for (uint64_t id = 1; id <= 4; ++id) {
        adpp::Request request;
        request.set_request_id(id);
        request.mutable_call();
        faults.on_request(request);
    }
    adpp::Request heartbeat;
    heartbeat.set_request_id(5);
    heartbeat.mutable_heartbeat();
    faults.on_request(heartbeat);

    EXPECT_FALSE(faults.take_drop(1));
    EXPECT_TRUE(faults.take_drop(2));
    EXPECT_FALSE(faults.take_drop(2));  // consumed
    EXPECT_FALSE(faults.take_drop(3));
    EXPECT_TRUE(faults.take_drop(4));
    EXPECT_FALSE(faults.take_drop(5));  // heartbeat not listed
}

TEST(ConfiguredFaultsTest, InputTapPassesBytesThroughAndSeesEachRequest) {
    FaultsConfig config;
    config.dropped_responses = DroppedResponsesFault{{"heartbeat"}, 1};
    config.wedged_handler = WedgedHandlerFault{"tempctl0", FaultOperation::Call, 0, 0};
    ConfiguredFaults faults(config);

    const std::string bytes = call_request(1) + heartbeat_request(2) + call_request(3) + heartbeat_request(4);
    std::istringstream source(bytes);
    FaultInputTap tap(source.rdbuf(), faults);
    std::istream in(&tap);
    EXPECT_EQ(drain(in), bytes);

    EXPECT_FALSE(faults.take_drop(1));
    EXPECT_TRUE(faults.take_drop(2));
    EXPECT_FALSE(faults.take_drop(3));
    EXPECT_TRUE(faults.take_drop(4));

    // The tap saw end of input, so a wedge no longer blocks.
    const auto start = Clock::now();
    faults.before_device(FaultOperation::Call, "tempctl0");
    EXPECT_LT(elapsed_ms(start), 60);
}

TEST(ConfiguredFaultsTest, InputTapWorksOneByteAtATime) {
    FaultsConfig config;
    config.dropped_responses = DroppedResponsesFault{{"call"}, 1};
    ConfiguredFaults faults(config);

    const std::string bytes = call_request(1) + heartbeat_request(2) + call_request(3);
    OneByteAtATime source(bytes);
    FaultInputTap tap(&source, faults);
    std::istream in(&tap);
    EXPECT_EQ(drain(in), bytes);
    EXPECT_TRUE(faults.take_drop(1));
    EXPECT_FALSE(faults.take_drop(2));
    EXPECT_TRUE(faults.take_drop(3));
}

// The SDK stops reading at a frame it refuses (exit 2 or 3) and then waits for
// the executor, so end of input never reaches the tap: the frame itself must
// release the wedge, or the provider hangs.
TEST(ConfiguredFaultsTest, AFrameTheSdkRefusesReleasesTheWedge) {
    const std::string oversize("\xff\xff\xff\x7f", 4);
    const std::string zero_length("\x00\x00\x00\x00", 4);
    const std::string unparseable = frame("\xff\xff\xff");
    for (const std::string &bad : {oversize, zero_length, unparseable}) {
        ConfiguredFaults faults(wedge(0));
        auto blocked = start_wedged_call(faults);
        // Only the bytes before the refused frame's end are read, never EOF.
        const std::string bytes = call_request(1) + bad;
        std::istringstream source(bytes);
        FaultInputTap tap(source.rdbuf(), faults);
        std::istream in(&tap);
        std::string got(bytes.size(), '\0');
        in.read(got.data(), static_cast<std::streamsize>(got.size()));
        EXPECT_EQ(got, bytes);
        EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready)
            << "refused frame of " << bad.size() << " bytes did not release the wedge";
        if (blocked.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            faults.on_input_end();  // do not leave the thread blocked
        }
    }
}

TEST(ConfiguredFaultsTest, ARefusedFrameReadOneByteAtATimeReleasesTheWedge) {
    const std::string oversize("\xff\xff\xff\x7f", 4);
    const std::string unparseable = frame("\xff\xff\xff");
    for (const std::string &bad : {oversize, unparseable}) {
        ConfiguredFaults faults(wedge(0));
        auto blocked = start_wedged_call(faults);
        const std::string bytes = call_request(1) + bad;
        OneByteAtATime source(bytes);
        FaultInputTap tap(&source, faults);
        std::istream in(&tap);
        std::string got(bytes.size(), '\0');
        in.read(got.data(), static_cast<std::streamsize>(got.size()));
        EXPECT_EQ(got, bytes);
        EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready)
            << "refused frame of " << bad.size() << " bytes did not release the wedge";
        if (blocked.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            faults.on_input_end();
        }
    }
}

// The SDK stops reading after a failed write and waits for the executor, so
// the failed write itself must release the wedge.
TEST(ConfiguredFaultsTest, AFailedWriteReleasesTheWedge) {
    for (const bool fail_write : {true, false}) {
        ConfiguredFaults faults(wedge(0));
        EXPECT_TRUE(faults.needs_output_filter());
        auto blocked = start_wedged_call(faults);
        FailingSink sink(fail_write);
        FaultOutputFilter filter(&sink, faults);
        std::ostream out(&filter);
        const std::string reply = response_frame(2);
        out.write(reply.data(), static_cast<std::streamsize>(reply.size()));
        out.flush();
        EXPECT_FALSE(out.good());
        EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready)
            << (fail_write ? "a failed write" : "a failed flush") << " did not release the wedge";
        if (blocked.wait_for(std::chrono::seconds(0)) != std::future_status::ready) {
            faults.on_input_end();
        }
    }
}

TEST(ConfiguredFaultsTest, AWedgeAloneForwardsEveryReply) {
    ConfiguredFaults faults(wedge(60'000));
    std::ostringstream sink;
    FaultOutputFilter filter(sink.rdbuf(), faults);
    std::ostream out(&filter);
    const std::string replies = response_frame(1) + response_frame(2);
    out.write(replies.data(), static_cast<std::streamsize>(replies.size()));
    out.flush();
    EXPECT_TRUE(out.good());
    EXPECT_EQ(sink.str(), replies);
}

TEST(ConfiguredFaultsTest, AValidFrameDoesNotReleaseTheWedge) {
    ConfiguredFaults faults(wedge(0));
    auto blocked = start_wedged_call(faults);
    const std::string bytes = call_request(1) + heartbeat_request(2);
    std::istringstream source(bytes);
    FaultInputTap tap(source.rdbuf(), faults);
    std::istream in(&tap);
    std::string got(bytes.size(), '\0');
    in.read(got.data(), static_cast<std::streamsize>(got.size()));
    EXPECT_EQ(blocked.wait_for(std::chrono::milliseconds(200)), std::future_status::timeout);
    faults.on_input_end();
    EXPECT_EQ(blocked.wait_for(std::chrono::seconds(5)), std::future_status::ready);
}

TEST(ConfiguredFaultsTest, OutputFilterDropsWholeFramesOnly) {
    FaultsConfig config;
    config.dropped_responses = DroppedResponsesFault{{"call"}, 2};
    ConfiguredFaults faults(config);
    for (uint64_t id = 1; id <= 3; ++id) {
        adpp::Request request;
        request.set_request_id(id);
        request.mutable_call();
        faults.on_request(request);
    }

    std::ostringstream sink;
    FaultOutputFilter filter(sink.rdbuf(), faults);
    std::ostream out(&filter);
    // Written a byte at a time and in pieces, as a frame may arrive.
    const std::string first = response_frame(1);
    for (const char c : first) {
        out.put(c);
    }
    const std::string second = response_frame(2);
    const std::string third = response_frame(3);
    const std::string rest = second + third;
    out.write(rest.data(), 3);
    out.write(rest.data() + 3, static_cast<std::streamsize>(rest.size() - 3));
    out.flush();
    EXPECT_TRUE(out.good());
    EXPECT_EQ(sink.str(), first + third);
}

}  // namespace sim_devices
