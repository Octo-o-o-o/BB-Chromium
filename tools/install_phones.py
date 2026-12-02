"""Install the BB-Chromium BAR package onto connected BlackBerry 10 devices.

The development-mode password is read from the BB10_DEV_PASSWORD environment
variable and is never written to disk or printed in logs.

Environment variables:
  BB10_DEV_PASSWORD    Required. BlackBerry 10 Development Mode password.
  BB10_NDK_HOST        Required (unless --ndk-host is passed). Directory
                       containing lib/BarDeploy.jar from the BB10 Native SDK.
  BB10_TLS_PROPERTIES  Optional. Path to a Java security.properties file that
                       re-enables TLSv1 for older BB10 device listeners. When
                       omitted, a temporary properties file is created.
"""
import argparse
import os
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_BAR = ROOT / "dist" / "bb10-browser.bar"
IP_UNICAST_IF = 31


def discover_windows_usb_interfaces():
    """Return Windows interface indices whose IPv4 address is 169.254.0.2."""
    out = subprocess.check_output(
        [
            "powershell", "-NoProfile", "-Command",
            "(Get-NetIPAddress -AddressFamily IPv4 | "
            "Where-Object { $_.IPAddress -eq '169.254.0.2' }).InterfaceIndex",
        ],
        text=True,
    )
    found = []
    for line in out.splitlines():
        line = line.strip()
        if line.isdigit():
            found.append(int(line))
    return found


def port_open(interface, port):
    sock = socket.socket()
    sock.settimeout(3)
    try:
        sock.setsockopt(socket.IPPROTO_IP, IP_UNICAST_IF, struct.pack("!I", interface))
        sock.connect(("169.254.0.1", port))
        return True
    except OSError:
        return False
    finally:
        sock.close()


class InterfaceProxy:
    """Forward an exclusive per-phone loopback IP to one BB10 USB interface.

    Every BB10 USB gadget exposes 169.254.0.1, so when multiple phones are
    attached on Windows we bind a dedicated 127.0.10.<slot> address with
    SO_EXCLUSIVEADDRUSE and route outbound sockets via IP_UNICAST_IF.
    """

    def __init__(self, interface, ports=(443,)):
        self.interface = interface
        self.ports = tuple(ports)
        self.bind_ip = None
        self.stop = threading.Event()
        self.servers = []
        self.accept_threads = []

    def start(self):
        preferred_slot = (self.interface % 240) + 10
        slots = [preferred_slot] + [s for s in range(10, 250) if s != preferred_slot]
        last_error = None
        for slot in slots:
            candidate = "127.0.10.%d" % slot
            bound = []
            try:
                for port in self.ports:
                    server = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
                    if hasattr(socket, "SO_EXCLUSIVEADDRUSE"):
                        server.setsockopt(socket.SOL_SOCKET, socket.SO_EXCLUSIVEADDRUSE, 1)
                    else:
                        server.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
                    server.bind((candidate, port))
                    server.listen(8)
                    server.settimeout(0.5)
                    bound.append((server, port))
            except OSError as exc:
                last_error = exc
                for server, _port in bound:
                    try:
                        server.close()
                    except OSError:
                        pass
                continue
            self.bind_ip = candidate
            for server, port in bound:
                self.servers.append(server)
                thread = threading.Thread(target=self._accept, args=(server, port), daemon=True)
                thread.start()
                self.accept_threads.append(thread)
            return self.bind_ip
        raise OSError("unable to bind exclusive loopback proxy for if %s: %s" % (self.interface, last_error))

    def _accept(self, server, port):
        while not self.stop.is_set():
            try:
                client, _addr = server.accept()
            except socket.timeout:
                continue
            except OSError:
                break
            worker = threading.Thread(target=self._bridge, args=(client, port), daemon=True)
            worker.start()

    def _bridge(self, client, port):
        remote = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            remote.setsockopt(socket.IPPROTO_IP, IP_UNICAST_IF, struct.pack("!I", self.interface))
            remote.settimeout(10)
            remote.connect(("169.254.0.1", port))
            remote.settimeout(None)
        except OSError:
            client.close()
            remote.close()
            return
        left = threading.Thread(target=self._pump, args=(client, remote), daemon=True)
        right = threading.Thread(target=self._pump, args=(remote, client), daemon=True)
        left.start()
        right.start()

    def _pump(self, source, dest):
        try:
            while not self.stop.is_set():
                source.settimeout(1.0)
                try:
                    data = source.recv(65536)
                except socket.timeout:
                    continue
                if not data:
                    break
                dest.sendall(data)
        except OSError:
            pass
        finally:
            for sock in (source, dest):
                try:
                    sock.close()
                except OSError:
                    pass

    def close(self):
        self.stop.set()
        for server in self.servers:
            try:
                server.close()
            except OSError:
                pass
        for thread in self.accept_threads:
            thread.join(timeout=2.0)


