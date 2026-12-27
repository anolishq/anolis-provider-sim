#!/usr/bin/env python3
"""
End-to-end tests of the faults switched on from config (`faults:`), run
against the built binary (anolis-provider-sim#198).

Covers:
- no faults: every request answered at once, Hello advertises supports_will;
- slow_device: the latency lands on the listed operation and device only;
- wedged_handler: one call blocks the executor until the session ends, or for
  hold_ms, and the provider still exits cleanly at EOF, or with the SDK's
  code after a frame the SDK refuses or a failed write;
- wedged_handler with capability will: Heartbeat replies do not wait for the
  wedged call, and the silence timer still reports a loss behind it;
- dropped_responses: the selected replies never come, the framing stays
  intact, a dropped call still runs, and a dropped heartbeat is only the one.
"""

from __future__ import annotations

import argparse
import struct
import subprocess
import sys
import tempfile
import time
from pathlib import Path
from typing import Any, Callable

from support.assertions import assert_ok
from support.env import repo_root, resolve_provider_executable
from support.framed_client import QueuedAdppClient, make_double_value
from support.proto_bootstrap import load_protocol_module

FN_SET_SETPOINT = 2  # tempctl

BASE_CONFIG = """
devices:
  - id: tempctl0
    type: tempctl
    initial_temp: 20.0
  - id: tempctl1
    type: tempctl
    initial_temp: 20.0
simulation:
  mode: inert
"""


class Provider:
    """A provider process started on BASE_CONFIG plus a `faults:` section."""

    def __init__(self, protocol: Any, exe: Path, faults_yaml: str = ""):
        self._dir = tempfile.TemporaryDirectory(prefix="psim-faults-")
        config = Path(self._dir.name) / "provider.yaml"
        config.write_text(BASE_CONFIG + faults_yaml, encoding="utf-8")
        self.client = QueuedAdppClient(protocol, exe, config)
        self.protocol = protocol
        hello = self.client.hello(client_name="config-faults-test")
        assert_ok(hello, "hello")
        self.hello = hello
        assert_ok(self.client.wait_ready(), "wait_ready")

    def call_setpoint(self, device_id: str, value: float) -> Any:
        request = self.client.new_request()
        request.call.device_id = device_id
        request.call.function_id = FN_SET_SETPOINT
        request.call.args["value"].CopyFrom(make_double_value(self.protocol, value))
        return request

    def read_setpoint(self, device_id: str) -> Any:
        request = self.client.new_request()
        request.read_signals.device_id = device_id
        request.read_signals.signal_ids.append("setpoint")
        return request

    def timed(self, request: Any, timeout: float = 10.0) -> tuple[Any, float]:
        start = time.perf_counter()
        request_id = self.client.send(request)
        response = self.client.next_response(timeout)
        elapsed = time.perf_counter() - start
        assert response is not None, f"no reply to request {request_id} within {timeout} s"
        assert response.request_id == request_id, f"reply to {response.request_id}, expected {request_id}"
        return response, elapsed

    def end_input(self, timeout: float = 10.0) -> int:
        """Close stdin and return the exit code."""
        stdin = self.client.process.stdin
        assert stdin is not None
        stdin.close()
        return self.client.process.wait(timeout=timeout)

    def close(self) -> None:
        self.client.close()
        self._dir.cleanup()


def setpoint_of(response: Any) -> float:
    values = {v.signal_id: v.value.double_value for v in response.read_signals.values}
    return float(values["setpoint"])


def test_no_faults(p: Provider) -> None:
    assert p.hello.hello.metadata.get("supports_will") == "true", dict(p.hello.hello.metadata)
    for _ in range(5):
        resp, elapsed = p.timed(p.call_setpoint("tempctl0", 70.0))
        assert_ok(resp, "call")
        assert elapsed < 1.0, f"call took {elapsed:.3f} s with no faults"
        resp, elapsed = p.timed(p.read_setpoint("tempctl0"))
        assert_ok(resp, "read")
        assert elapsed < 1.0, f"read took {elapsed:.3f} s with no faults"
    assert_ok(p.client.set_will_observe(1, 60_000), "set_will")
    resp, _ = p.timed(p.client.heartbeat_request())
    assert_ok(resp, "heartbeat")
    assert p.end_input() == 0


