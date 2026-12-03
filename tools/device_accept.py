"""Launch the installed browser on one USB phone and record whether it stays up."""
import importlib.util
import os
import subprocess
import sys
import tempfile
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BAR = ROOT / "dist" / "bb10-browser.bar"
NDK = Path(r"C:\LifeSpace\bb10-voice-input\.tools\ndk-host")
PUBLIC_KEY = Path(r"C:\LifeSpace\bb10-weather\private\bb10_dev.pub")

spec = importlib.util.spec_from_file_location(
    "inst", str(ROOT / "tools" / "install_phones.py")
)
inst = importlib.util.module_from_spec(spec)
spec.loader.exec_module(inst)

vspec = importlib.util.spec_from_file_location(
    "voice", r"C:\LifeSpace\bb10-voice-input\phone\install_settings_app.py"
)
voice = importlib.util.module_from_spec(vspec)
vspec.loader.exec_module(voice)


def tls_file():
    handle, name = tempfile.mkstemp(prefix="bb10-tls1-", suffix=".properties")
    os.close(handle)
    path = Path(name)
    path.write_text("jdk.tls.disabledAlgorithms=\n", encoding="ascii")
    return path


def run_java(tls, args, timeout=180):
    password = os.environ["BB10_DEV_PASSWORD"]
    result = subprocess.run(
        inst.java_command(NDK / "lib" / "BarDeploy.jar", tls, args),
        capture_output=True,
        timeout=timeout,
    )
    text = inst.redact((result.stdout + result.stderr).decode("utf-8", "replace"), password)
    print(text[-1200:])
    print("java", args[0], result.returncode)
    return result.returncode, text


def keep_connect(tls, interface):
    password = os.environ["BB10_DEV_PASSWORD"]
    proxy = voice.InterfaceProxy(interface, (443, 4455, 22))
    proxy.start()
    command = inst.java_command(NDK / "lib" / "Connect.jar", tls, [
        "127.0.0.1", "-password", password, "-sshPublicKey", str(PUBLIC_KEY),
    ])
    log_path = ROOT / "tools" / "connect-accept.log"
    handle = open(log_path, "w", encoding="utf-8", errors="replace")
    process = subprocess.Popen(command, stdout=handle, stderr=subprocess.STDOUT, text=True)
    deadline = time.time() + 45
    ok = False
    while time.time() < deadline:
        handle.flush()
        raw = log_path.read_text(encoding="utf-8", errors="replace")
        if "Successfully connected" in raw:
            time.sleep(1)
            ok = True
            break
        if process.poll() is not None:
            break
        time.sleep(0.4)
    print(raw.replace(password, "(password)")[-400:])
    return proxy, process, handle, ok


def main():
    interface = int(sys.argv[1])
    action = sys.argv[2]
    password = os.environ["BB10_DEV_PASSWORD"]
    tls = tls_file()
    try:
        if action == "connect":
            proxy, process, handle, ok = keep_connect(tls, interface)
            print("CONNECT", ok)
            try:
                if ok and len(sys.argv) > 3:
                    status, text, err = voice.ssh(interface, sys.argv[3], timeout=40)
                    sys.stdout.write(text)
                    if err.strip():
                        sys.stdout.write(err)
                    print("ssh", status)
            finally:
                if process.poll() is None:
                    process.terminate()
                handle.close()
                proxy.close()
            return
        proxy = voice.InterfaceProxy(interface, (443, 4455, 22))
        proxy.start()
        try:
            if action == "install":
                inst.deploy_bar(str(NDK), tls, "127.0.0.1", BAR, password, launch=False)
                print("INSTALL_OK", interface)
            elif action == "launch":
                for step in ("-terminateApp", "-launchApp", "-isAppRunning"):
                    run_java(tls, [step, "127.0.0.1", str(BAR), "-password", password], timeout=90)
                    time.sleep(2)
            elif action == "ssh":
                status, text, err = voice.ssh(interface, sys.argv[3], timeout=40)
                sys.stdout.write(text)
                if err.strip():
                    sys.stdout.write(err)
                print("ssh", status)
        finally:
            proxy.close()
    finally:
        tls.unlink(missing_ok=True)


if __name__ == "__main__":
    main()
