"""Run an integration suite with two connected Linux pseudoterminals."""

from contextlib import ExitStack
import os
import select
import subprocess
import sys
import tty


def open_terminal(resources):
    master, slave = os.openpty()
    resources.callback(os.close, master)
    resources.callback(os.close, slave)
    # Hold the slave open for the duration so closing and reopening it in the
    # tests does not hang up the relay.
    tty.setraw(slave)
    os.set_blocking(master, False)
    return master, os.ttyname(slave)


def run(command):
    with ExitStack() as resources:
        host, host_path = open_terminal(resources)
        device, device_path = open_terminal(resources)
        env = dict(os.environ,
                   WINDOWSHELPER_E2E_RTU_MASTER_PORT=host_path,
                   WINDOWSHELPER_E2E_RTU_DEVICE_PORT=device_path,
                   WINDOWSHELPER_E2E_CAN_HOST_PORT=host_path,
                   WINDOWSHELPER_E2E_CAN_ADAPTER_PORT=device_path,
                   WINDOWSHELPER_SLAVE_RTU_CLIENT_PORT=host_path,
                   WINDOWSHELPER_SLAVE_RTU_PORT=device_path)
        peers = {host: device, device: host}
        pending = {host: bytearray(), device: bytearray()}
        with subprocess.Popen(command, env=env) as tests:
            try:
                while tests.poll() is None:
                    readers = [port for port, peer in peers.items() if len(pending[peer]) < 4096]
                    writers = [port for port, data in pending.items() if data]
                    readable, writable, _ = select.select(readers, writers, [], 0.05)
                    for port in readable:
                        try:
                            pending[peers[port]].extend(os.read(port, 4096))
                        except BlockingIOError:
                            continue
                    for port in writable:
                        try:
                            count = os.write(port, pending[port])
                        except BlockingIOError:
                            continue
                        del pending[port][:count]
            finally:
                if tests.poll() is None:
                    tests.kill()
            return tests.wait()


if __name__ == "__main__":
    if len(sys.argv) < 2:
        sys.exit("Usage: run_virtual_serial_tests.py TEST_EXECUTABLE [TEST_ARGS...]")
    sys.exit(run(sys.argv[1:]))