def test_slow_device(p: Provider) -> None:
    resp, elapsed = p.timed(p.call_setpoint("tempctl0", 70.0))
    assert_ok(resp, "slow call")
    # 400 ms of latency, measured from another process: Windows has measured
    # 0.390 s here, so the bound leaves slack for clock granularity while
    # staying well above the 0.3 s an unslowed call must beat.
    assert elapsed >= 0.35, f"call on the slow device took {elapsed:.3f} s, expected >= 0.35"
    resp, elapsed = p.timed(p.read_setpoint("tempctl0"))
    assert_ok(resp, "read")
    assert elapsed < 0.3, f"read took {elapsed:.3f} s; only calls are slowed"
    resp, elapsed = p.timed(p.call_setpoint("tempctl1", 70.0))
    assert_ok(resp, "other device")
    assert elapsed < 0.3, f"call on tempctl1 took {elapsed:.3f} s; only tempctl0 is slowed"


def test_wedged_until_eof(p: Provider) -> None:
    resp, _ = p.timed(p.call_setpoint("tempctl0", 70.0))  # after: 1
    assert_ok(resp, "first call")
    wedged = p.client.send(p.call_setpoint("tempctl0", 80.0))
    behind = p.client.send(p.read_setpoint("tempctl1"))
    assert p.client.next_response(timeout=1.5) is None, "a request was answered behind the wedged call"
    code = p.end_input()
    assert code == 0, f"exit code {code} after the wedge was released by EOF"
    ids = []
    while (response := p.client.next_response(timeout=2.0)) is not None:
        ids.append(response.request_id)
    assert ids == [wedged, behind], f"after EOF, replies {ids}, expected {[wedged, behind]}"


def test_wedged_for_hold(p: Provider) -> None:
    resp, elapsed = p.timed(p.read_setpoint("tempctl0"))
    assert_ok(resp, "wedged read")
    assert elapsed >= 0.7, f"wedged read took {elapsed:.3f} s, expected >= 0.7"
    resp, elapsed = p.timed(p.read_setpoint("tempctl0"))
    assert_ok(resp, "second read")
    assert elapsed < 0.3, f"second read took {elapsed:.3f} s; the wedge is spent"


def test_wedged_with_will(p: Provider) -> None:
    timeout_ms = 1000
    assert_ok(p.client.set_will_observe(1, timeout_ms), "set_will")
    wedged = p.client.send(p.call_setpoint("tempctl0", 80.0))
    time.sleep(0.2)

    # Heartbeats every 300 ms for 3 s, three timeouts long: each reply comes
    # at once, past the wedged call, and none reports a loss.
    worst = 0.0
    for _ in range(10):
        start = time.perf_counter()
        request_id = p.client.send(p.client.heartbeat_request())
        response = p.client.next_response(timeout=2.0)
        elapsed = time.perf_counter() - start
        assert response is not None, "no heartbeat reply while a handler is wedged"
        assert response.request_id == request_id, f"reply to {response.request_id}, expected heartbeat {request_id}"
        assert_ok(response, "heartbeat while wedged")
        assert not response.heartbeat.HasField("report"), f"loss reported with heartbeats flowing: {response}"
        worst = max(worst, elapsed)
        time.sleep(0.3)
    assert worst < 0.25, f"slowest heartbeat reply behind the wedged call: {worst:.3f} s"

    # Silence for twice the timeout, still wedged: the timer fires anyway.
    time.sleep(2 * timeout_ms / 1000.0)
    resp, _ = p.timed(p.client.heartbeat_request())
    assert_ok(resp, "heartbeat after silence")
    assert resp.heartbeat.HasField("report"), "no loss reported after a silence behind a wedged handler"
    assert resp.heartbeat.report.cause == p.protocol.EpisodeReport.CAUSE_HEARTBEAT_SILENCE, resp.heartbeat.report
    assert p.end_input() == 0
    response = p.client.next_response(timeout=2.0)
    assert response is not None and response.request_id == wedged, "the wedged call was not answered after EOF"
    print(f"heartbeat replies behind a wedged call: worst {worst * 1000:.1f} ms")


def _wedged_then_refused_frame(p: Provider, bad: bytes, expected_code: int) -> None:
    """A frame the SDK refuses, sent behind a wedged call, ends the session
    with the SDK's exit code; the wedge must not hold the provider open."""
    p.client.send(p.call_setpoint("tempctl0", 80.0))
    time.sleep(0.3)
    stdin = p.client.process.stdin
    assert stdin is not None
    stdin.write(bad)
    stdin.flush()
    try:
        code = p.end_input(timeout=10.0)
    except subprocess.TimeoutExpired:
        raise AssertionError("the provider hung after a refused frame behind a wedged call") from None
    assert code == expected_code, f"exit code {code}, expected {expected_code}"


