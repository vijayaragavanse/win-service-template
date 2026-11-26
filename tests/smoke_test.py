#!/usr/bin/env python3
"""End-to-end smoke test for winsvc.exe against the real Service Control Manager.

Installs the service, drives it through its lifecycle (including negative
cases, a slow stop and a crash with automatic recovery) and uninstalls it.

Requirements:
  * Windows, Python 3.8+, no third-party packages.
  * An ELEVATED prompt ("Run as administrator"): install/start/stop need it.
  * A build with test hooks enabled (the default), e.g.
        cmake --preset vs2022-x64 && cmake --build --preset debug

Usage:
  python tests/smoke_test.py [--exe PATH] [--skip-recovery] [--keep]

Exit code 0 = all checks passed.
"""

from __future__ import annotations

import argparse
import ctypes
import re
import subprocess
import sys
import time
from pathlib import Path

SERVICE = "WinSvcTemplate"
LOG_FILE = Path(r"C:\ProgramData\WinSvcTemplate\logs\winsvc.log")
DEFAULT_EXE = Path(__file__).resolve().parent.parent / "build" / "vs2022-x64" / "Debug" / "winsvc.exe"

# Win32 error codes the CLI returns as its exit code.
OK = 0
ERROR_INVALID_PARAMETER = 87
ERROR_SERVICE_ALREADY_RUNNING = 1056
ERROR_SERVICE_DOES_NOT_EXIST = 1060
ERROR_SERVICE_NOT_ACTIVE = 1062
ERROR_FAILED_SERVICE_CONTROLLER_CONNECT = 1063
ERROR_SERVICE_EXISTS = 1073


