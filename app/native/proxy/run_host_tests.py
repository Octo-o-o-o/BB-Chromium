"""Compile and run the host-side proxy tests with MSVC."""
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent
VCVARS = Path(r"C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat")
BUILD = ROOT / "build-host"


def main():
    if not VCVARS.is_file():
        sys.exit("missing %s" % VCVARS)
    BUILD.mkdir(parents=True, exist_ok=True)
    sources = "test_proxy.cc yaml_subset.cc subscription.cc crypto.cc shadowsocks.cc socks5.cc netcheck.cc rules.c tls13.cc anytls.cc"
    command = (
        'call "%s" && cl /nologo /W4 /EHsc /std:c++14 /utf-8 /I. %s /Fo"%s\\\\" /Fe"%s\\test_proxy.exe" ws2_32.lib'
        % (VCVARS, sources, BUILD, BUILD)
    )
    subprocess.check_call(command, cwd=str(ROOT), shell=True)
    subprocess.check_call([str(BUILD / "test_proxy.exe")], cwd=str(ROOT))


if __name__ == "__main__":
    main()
