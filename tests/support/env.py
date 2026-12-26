"""Environment and path helpers for provider-sim test scripts."""

from __future__ import annotations

import os
import socket
import sys
import tempfile
from pathlib import Path


def repo_root() -> Path:
    """Return repository root path."""
    return Path(__file__).resolve().parents[2]


def resolve_provider_executable(root: Path | None = None) -> Path:
    """Resolve provider executable path from env var or common build locations."""
    root = root or repo_root()

    env_path = os.environ.get("ANOLIS_PROVIDER_SIM_EXE")
    if env_path:
        candidate = Path(env_path)
        if not candidate.is_absolute():
            candidate = root / candidate
        if candidate.exists():
            return candidate.resolve()
        raise FileNotFoundError(f"ANOLIS_PROVIDER_SIM_EXE points to missing file: {candidate}")

    candidates = [
        root / "build" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "Debug" / "anolis-provider-sim.exe",
        root / "build" / "anolis-provider-sim",
        root / "build-tsan" / "anolis-provider-sim",
        root / "build" / "dev-release" / "anolis-provider-sim",
        root / "build" / "dev-debug" / "anolis-provider-sim",
        root / "build" / "dev-release-fluxgraph" / "anolis-provider-sim",
        root / "build" / "dev-windows-release" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "dev-windows-debug" / "Debug" / "anolis-provider-sim.exe",
        root / "build" / "dev-windows-release-fluxgraph" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "ci-linux-release" / "anolis-provider-sim",
        root / "build" / "ci-linux-release-strict" / "anolis-provider-sim",
        root / "build" / "ci-windows-release" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "ci-windows-release-strict" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "ci-linux-release-fluxgraph" / "anolis-provider-sim",
        root / "build" / "ci-linux-release-fluxgraph-strict" / "anolis-provider-sim",
    ]
    for candidate in candidates:
        if candidate.exists():
            return candidate.resolve()

    candidate_text = "\n".join(f"  - {path}" for path in candidates)
    raise FileNotFoundError("Could not find anolis-provider-sim executable. Checked:\n" + candidate_text)


def resolve_fluxgraph_provider_executable(root: Path | None = None) -> Path:
    """Resolve a FluxGraph-enabled provider executable for sim-mode workflows."""
    root = root or repo_root()

    env_path = os.environ.get("ANOLIS_PROVIDER_SIM_EXE")
    if env_path:
        candidate = Path(env_path)
        if not candidate.is_absolute():
            candidate = root / candidate
        if candidate.exists():
            return candidate.resolve()
        raise FileNotFoundError(f"ANOLIS_PROVIDER_SIM_EXE points to missing file: {candidate}")

    candidates = [
        root / "build" / "dev-release-fluxgraph" / "anolis-provider-sim",
        root / "build" / "dev-windows-release-fluxgraph" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "ci-linux-release-fluxgraph" / "anolis-provider-sim",
        root / "build" / "ci-linux-release-fluxgraph-strict" / "anolis-provider-sim",
        root / "build" / "ci-windows-release-fluxgraph" / "Release" / "anolis-provider-sim.exe",
        root / "build" / "ci-windows-release-fluxgraph-strict" / "Release" / "anolis-provider-sim.exe",
    ]
    for candidate in candidates:
        if candidate.exists():
            return candidate.resolve()

    candidate_text = "\n".join(f"  - {path}" for path in candidates)
    raise FileNotFoundError(
        "Could not find FluxGraph-enabled anolis-provider-sim executable. Checked:\n"
        + candidate_text
        + "\nBuild provider-sim with FluxGraph enabled or set ANOLIS_PROVIDER_SIM_EXE."
    )


