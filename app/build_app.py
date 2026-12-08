"""Build the on-device browser BAR with the pinned BB10 toolchain."""
import io
import re
import subprocess
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "app" / "native"
IMAGE = (
    "ghcr.io/xiazy/blackberry10-toolchain"
    "@sha256:60ce49510a37ed92368cca010bbaabf97b12d209b9fab179e8491b266bb2578f"
)


def docker(*args):
    command = [
        "docker", "run", "--rm", "--network", "none", "--cap-drop", "ALL",
        "--security-opt", "no-new-privileges",
        "-v", str(SOURCE) + ":/src", "-w", "/src", IMAGE,
    ]
    command.extend(args)
    subprocess.run(command, check=True)


def ensure_invoke_target(data):
    """Preserve BB10 invoke-target headers stripped by blackberry-nativepackager."""
    target_key = "com.octoooo.bb10browser.open"
    marker = ("Invoke-Target-Key: %s" % target_key).encode("utf-8")
    source = zipfile.ZipFile(io.BytesIO(data))
    try:
        if marker in source.read("META-INF/MANIFEST.MF"):
            return data
        buffer = io.BytesIO()
        patched = zipfile.ZipFile(buffer, "w")
        try:
            for info in source.infolist():
                payload = source.read(info.filename)
                if info.filename == "META-INF/MANIFEST.MF":
                    text = payload.decode("utf-8")
                    newline = "\r\n" if "\r\n" in text else "\n"
                    text = text.replace("\r\n", "\n")
                    entry_match = re.search(r"^Entry-Point-Name:[^\n]*\n", text, re.M)
                    if not entry_match or "\nArchive-Asset-Name:" not in text:
                        raise ValueError("manifest missing BB-Chromium entry point")
                    if "Entry-Point-Key: e1\n" not in text:
                        text = text.replace(entry_match.group(0), entry_match.group(0) + "Entry-Point-Key: e1\n", 1)
                    invoke = (
                        "\nInvoke-Target-Key: %s\n"
                        "Invoke-Target-Label: BB-Chromium\n"
                        "Invoke-Target-Icon: {114x114}native/assets/icon.png\n"
                        "Invoke-Target-Entry-Point-Ref: e1\n"
                        "Invoke-Target-Type: application\n"
                        "Invoke-Target-Filter: actions=bb.action.OPEN,bb.action.VIEW;types=*;uris=http://,https://;\n\n"
                    ) % target_key
                    text = text.replace("\nArchive-Asset-Name:", invoke + "Archive-Asset-Name:", 1)
                    if newline != "\n":
                        text = text.replace("\n", newline)
                    payload = text.encode("utf-8")
                patched.writestr(info, payload)
        finally:
            patched.close()
        return buffer.getvalue()
    finally:
        source.close()


def main():
    if not (SOURCE / "assets" / "icon.png").is_file():
        raise SystemExit("missing app/native/assets/icon.png")
    (SOURCE / "build").mkdir(parents=True, exist_ok=True)
    docker(
        "cmake", "-S", "/src", "-B", "/src/build/cmake",
        "-DCMAKE_TOOLCHAIN_FILE=/opt/bb10-toolchain.cmake",
    )
    docker("cmake", "--build", "/src/build/cmake", "--parallel", "2")
    docker("mkdir", "-p", "/src/build/lib")
    docker(
        "bb10-cc", "-shared", "-fPIC",
        "-o", "/src/build/lib/libjianlanembed.so",
        "/src/src/embed.c", "-lscreen", "-lbps",
    )
    docker(
        "bb10-cc", "-shared", "-fPIC",
        "-o", "/src/build/lib/libproxyhook.so",
        "/src/proxy/connect_hook.c", "/src/proxy/rules.c", "-lsocket",
    )
    docker(
        "blackberry-nativepackager", "-devMode", "-package",
        "build/com.octoooo.bb10browser.bar", "bar-descriptor.xml",
        "-configuration", "Device-Debug",
    )
    dist = ROOT / "dist"
    dist.mkdir(parents=True, exist_ok=True)
    packaged = SOURCE / "build" / "com.octoooo.bb10browser.bar"
    out = dist / "bb10-browser.bar"
    out.write_bytes(ensure_invoke_target(packaged.read_bytes()))
    print("%s %s" % (out, out.stat().st_size))


if __name__ == "__main__":
    main()