class SmokeTest:
    def __init__(self, exe: Path) -> None:
        self.exe = exe
        self.passed = 0
        self.failed: list[str] = []

    # ------------------------------------------------------------------ helpers
    def run(self, *args: str, timeout: float = 120) -> subprocess.CompletedProcess[str]:
        return subprocess.run(
            [str(self.exe), *args], capture_output=True, text=True, timeout=timeout, check=False
        )

    def check(self, name: str, condition: bool, detail: str = "") -> bool:
        if condition:
            self.passed += 1
            print(f"  PASS  {name}")
        else:
            self.failed.append(name)
            print(f"  FAIL  {name}" + (f"\n        {detail}" if detail else ""))
        return condition

    def expect_exit(self, name: str, expected: int, *args: str) -> subprocess.CompletedProcess[str]:
        result = self.run(*args)
        self.check(
            f"{name} -> exit {expected}",
            result.returncode == expected,
            f"got {result.returncode}\n        stdout: {result.stdout.strip()}\n"
            f"        stderr: {result.stderr.strip()}",
        )
        return result

    def status_field(self, field: str) -> str | None:
        result = self.run("status")
        if result.returncode != OK:
            return None
        match = re.search(rf"^{re.escape(field)}:\s+(.*)$", result.stdout, re.MULTILINE)
        return match.group(1).strip() if match else None

    def wait_for_state(self, state: str, timeout: float) -> bool:
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            if self.status_field("State") == state:
                return True
            time.sleep(0.5)
        return False

    @staticmethod
    def log_text() -> str:
        try:
            return LOG_FILE.read_text(encoding="utf-8", errors="replace")
        except OSError:
            return ""

    @staticmethod
    def recent_events(count: int = 20) -> str:
        query = f"*[System[Provider[@Name='{SERVICE}']]]"
        result = subprocess.run(
            ["wevtutil", "qe", "Application", f"/q:{query}", f"/c:{count}", "/rd:true", "/f:text"],
            capture_output=True, text=True, check=False,
        )
        return result.stdout

    # -------------------------------------------------------------------- steps
    def cleanup(self) -> None:
        """Remove leftovers from an earlier, interrupted run."""
        if self.run("status").returncode == OK:
            print("Removing an existing installation first...")
            self.run("uninstall")
            time.sleep(1)

    def test_cli_negative(self) -> None:
        print("\n[CLI argument validation]")
        self.expect_exit("unknown command", ERROR_INVALID_PARAMETER, "restart")
        self.expect_exit("timeout below minimum", ERROR_INVALID_PARAMETER, "install", "--preshutdown-timeout", "5")
        self.expect_exit("non-numeric timeout", ERROR_INVALID_PARAMETER, "install", "--preshutdown-timeout", "x")
        self.expect_exit("--service outside the SCM", ERROR_FAILED_SERVICE_CONTROLLER_CONNECT, "--service")

    def test_not_installed(self) -> None:
        print("\n[before install]")
        self.expect_exit("status", ERROR_SERVICE_DOES_NOT_EXIST, "status")
        self.expect_exit("start", ERROR_SERVICE_DOES_NOT_EXIST, "start")
        self.expect_exit("stop", ERROR_SERVICE_DOES_NOT_EXIST, "stop")
        self.expect_exit("uninstall", ERROR_SERVICE_DOES_NOT_EXIST, "uninstall")

    def test_install(self) -> None:
        print("\n[install]")
        self.expect_exit("install", OK, "install", "--preshutdown-timeout", "15000")
        self.expect_exit("install twice", ERROR_SERVICE_EXISTS, "install")
        self.check("state is STOPPED", self.status_field("State") == "STOPPED")
        self.check("delayed auto-start", self.status_field("Start type") == "Automatic (Delayed Start)")
        self.check("virtual account", self.status_field("Account") == rf"NT SERVICE\{SERVICE}")
        self.check("preshutdown timeout", self.status_field("Preshutdown") == "15000 ms")
        recovery = self.status_field("Recovery") or ""
        self.check("restart on failure", recovery.startswith("restart after 5000 ms"), recovery)
        binary = self.status_field("Binary") or ""
        self.check("quoted image path", binary.startswith('"') and binary.endswith("--service"), binary)

    def test_lifecycle(self) -> None:
        print("\n[start / pause / continue / stop]")
        self.expect_exit("start", OK, "start")
        self.check("state is RUNNING", self.status_field("State") == "RUNNING")
        accepts = self.status_field("Accepts") or ""
        for control in ("STOP", "PAUSE_CONTINUE", "PRESHUTDOWN", "POWEREVENT", "SESSIONCHANGE"):
            self.check(f"accepts {control}", control in accepts.split(), accepts)
        self.expect_exit("start twice", ERROR_SERVICE_ALREADY_RUNNING, "start")

        self.expect_exit("pause", OK, "pause")
        self.check("state is PAUSED", self.status_field("State") == "PAUSED")
        self.expect_exit("continue", OK, "continue")
        self.check("state is RUNNING again", self.status_field("State") == "RUNNING")

        time.sleep(6)  # let at least one heartbeat (5 s tick) happen
        self.expect_exit("stop", OK, "stop")
        self.check("state is STOPPED", self.status_field("State") == "STOPPED")
        self.expect_exit("stop twice", ERROR_SERVICE_NOT_ACTIVE, "stop")
        self.expect_exit("pause while stopped", ERROR_SERVICE_NOT_ACTIVE, "pause")

        log = self.log_text()
        for needle in ("ServiceMain:", "worker: started", "heartbeat #1", "worker: paused",
                       "worker: resumed", "stopping (stop requested)"):
            self.check(f"log contains '{needle}'", needle in log)

        events = self.recent_events()
        self.check("Event Log: started (ID 100) rendered", "The service started (version" in events)
        self.check("Event Log: stopped (ID 101) rendered", "The service stopped. Reason: stop requested." in events)

    def test_slow_stop(self) -> None:
        print("\n[slow stop: STOP_PENDING checkpoints]")
        self.expect_exit("start with --slow-stop 3000", OK, "start", "--slow-stop", "3000")
        started = time.monotonic()
        result = self.expect_exit("stop waits for cleanup", OK, "stop")
        elapsed = time.monotonic() - started
        self.check("stop took ~3 s", 2.5 <= elapsed <= 15, f"{elapsed:.1f} s")
        checkpoints = {int(c) for c in re.findall(r"checkpoint (\d+)", result.stdout)}
        self.check("checkpoint advanced past 1", max(checkpoints, default=0) >= 2, result.stdout)

    def test_invalid_start_args(self) -> None:
        print("\n[invalid start arguments]")
        self.expect_exit("start rejects bad option locally", ERROR_INVALID_PARAMETER, "start", "--slow-stop", "0")

    def test_recovery(self) -> None:
        print("\n[crash -> SCM recovery]")
        self.expect_exit("start with --crash-after 2", OK, "start", "--crash-after", "2")
        first_pid = self.status_field("Process ID")
        # Crash at 2 s, WER handling (a few s), then the 5 s restart delay.
        deadline = time.monotonic() + 45
        restarted = False
        while time.monotonic() < deadline:
            time.sleep(1)
            pid = self.status_field("Process ID")
            if self.status_field("State") == "RUNNING" and pid not in (None, "0", first_pid):
                restarted = True
                break
        self.check("SCM restarted the service with a new process", restarted, f"first pid {first_pid}")
        self.check("log shows the crash hook", "--crash-after reached" in self.log_text())
        time.sleep(4)  # the restarted instance has no --crash-after, so it must stay up
        self.check("restarted instance stays up (no crash loop)", self.status_field("State") == "RUNNING")
        self.expect_exit("stop after recovery", OK, "stop")

    def test_uninstall(self) -> None:
        print("\n[uninstall]")
        self.expect_exit("start before uninstall", OK, "start")
        self.expect_exit("uninstall stops a running service", OK, "uninstall")
        self.expect_exit("status after uninstall", ERROR_SERVICE_DOES_NOT_EXIST, "status")
        self.expect_exit("uninstall twice", ERROR_SERVICE_DOES_NOT_EXIST, "uninstall")


