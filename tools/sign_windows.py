"""Sign CMake's Windows outputs with a publisher certificate in the current user's store."""

import argparse
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys

from build_report import build_targets
from project_guard import GuardError, no_symlinks, require


def signing_settings():
    thumbprint = re.sub(r"\s", "", os.environ.get("JSD_SIGN_CERT_SHA1", ""))
    require(re.fullmatch(r"[0-9a-fA-F]{40}", thumbprint),
            "Set JSD_SIGN_CERT_SHA1 to the thumbprint of your trusted code-signing certificate (Current User / Personal).")
    override = os.environ.get("JSD_SIGNTOOL")
    tool = Path(override) if override else shutil.which("signtool.exe")
    if not tool:
        for variable in ("ProgramFiles(x86)", "ProgramFiles"):
            location = os.environ.get(variable)
            if not location:
                continue
            sdk = Path(location) / "Windows Kits/10/bin"
            candidates = [p for p in sdk.glob("*/x64/signtool.exe")
                          if re.fullmatch(r"\d+(?:\.\d+)+", p.parents[1].name)]
            if candidates:
                tool = max(candidates, key=lambda p: tuple(map(int, p.parents[1].name.split("."))))
                break
    require(tool and Path(tool).is_file(), "Install Windows SDK Signing Tools or set JSD_SIGNTOOL to signtool.exe.")
    timestamp = os.environ.get("JSD_SIGN_TIMESTAMP_URL") or "http://timestamp.acs.microsoft.com"
    require(re.fullmatch(r"https?://[^\s]+", timestamp), "Set JSD_SIGN_TIMESTAMP_URL to an RFC 3161 HTTP(S) endpoint.")
    return Path(tool).resolve(), thumbprint, timestamp


def signing_outputs(build, configuration, runtime):
    _, targets, _ = build_targets(build, configuration)
    applications, libraries = set(), set()
    for target in targets:
        kind = target["type"]
        for artifact in target.get("artifacts", []):
            path = build / artifact["path"]
            if kind == "EXECUTABLE" and path.suffix.lower() == ".exe":
                applications.add(path)
            elif kind in ("SHARED_LIBRARY", "MODULE_LIBRARY") and path.suffix.lower() == ".dll":
                libraries.add(path)
    # The game copies its built DLLs beside the executable after linking.
    copies = {application.with_name(library.name) for application in applications for library in libraries
              if application.with_name(library.name).is_file()}
    paths = applications | libraries | copies | set(runtime)
    require(paths, f"No signable {configuration} executables or DLLs in {build}.")
    results = set()
    for path in paths:
        path = no_symlinks(path).resolve()
        require(path.is_relative_to(build) and path.is_file() and path.suffix.lower() in (".exe", ".dll"),
                f"Expected a built executable or runtime DLL inside {build}: {path}")
        results.add(path)
    return sorted(results)


def sign(build, configuration, runtime=()):
    signtool, thumbprint, timestamp = signing_settings()
    paths = signing_outputs(build.resolve(), configuration, runtime)
    for path in paths:
        print(f"Signing {path}", flush=True)
        subprocess.run([str(signtool), "sign", "/fd", "SHA256", "/sha1", thumbprint, "/s", "My",
                        "/tr", timestamp, "/td", "SHA256", str(path)], check=True)
        subprocess.run([str(signtool), "verify", "/pa", "/all", "/tw", str(path)], check=True)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("build", type=Path)
    parser.add_argument("configuration", choices=("Release", "Debug"))
    parser.add_argument("--runtime", type=Path, action="append", default=[])
    options = parser.parse_args()
    require(os.name == "nt", "Authenticode signing requires Windows SignTool.")
    sign(options.build, options.configuration, options.runtime)


if __name__ == "__main__":
    try:
        main()
    except (GuardError, OSError, KeyError, ValueError, StopIteration, subprocess.CalledProcessError) as error:
        print(f"Authenticode signing stopped: {error}", file=sys.stderr)
        sys.exit(2)
