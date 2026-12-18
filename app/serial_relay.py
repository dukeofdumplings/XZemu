#!/usr/bin/env python3
"""Relay Pioneer UART; recovery may request an initramfs handoff."""
from __future__ import annotations

import argparse
import os
import socket
import sys
import time
from pathlib import Path

DFBARGS = "system=fbdev,fbdev=/dev/fb0,no-hardware,disable-module=gal,vsync-none"


def process_is_alive(pid: int | None) -> bool:
    """Return whether the launcher's QEMU process still exists.

    A QMP listener can briefly exist even when QEMU aborts during its early
    device setup.  Do not keep retrying the serial socket for three minutes in
    that case: the launcher must fail visibly and preserve the QEMU log.
    """
    if not pid:
        return True
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    return True


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--serial", required=True, type=Path)
    parser.add_argument("--log", type=Path,
                        help="append the unmodified guest UART stream to this file")
    parser.add_argument("--show", action="store_true",
                        help="mirror guest UART output to this process's console")
    parser.add_argument("--qemu-pid", type=int,
                        help="exit promptly if this launcher's QEMU exits before "
                             "the serial endpoint becomes available")
    parser.add_argument("--inject-init", action="store_true",
                        help="at an initramfs prompt, apply the recovery-only "
                             "DirectFB handoff and exec /init")
    args = parser.parse_args()
    deadline = time.monotonic() + 180
    channel = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    while True:
        try:
            channel.connect(str(args.serial))
            break
        except OSError:
            if not process_is_alive(args.qemu_pid):
                raise SystemExit("QEMU exited before its guest serial endpoint became available")
            if time.monotonic() >= deadline:
                raise SystemExit("guest serial endpoint did not become available")
            time.sleep(0.1)
    injected = False
    seen = bytearray()
    log = args.log.open("ab", buffering=0) if args.log else None
    try:
        with channel:
            while True:
                payload = channel.recv(65536)
                if not payload:
                    return 0
                if args.show:
                    sys.stdout.buffer.write(payload)
                    sys.stdout.buffer.flush()
                if log:
                    log.write(payload)
                seen.extend(payload)
                if not args.inject_init or injected or b"/ # " not in seen:
                    continue
                command = f"export DFBARGS='{DFBARGS}'; exec /init\r".encode("ascii")
                for byte in command:
                    channel.sendall(bytes((byte,)))
                    time.sleep(0.002)
                injected = True
    finally:
        if log:
            log.close()


if __name__ == "__main__":
    raise SystemExit(main())