def is_admin() -> bool:
    try:
        return bool(ctypes.windll.shell32.IsUserAnAdmin())
    except (AttributeError, OSError):
        return False


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--exe", type=Path, default=DEFAULT_EXE, help=f"path to winsvc.exe (default: {DEFAULT_EXE})")
    parser.add_argument("--skip-recovery", action="store_true", help="skip the crash/recovery test (~30 s)")
    parser.add_argument("--keep", action="store_true", help="leave the service installed at the end")
    args = parser.parse_args()

    if sys.platform != "win32":
        print("This test only runs on Windows.")
        return 2
    if not is_admin():
        print("ERROR: run this from an elevated prompt (Run as administrator).")
        return 2
    if not args.exe.is_file():
        print(f"ERROR: {args.exe} not found. Build first: cmake --build --preset debug")
        return 2
    try:
        args.exe.resolve().relative_to(Path.home().resolve())
        print(
            f"ERROR: {args.exe} is inside your user profile ({Path.home()}).\n"
            f"The service account NT SERVICE\\{SERVICE} cannot read it there, so 'start' would fail\n"
            "with access denied (5). Build or copy the repository outside your profile\n"
            r"(e.g. C:\src\win-service-template) or pass --exe with a path outside it."
        )
        return 2
    except ValueError:
        pass  # not under the profile: good

    test = SmokeTest(args.exe.resolve())
    print(f"Testing {test.exe}")
    test.cleanup()
    try:
        test.test_cli_negative()
        test.test_not_installed()
        test.test_install()
        test.test_lifecycle()
        test.test_slow_stop()
        test.test_invalid_start_args()
        if not args.skip_recovery:
            test.test_recovery()
        if not args.keep:
            test.test_uninstall()
    finally:
        if not args.keep and test.run("status").returncode == OK:
            test.run("uninstall")  # never leave the service behind after a failure

    print(f"\n{test.passed} passed, {len(test.failed)} failed")
    for name in test.failed:
        print(f"  - {name}")
    return 0 if not test.failed else 1


if __name__ == "__main__":
    sys.exit(main())
