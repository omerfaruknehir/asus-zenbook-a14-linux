#!/usr/bin/env python3
"""Persist acknowledged A14 Fn Lock mode using sysfs notifications, without idle polling."""
from __future__ import annotations

import errno
import json
import os
from pathlib import Path
import select
import socket
import sys
import tempfile
import time
from typing import TextIO, cast

STATE = Path('/var/lib/a14-74-test/fnlock.json')
DEVICES = Path('/sys/bus/hid/devices')


def load_state(path: Path) -> bool | None:
    try:
        raw: object = json.loads(path.read_text())
    except FileNotFoundError:
        return None
    if not isinstance(raw, dict):
        raise ValueError('Invalid Fn Lock state object')
    record = cast(dict[str, object], raw)
    value = record.get('enabled')
    if record.get('schema') != 1 or not isinstance(value, bool):
        raise ValueError('Invalid Fn Lock state schema')
    return value


def save_state(path: Path, enabled: bool) -> None:
    if load_state(path) == enabled:
        return
    path.parent.mkdir(parents=True, exist_ok=True)
    name: str | None = None
    try:
        with tempfile.NamedTemporaryFile(mode='w', dir=path.parent, prefix='.fnlock-', delete=False) as stream:
            name = stream.name
            json.dump({'schema': 1, 'enabled': enabled}, stream)
            stream.write('\n')
            stream.flush()
            os.fsync(stream.fileno())
        os.replace(name, path)
        name = None
        directory = os.open(path.parent, os.O_RDONLY | os.O_DIRECTORY)
        try:
            os.fsync(directory)
        finally:
            os.close(directory)
    finally:
        if name is not None:
            Path(name).unlink(missing_ok=True)


def read_applied(stream: TextIO) -> bool:
    stream.seek(0)
    value = stream.read().strip()
    if value not in ('0', '1'):
        raise ValueError('Invalid acknowledged Fn Lock mode: ' + repr(value))
    return value == '1'


def find_attribute(devices: Path, timeout: float = 20.0) -> Path:
    deadline = time.monotonic() + timeout
    while True:
        paths = sorted(devices.glob('*/a14_fn_lock'))
        if len(paths) == 1:
            return paths[0]
        if len(paths) > 1:
            raise RuntimeError('Multiple A14 Fn Lock devices found')
        if time.monotonic() >= deadline:
            raise FileNotFoundError('A14 acknowledged Fn Lock attribute did not appear')
        time.sleep(0.1)


def notify_ready() -> None:
    address = os.environ.get('NOTIFY_SOCKET')
    if address:
        if address.startswith('@'):
            address = '\0' + address[1:]
        with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as endpoint:
            endpoint.connect(address)
            endpoint.sendall(b'READY=1')


def run(attribute: Path, state: Path) -> None:
    desired = load_state(state)
    with attribute.open() as stream:
        poller = select.poll()
        poller.register(stream, select.POLLPRI | select.POLLERR | select.POLLHUP)
        applied = read_applied(stream)
        if desired is not None and desired != applied:
            # The kernel queues a feature transfer; wait for its acknowledgment.
            attribute.write_text('1\n' if desired else '0\n')
            events = poller.poll(5000)
            if not events:
                raise TimeoutError('Fn Lock restore was not acknowledged')
            if any(flags & (select.POLLHUP | select.POLLNVAL) for _fd, flags in events):
                raise OSError(errno.ENODEV, 'Fn Lock device disappeared during restore')
            applied = read_applied(stream)
        save_state(state, applied)
        notify_ready()
        print(f'Fn Lock restored/adopted: {int(applied)}; waiting for kernel notifications', flush=True)
        while True:
            events = poller.poll()
            if any(flags & (select.POLLHUP | select.POLLNVAL) for _fd, flags in events):
                raise OSError(errno.ENODEV, 'Fn Lock device disappeared')
            try:
                applied = read_applied(stream)
            except OSError as error:
                if error.errno == errno.ENODATA:
                    print('Fn Lock transfer failed; retaining saved preference', file=sys.stderr, flush=True)
                    continue
                raise
            save_state(state, applied)


def main() -> int:
    try:
        run(find_attribute(DEVICES), STATE)
    except (OSError, RuntimeError, ValueError) as error:
        print(str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