def redact(text, password):
    if password:
        return text.replace(password, "(password)")
    return text


def java_command(jar, tls_properties, args):
    return [
        "java",
        "-Djava.security.properties=" + str(tls_properties),
        "-Djava.awt.headless=true",
        "-Djdk.tls.client.protocols=TLSv1",
        "-Xmx512M",
        "-jar",
        str(jar),
    ] + list(args)


def deploy_bar(ndk_host, tls_properties, target_ip, bar_path, password, launch=True):
    jar = Path(ndk_host) / "lib" / "BarDeploy.jar"
    if not jar.is_file():
        raise SystemExit("missing %s (set BB10_NDK_HOST or --ndk-host)" % jar)
    args = ["-installApp"]
    if launch:
        args.append("-launchApp")
    args.extend([target_ip, str(bar_path), "-password", password])
    result = subprocess.run(
        java_command(jar, tls_properties, args),
        capture_output=True,
        timeout=300,
    )
    stdout = redact(result.stdout.decode("utf-8", "replace"), password)
    stderr = redact(result.stderr.decode("utf-8", "replace"), password)
    if stdout:
        sys.stdout.write(stdout)
    if result.returncode != 0:
        if stderr:
            sys.stdout.write(stderr[-2000:])
        raise SystemExit(result.returncode)


def parse_args():
    parser = argparse.ArgumentParser(description="Deploy BB-Chromium BAR to BlackBerry 10 devices.")
    parser.add_argument("--bar", default=str(DEFAULT_BAR), help="Path to the .bar package")
    parser.add_argument("--ndk-host", default=os.environ.get("BB10_NDK_HOST", ""),
                        help="Path to BB10 NDK host directory containing lib/BarDeploy.jar")
    parser.add_argument("--tls-properties", default=os.environ.get("BB10_TLS_PROPERTIES", ""),
                        help="Optional path to Java TLSv1 security.properties override")
    parser.add_argument("--ip", default="", help="Direct device IP (e.g. 169.254.0.1 or Wi-Fi IP)")
    parser.add_argument("--interface", type=int, action="append", default=[],
                        help="Specific Windows USB interface index to deploy to (repeatable)")
    parser.add_argument("--no-launch", action="store_true", help="Install without launching the app")
    return parser.parse_args()


def main():
    args = parse_args()
    password = os.environ.get("BB10_DEV_PASSWORD", "")
    if not password:
        raise SystemExit("BB10_DEV_PASSWORD environment variable is required")
    bar_path = Path(args.bar).resolve()
    if not bar_path.is_file():
        raise SystemExit("missing BAR package: %s" % bar_path)
    if not args.ndk_host:
        raise SystemExit("BB10_NDK_HOST environment variable (or --ndk-host) is required")

    temp_tls = None
    tls_path = Path(args.tls_properties) if args.tls_properties else None
    if tls_path is None or not tls_path.is_file():
        fd, temp_name = tempfile.mkstemp(prefix="bb10-tls1-", suffix=".properties")
        os.close(fd)
        temp_tls = Path(temp_name)
        temp_tls.write_text("jdk.tls.disabledAlgorithms=\n", encoding="ascii")
        tls_path = temp_tls

    try:
        if args.ip:
            print("INSTALL %s" % args.ip)
            deploy_bar(args.ndk_host, tls_path, args.ip, bar_path, password, launch=not args.no_launch)
            print("READY %s" % args.ip)
            return 0

        if os.name != "nt":
            print("INSTALL 169.254.0.1")
            deploy_bar(args.ndk_host, tls_path, "169.254.0.1", bar_path, password, launch=not args.no_launch)
            print("READY 169.254.0.1")
            return 0

        targets = args.interface or discover_windows_usb_interfaces()
        if not targets:
            raise SystemExit("no BlackBerry 10 USB interfaces found (pass --ip for Wi-Fi)")
        for iface in targets:
            print("INSTALL if %s (443=%s)" % (iface, port_open(iface, 443)))
            proxy = InterfaceProxy(iface, ports=(443,))
            bind_ip = proxy.start()
            try:
                deploy_bar(args.ndk_host, tls_path, bind_ip, bar_path, password, launch=not args.no_launch)
                time.sleep(1)
                print("READY if %s (%s)" % (iface, bind_ip))
            finally:
                proxy.close()
        return 0
    finally:
        if temp_tls is not None:
            try:
                temp_tls.unlink()
            except OSError:
                pass


if __name__ == "__main__":
    sys.exit(main())
