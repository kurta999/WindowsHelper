"""Run the MQTT integration suite against isolated loopback listeners."""

import argparse
import os
from pathlib import Path
import socket
import subprocess
import tempfile
import time


def run_quiet(command, directory):
    result = subprocess.run(command, cwd=directory, capture_output=True, check=False)
    if result.returncode:
        raise RuntimeError(result.stderr.decode(errors="replace"))


def certificates(openssl, directory):
    for name in ("ca", "other-ca"):
        run_quiet([
            openssl, "req", "-new", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "2",
            "-subj", f"/CN=WindowsHelper {name}", "-keyout", f"{name}.key", "-out", f"{name}.pem",
            "-addext", "basicConstraints=critical,CA:TRUE",
        ], directory)
    for name, extensions in (
        ("server", "subjectAltName=IP:127.0.0.1\nextendedKeyUsage=serverAuth\n"),
        ("client", "extendedKeyUsage=clientAuth\n"),
    ):
        (directory / f"{name}.ext").write_text(extensions, encoding="ascii")
        run_quiet([
            openssl, "req", "-new", "-newkey", "rsa:2048", "-nodes", "-subj", f"/CN={name}",
            "-keyout", f"{name}.key", "-out", f"{name}.csr",
        ], directory)
        run_quiet([
            openssl, "x509", "-req", "-in", f"{name}.csr", "-CA", "ca.pem", "-CAkey", "ca.key",
            "-CAcreateserial", "-days", "2", "-extfile", f"{name}.ext", "-out", f"{name}.pem",
        ], directory)


def available_ports(names):
    sockets = [socket.socket() for _ in names]
    try:
        for listener in sockets:
            listener.bind(("127.0.0.1", 0))
        return dict(zip(names, (listener.getsockname()[1] for listener in sockets)))
    finally:
        for listener in sockets:
            listener.close()


def broker_config(ports):
    sections = ["persistence false", "per_listener_settings true", "log_type error"]
    for name, port in ports.items():
        sections.extend([f"listener {port} 127.0.0.1", f"allow_anonymous {'false' if name == 'AUTH' else 'true'}"])
        if name in ("WS", "WSS"):
            sections.append("protocol websockets")
        if name in ("TLS", "WSS", "MTLS"):
            sections.extend(["certfile server.pem", "keyfile server.key", "cafile ca.pem"])
        if name == "MTLS":
            sections.append("require_certificate true")
        if name == "AUTH":
            sections.append("password_file passwd")
    return "\n".join(sections) + "\n"


def stop(process):
    if process is not None and process.poll() is None:
        process.terminate()
        try:
            process.wait(timeout=5)
        except subprocess.TimeoutExpired:
            process.kill()
            process.wait()


def start_broker(executable, directory, ports, log):
    process = subprocess.Popen([executable, "-c", "broker.conf"], cwd=directory, stdout=log, stderr=log)
    deadline = time.monotonic() + 8
    try:
        for port in ports.values():
            while time.monotonic() < deadline and process.poll() is None:
                try:
                    with socket.create_connection(("127.0.0.1", port), timeout=0.2):
                        break
                except OSError:
                    time.sleep(0.04)
            else:
                raise RuntimeError(f"Mosquitto did not start listener {port}.")
        return process
    except BaseException:
        stop(process)
        raise


def exercise(args, directory):
    schemes = {"TCP": "tcp", "TLS": "ssl", "WS": "ws", "WSS": "wss", "MTLS": "ssl", "AUTH": "tcp"}
    ports = available_ports(schemes)
    certificates(args.openssl, directory)
    passwd = args.mosquitto.with_name("mosquitto_passwd" + args.mosquitto.suffix)
    if not passwd.is_file():
        raise RuntimeError("Place mosquitto_passwd alongside mosquitto.")
    username, password = "mqtt-test", "test-password"
    run_quiet([passwd, "-b", "-c", "passwd", username, password], directory)
    (directory / "topic acl").write_text(f"user {username}\ntopic readwrite managed/#\n", encoding="ascii")
    (directory / "broker.conf").write_text(broker_config(ports), encoding="ascii")

    prefix = "WINDOWSHELPER_MQTT_TEST_"
    env = os.environ.copy()
    for name, scheme in schemes.items():
        path = "/mqtt" if name in ("WS", "WSS") else ""
        env[prefix + name] = f"{scheme}://127.0.0.1:{ports[name]}{path}"
    env.update({prefix + name: str(directory / file) for name, file in {
        "CA": "ca.pem", "BAD_CA": "other-ca.pem", "CLIENT_CERT": "client.pem", "CLIENT_KEY": "client.key",
    }.items()})
    env.update({prefix + "USER": username, prefix + "PASSWORD": password, prefix + "RESTART": str(directory)})
    env["WINDOWSHELPER_MANAGED_MQTT"] = str(args.mosquitto)
    managed_ports = available_ports(("TCP", "TLS", "WS", "WSS"))
    while set(managed_ports.values()) & set(ports.values()):
        managed_ports = available_ports(managed_ports)
    env.update({f"WINDOWSHELPER_MANAGED_MQTT_{name}": str(port) for name, port in managed_ports.items()})

    broker = tests = None
    log_path = directory / "broker.log"
    try:
        with log_path.open("wb") as log:
            broker = start_broker(args.mosquitto, directory, ports, log)
            tests = subprocess.Popen([args.tests], env=env)
            deadline = time.monotonic() + 150
            stopped = restarted = False
            while tests.poll() is None and time.monotonic() < deadline:
                if not stopped and (directory / "stop").exists():
                    stop(broker)
                    broker = None
                    stopped = True
                if stopped and not restarted and (directory / "start").exists():
                    broker = start_broker(args.mosquitto, directory, ports, log)
                    restarted = True
                time.sleep(0.03)
            if tests.returncode is None:
                raise RuntimeError("MQTT integration tests timed out.")
            if tests.returncode:
                print(log_path.read_text(errors="replace"))
            return tests.returncode
    except RuntimeError:
        print(log_path.read_text(errors="replace"))
        raise
    finally:
        stop(tests)
        stop(broker)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--mosquitto", type=lambda path: Path(path).resolve(), required=True)
    parser.add_argument("--openssl", type=lambda path: Path(path).resolve(), required=True)
    parser.add_argument("--tests", type=lambda path: Path(path).resolve(), required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="windowshelper-mqtt-") as path:
        return exercise(args, Path(path))


if __name__ == "__main__":
    raise SystemExit(main())
