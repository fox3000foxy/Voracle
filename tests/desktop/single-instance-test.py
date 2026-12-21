#!/usr/bin/env python3
"""Multiprocess driver for the desktop single-instance guard.

Wraps single-instance-test (see single-instance-test.cpp): runs the
built-in scenarios from the C++ orchestrator binary, plus a SIGKILL
smoke test driven from outside the process tree (Linux/Unix), verifying
that a hard-killed primary leaves recovery to the next launch. Exits
non-zero on any failure. Usage: single-instance-test.py <test-binary>
"""
import os
import shutil
import signal
import subprocess
import sys
import tempfile
import time

failures = 0


def check(cond, what):
    global failures
    if not cond:
        print(f"FAIL: {what}", file=sys.stderr)
        failures += 1
    else:
        print(f"ok: {what}")


def wait_for(path, timeout=20.0):
    deadline = time.time() + timeout
    while time.time() < deadline:
        if os.path.exists(path):
            return True
        time.sleep(0.02)
    return os.path.exists(path)


def kill_smoke(binary, root):
    """Start a primary helper, SIGKILL it, confirm the next launch takes over."""
    d = os.path.join(root, "kill-smoke")
    os.makedirs(d, exist_ok=True)
    sock = os.path.join(d, "voracle.sock")
    ready = os.path.join(d, "ready")
    activated = os.path.join(d, "activated")
    quitf = os.path.join(d, "quit")
    proc = subprocess.Popen(
        [binary, "primary", d, sock, ready, activated, quitf],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        check(wait_for(ready), "kill-smoke: primary ready")
        if os.name != "nt":
            check(os.path.exists(sock), "kill-smoke: socket file exists while primary runs")
            st = os.stat(sock)
            check(oct(st.st_mode & 0o777) == "0o700",
                  "kill-smoke: socket is user-only (0700)")
        proc.send_signal(signal.SIGKILL if os.name != "nt" else signal.SIGTERM)
        proc.wait(timeout=10)
        check(proc.returncode != 0, "kill-smoke: victim died from the signal")
        if os.name != "nt":
            check(os.path.exists(sock), "kill-smoke: killed primary leaves socket behind")
        result = os.path.join(d, "result")
        quit2 = os.path.join(d, "quit2")
        nxt = subprocess.Popen(
            [binary, "try", "activate", d, sock, result, quit2, "6000"],
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        try:
            ok = wait_for(result) and "role=primary" in open(result).read()
            check(ok, "kill-smoke: relaunch becomes primary after SIGKILL")
            open(quit2, "w").close()
            check(nxt.wait(timeout=15) == 0, "kill-smoke: new primary exits cleanly")
        finally:
            if nxt.poll() is None:
                nxt.kill()
                nxt.wait(timeout=10)
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=10)


def activation_smoke(binary, root):
    """Second launch activates the first and exits 0 without disturbing it."""
    d = os.path.join(root, "activate-smoke")
    os.makedirs(d, exist_ok=True)
    sock = os.path.join(d, "voracle.sock")
    ready = os.path.join(d, "ready")
    activated = os.path.join(d, "activated")
    quitf = os.path.join(d, "quit")
    proc = subprocess.Popen(
        [binary, "primary", d, sock, ready, activated, quitf],
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
    )
    try:
        check(wait_for(ready), "activate-smoke: primary ready")
        result = os.path.join(d, "result")
        dup = subprocess.run(
            [binary, "try", "activate", d, sock, result, os.path.join(d, "q"), "5000"],
            capture_output=True,
            text=True,
            timeout=30,
        )
        check(dup.returncode == 0, "activate-smoke: duplicate launch exits 0")
        check("role=duplicate" in open(result).read(),
              "activate-smoke: duplicate is acknowledged by the primary")
        check(wait_for(activated, 5.0), "activate-smoke: primary recorded the activation")
        check(proc.poll() is None, "activate-smoke: primary still running afterwards")
        open(quitf, "w").close()
        check(proc.wait(timeout=15) == 0, "activate-smoke: primary exits cleanly")
        if os.name != "nt":
            check(not os.path.exists(sock),
                  "activate-smoke: clean exit removes the socket file")
    finally:
        if proc.poll() is None:
            proc.kill()
            proc.wait(timeout=10)


def main():
    if len(sys.argv) != 2:
        print(__doc__, file=sys.stderr)
        return 2
    binary = sys.argv[1]
    root = tempfile.mkdtemp(prefix="voracle-instance-py-")
    try:
        activation_smoke(binary, root)
        kill_smoke(binary, root)
        run = subprocess.run([binary, "run"], capture_output=True, text=True, timeout=300)
        sys.stdout.write(run.stdout)
        sys.stderr.write(run.stderr)
        check(run.returncode == 0, "built-in C++ scenarios pass (concurrent/crash/restart)")
    finally:
        shutil.rmtree(root, ignore_errors=True)
    print(f"{'FAILURES: ' if failures else 'ALL OK, failures: '}{failures}")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