def test_wedged_then_oversize_frame(p: Provider) -> None:
    _wedged_then_refused_frame(p, struct.pack("<I", 0x7FFFFFFF), 2)


def test_wedged_then_unparseable_frame(p: Provider) -> None:
    _wedged_then_refused_frame(p, struct.pack("<I", 3) + b"\xff\xff\xff", 3)


def test_dropped_calls_still_run(p: Provider) -> None:
    call = p.client.send(p.call_setpoint("tempctl0", 75.0))
    assert p.client.next_response(timeout=1.0) is None, f"the reply to call {call} was not dropped"
    resp, _ = p.timed(p.read_setpoint("tempctl0"))
    assert_ok(resp, "read after the dropped call")
    assert setpoint_of(resp) == 75.0, f"setpoint {setpoint_of(resp)}; the dropped call did not run"


def test_dropped_every_nth(p: Provider) -> None:
    resp, _ = p.timed(p.read_setpoint("tempctl0"))
    assert_ok(resp, "read 1")
    dropped = p.client.send(p.read_setpoint("tempctl0"))
    assert p.client.next_response(timeout=1.0) is None, f"read {dropped} was answered"
    resp, _ = p.timed(p.read_setpoint("tempctl0"))  # framing intact: the next reply is its own
    assert_ok(resp, "read 3")
    dropped = p.client.send(p.read_setpoint("tempctl0"))
    assert p.client.next_response(timeout=1.0) is None, f"read {dropped} was answered"
    resp, _ = p.timed(p.call_setpoint("tempctl0", 70.0))
    assert_ok(resp, "call, not listed")


def test_dropped_heartbeats(p: Provider) -> None:
    assert_ok(p.client.set_will_observe(1, 60_000), "set_will")
    resp, _ = p.timed(p.client.heartbeat_request())
    assert_ok(resp, "heartbeat 1")
    dropped = p.client.send(p.client.heartbeat_request())
    assert p.client.next_response(timeout=1.0) is None, f"heartbeat {dropped} was answered"
    resp, _ = p.timed(p.client.heartbeat_request())
    assert_ok(resp, "heartbeat 3")
    assert resp.heartbeat.regime == p.protocol.REGIME_OBSERVE


def _frame(request: Any) -> bytes:
    payload: bytes = request.SerializeToString()
    return struct.pack("<I", len(payload)) + payload


def _read_reply(stream: Any, protocol: Any) -> Any:
    header = stream.read(4)
    assert len(header) == 4, "provider stdout closed"
    body = stream.read(struct.unpack("<I", header)[0])
    response = protocol.Response()
    response.ParseFromString(body)
    return response


def test_wedged_then_write_fails(protocol: Any, exe: Path) -> None:
    """A failed write behind a wedged call ends the session with the SDK's
    exit code 5; the wedge must not hold the provider open.

    The child keeps Python's ignored SIGPIPE (restore_signals=False; ignored on
    Windows, where a write to a pipe with no reader fails anyway), so writing
    a reply to a stdout nobody reads fails instead of killing the process."""
    with tempfile.TemporaryDirectory(prefix="psim-faults-") as tmp:
        config = Path(tmp) / "provider.yaml"
        config.write_text(BASE_CONFIG + "faults:\n  wedged_handler:\n    device: tempctl0\n", encoding="utf-8")
        proc = subprocess.Popen(
            [str(exe), "--config", str(config)],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.DEVNULL,
            bufsize=0,
            restore_signals=False,
        )
        assert proc.stdin is not None and proc.stdout is not None
        try:
            ids = iter(range(1, 100))
            request = protocol.Request(request_id=next(ids))
            request.hello.protocol_version = "v1"
            request.hello.client_name = "config-faults-test"
            request.hello.client_version = "0.0.1"
            proc.stdin.write(_frame(request))
            assert_ok(_read_reply(proc.stdout, protocol), "hello")
            request = protocol.Request(request_id=next(ids))
            request.set_will.generation = 1
            request.set_will.regime = protocol.REGIME_OBSERVE
            request.set_will.heartbeat_timeout_ms = 60_000
            proc.stdin.write(_frame(request))
            assert_ok(_read_reply(proc.stdout, protocol), "set_will")
            request = protocol.Request(request_id=next(ids))
            request.call.device_id = "tempctl0"
            request.call.function_id = FN_SET_SETPOINT
            request.call.args["value"].CopyFrom(make_double_value(protocol, 80.0))
            proc.stdin.write(_frame(request))  # wedged
            time.sleep(0.3)
            proc.stdout.close()  # nobody reads the replies any more
            request = protocol.Request(request_id=next(ids))
            request.heartbeat.SetInParent()
            proc.stdin.write(_frame(request))  # its reply cannot be written
            time.sleep(0.3)
            proc.stdin.close()
            try:
                code = proc.wait(timeout=10.0)
            except subprocess.TimeoutExpired:
                raise AssertionError("the provider hung after a failed write behind a wedged call") from None
            assert code == 5, f"exit code {code}, expected 5"
        finally:
            if proc.poll() is None:
                proc.kill()
                proc.wait()