def resolve_fluxgraph_server(root: Path | None = None) -> Path:
    """Resolve FluxGraph server executable path."""
    root = root or repo_root()

    env_path = os.environ.get("FLUXGRAPH_SERVER_EXE")
    if env_path:
        candidate = Path(env_path)
        if not candidate.is_absolute():
            candidate = root / candidate
        if candidate.exists():
            return candidate.resolve()
        raise FileNotFoundError(f"FLUXGRAPH_SERVER_EXE points to missing file: {candidate}")

    fluxgraph_root_env = os.environ.get("FLUXGRAPH_DIR")
    if fluxgraph_root_env:
        fluxgraph_root = Path(fluxgraph_root_env)
        if not fluxgraph_root.is_absolute():
            fluxgraph_root = root / fluxgraph_root
        fluxgraph_root = fluxgraph_root.resolve()
    else:
        fluxgraph_root = (root.parent / "fluxgraph").resolve()

    names = ["fluxgraph-server.exe", "fluxgraph-server"]
    build_dirs = [
        # Current FluxGraph presets
        "build-windows-server/server/Release",
        "build-windows-server/server/Debug",
        "build-windows-server/server",
        "build-windows-server-release/server/Release",
        "build-windows-server-release/server/Debug",
        "build-windows-server-release/server",
        # Legacy/alternate directories
        "build-release-server/server/Release",
        "build-release-server/server/Debug",
        "build-release-server/server",
        "build-server/server/Release",
        "build-server/server/Debug",
        "build-server/server",
        "build/server/Release",
        "build/server/Debug",
        "build/server",
    ]

    candidates: list[Path] = []
    seen: set[Path] = set()
    for build_dir in build_dirs:
        for name in names:
            candidate = fluxgraph_root / build_dir / name
            if candidate not in seen:
                candidates.append(candidate)
                seen.add(candidate)

    # Final fallback for future preset/output layout changes.
    for pattern in ("build*/server/**/fluxgraph-server.exe", "build*/server/**/fluxgraph-server"):
        for candidate in sorted(fluxgraph_root.glob(pattern)):
            if candidate not in seen:
                candidates.append(candidate)
                seen.add(candidate)

    for candidate in candidates:
        if candidate.exists():
            return candidate.resolve()

    # FluxGraph's default presets build no server; these presets do.
    if sys.platform == "win32":
        build_hint = ".\\scripts\\build.ps1 -Preset dev-windows-server"
    else:
        build_hint = "cmake --preset ci-linux-release-server && cmake --build --preset ci-linux-release-server"
    candidate_text = "\n".join(f"  - {path}" for path in candidates)
    raise FileNotFoundError(
        "Could not find fluxgraph-server executable. Checked:\n"
        + candidate_text
        + f"\nBuild the FluxGraph server in {fluxgraph_root}: {build_hint}"
        + "\nor set FLUXGRAPH_SERVER_EXE to the server binary, or FLUXGRAPH_DIR to a FluxGraph checkout."
    )


def resolve_config_path(path: str | Path, root: Path | None = None) -> Path:
    """Resolve config path to an absolute file path."""
    root = root or repo_root()
    candidate = Path(path)
    if not candidate.is_absolute():
        candidate = root / candidate
    return candidate.resolve()


# Port locks taken by find_free_port, held until this process exits.
_port_locks: list[int] = []


def _lock_port(port: int) -> int | None:
    """Take a non-blocking lock on a per-port file; return its fd, or None if another process holds it."""
    path = Path(tempfile.gettempdir()) / f"anolis-provider-sim-port-{port}.lock"
    try:
        fd = os.open(path, os.O_RDWR | os.O_CREAT, 0o666)
    except OSError:
        return None
    try:
        if sys.platform == "win32":
            import msvcrt

            msvcrt.locking(fd, msvcrt.LK_NBLCK, 1)
        else:
            import fcntl

            fcntl.flock(fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        os.close(fd)
        return None
    return fd


def find_free_port(start: int = 50051, max_tries: int = 10) -> int:
    """Find a free localhost TCP port in a bounded range and reserve it for this process.

    fluxgraph-server binds its port only after this returns and refuses --port 0,
    so a closed probe alone lets two concurrent runs pick the same port. Each port
    is therefore also locked through a file in the temp directory, held until this
    process exits: a second run that shares the temp directory skips it even
    before the first run's server binds.
    The probe still catches a port some other program is listening on.
    """
    for port in range(start, start + max_tries):
        fd = _lock_port(port)
        if fd is None:
            continue
        with socket.socket(socket.AF_INET, socket.SOCK_STREAM) as sock:
            # On Linux SO_REUSEADDR lets the probe pass a port in TIME_WAIT,
            # which fluxgraph-server can bind; on Windows it would let the
            # probe bind a port in use, so it is left off there.
            if sys.platform != "win32":
                sock.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
            try:
                sock.bind(("127.0.0.1", port))
            except OSError:
                os.close(fd)
                continue
        _port_locks.append(fd)
        return port
    raise RuntimeError(f"No free ports in range [{start}, {start + max_tries - 1}]")
