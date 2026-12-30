#!/usr/bin/env python3
"""Verify an extracted dettato.cpp Linux package the way a host uses it.

dettato_cli must start from the package alone, and libdettato.so, loaded by absolute path from
a program outside the package (dettato_abi_test, as a plugin loads it), must find its ggml
libraries and register its backends from its own folder. Adapted from stems.cpp's.
"""
import argparse
import json
import os
from pathlib import Path
import shutil
import subprocess
import tempfile


def main():
    if not __debug__:
        raise RuntimeError("Package verification requires assertions; remove PYTHONOPTIMIZE")
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("directory", type=Path)
    parser.add_argument("version")
    parser.add_argument("--expect-platform", required=True)
    parser.add_argument("--abi-test", type=Path, required=True, help="the build's dettato_abi_test")
    parser.add_argument("--model", type=Path, help="also transcribe, on the CPU")
    parser.add_argument("--require-backend", choices=["vulkan"])
    args = parser.parse_args()
    directory = args.directory.resolve(strict=True)
    version = args.version.removeprefix("v")
    env = {k: v for k, v in os.environ.items() if not k.startswith("GGML_") and k != "LD_LIBRARY_PATH"}
    with tempfile.TemporaryDirectory(prefix="dettato-package-probe-") as scratch:
        def output(program, *flags):
            result = subprocess.run([str(program), *map(str, flags)], cwd=scratch, env=env,
                                    capture_output=True, text=True, timeout=600)
            assert result.returncode == 0, (program, flags, result.stdout, result.stderr)
            return result.stdout.strip()

        assert output(directory / "dettato_cli", "--version") == version
        devices = output(directory / "dettato_cli", "--list-devices").splitlines()
        assert devices[-1].split()[1] == "CPU", devices
        if args.require_backend:
            assert any(line.split()[2].lower() == args.require_backend for line in devices), devices
        # A foreign program in a folder with no ggml, as a DAW is.
        abi_test = Path(scratch) / "dettato_abi_test"
        shutil.copy2(args.abi_test, abi_test)
        print(output(abi_test, directory / "libdettato.so", version, *([args.model, "cpu"] if args.model else [])))
    info = json.loads((directory / "BUILD-INFO.json").read_text())
    assert info["service"] == "dettato" and info["version"] == args.version, info
    assert info["platform"] == args.expect_platform and info["commit"] and info["ggml_commit"], info
    assert (directory / "libdettato_v1.h").is_file()
    print("PASS extracted dettato_cli, libdettato.so loaded from outside, devices and metadata")


if __name__ == "__main__":
    main()