# Tests that drive the process themselves, without Provider's client.
RAW_TESTS: dict[str, Callable[[Any, Path], None]] = {
    "wedged_then_write_fails": test_wedged_then_write_fails,
}

TESTS: dict[str, tuple[str, Callable[[Provider], None]]] = {
    "no_faults": ("", test_no_faults),
    "slow_device": (
        "faults:\n  slow_device:\n    latency_ms: 400\n    device: tempctl0\n    operations: [call]\n",
        test_slow_device,
    ),
    "wedged_until_eof": (
        "faults:\n  wedged_handler:\n    device: tempctl0\n    after: 1\n",
        test_wedged_until_eof,
    ),
    "wedged_for_hold": (
        "faults:\n  wedged_handler:\n    device: tempctl0\n    operation: read\n    hold_ms: 700\n",
        test_wedged_for_hold,
    ),
    "wedged_with_will": (
        "faults:\n  wedged_handler:\n    device: tempctl0\n",
        test_wedged_with_will,
    ),
    "wedged_then_oversize_frame": (
        "faults:\n  wedged_handler:\n    device: tempctl0\n",
        test_wedged_then_oversize_frame,
    ),
    "wedged_then_unparseable_frame": (
        "faults:\n  wedged_handler:\n    device: tempctl0\n",
        test_wedged_then_unparseable_frame,
    ),
    "dropped_calls_still_run": (
        "faults:\n  dropped_responses:\n    kinds: [call]\n",
        test_dropped_calls_still_run,
    ),
    "dropped_every_nth": (
        "faults:\n  dropped_responses:\n    kinds: [read_signals]\n    every_nth: 2\n",
        test_dropped_every_nth,
    ),
    "dropped_heartbeats": (
        "faults:\n  dropped_responses:\n    kinds: [heartbeat]\n    every_nth: 2\n",
        test_dropped_heartbeats,
    ),
}


def main() -> int:
    parser = argparse.ArgumentParser(description="Config fault tests for anolis-provider-sim")
    parser.add_argument("--test", default="all", choices=["all", *TESTS, *RAW_TESTS])
    args = parser.parse_args()

    protocol = load_protocol_module()
    exe = resolve_provider_executable(repo_root())
    names = [*TESTS, *RAW_TESTS] if args.test == "all" else [args.test]

    results: list[tuple[str, bool]] = []
    for name in names:
        if name in RAW_TESTS:
            print(f"\n=== {name} ===")
            try:
                RAW_TESTS[name](protocol, exe)
                results.append((name, True))
            except Exception as exc:
                print(f"FAIL: {name} - {exc}", file=sys.stderr)
                results.append((name, False))
            continue
        faults_yaml, test_fn = TESTS[name]
        print(f"\n=== {name} ===")
        provider = None
        try:
            provider = Provider(protocol, exe, faults_yaml)
            test_fn(provider)
            results.append((name, True))
        except Exception as exc:
            print(f"FAIL: {name} - {exc}", file=sys.stderr)
            if provider is not None:
                print(provider.client.output_tail(120) or "(empty)", file=sys.stderr)
            results.append((name, False))
        finally:
            if provider is not None:
                provider.close()

    print("\nSummary:")
    for name, passed in results:
        print(f"  {'PASS' if passed else 'FAIL'}: {name}")
    return 0 if all(passed for _, passed in results) else 1


if __name__ == "__main__":
    sys.exit(main())
