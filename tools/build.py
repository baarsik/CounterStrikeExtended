#!/usr/bin/env python3
"""Configure and build the complete runtime with one command.

    python3 tools/build.py                     native Release build for this machine
    python3 tools/build.py --config Debug      Debug build
    python3 tools/build.py --arch x86          Windows x86 build
    python3 tools/build.py -- -DCSE_BUILD_A3D=OFF
                                               extra arguments after -- go to the CMake configure step

The script initializes the ReGameDLL submodule, enters the MSVC developer environment on Windows,
installs Apple's offline Metal toolchain on macOS when it is missing, then configures the matching
preset and builds it. CMake supplies the bundled dependencies and fetches the pinned Steam and CEF
providers itself; see docs/building.md.
"""

import argparse
import json
import os
import platform
import re
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
MINIMUM_PYTHON = (3, 9)
MINIMUM_CMAKE = (3, 25)
PRESETS = {
    ("Windows", "x86"): "runtime-x86-{config}",
    ("Windows", "x64"): "runtime-windows-x64-{config}",
    ("Darwin", "arm64"): "runtime-macos-arm64-{config}",
}
DEFAULT_ARCHITECTURE = {"Windows": "x64", "Darwin": "arm64"}
# vcvarsall.bat argument for each target; the x64 tools also run under emulation on ARM64 Windows.
VCVARS_ARCHITECTURE = {"x86": "x86", "x64": "amd64"}
VSCMD_TARGET = {"x86": "x86", "x64": "x64"}


class BuildError(Exception):
    pass


def log(message):
    print(f"[build] {message}", flush=True)


def run(command, environment=None, cwd=ROOT):
    log(" ".join(str(part) for part in command))
    result = subprocess.run([str(part) for part in command], cwd=cwd, env=environment)
    if result.returncode != 0:
        raise BuildError(f"command failed with exit code {result.returncode}: {command[0]}")


def parse_arguments():
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0],
                                     formatter_class=argparse.RawDescriptionHelpFormatter, epilog=__doc__)
    parser.add_argument("--arch", choices=sorted({arch for _, arch in PRESETS}),
                        help="target architecture (default: x64 on Windows, arm64 on macOS)")
    parser.add_argument("--config", choices=("Release", "Debug"), default="Release")
    parser.add_argument("--build-dir", type=Path, help="build directory (default: the preset's directory)")
    parser.add_argument("--target", help="build only this target, such as cse_client (default: everything)")
    parser.add_argument("--jobs", type=int, help="parallel build jobs (default: all cores)")
    parser.add_argument("--no-metal", action="store_true", help="macOS: build the OpenGL renderer only")
    parser.add_argument("cmake_arguments", nargs=argparse.REMAINDER,
                        help="extra CMake configure arguments, after --")
    arguments = parser.parse_args()
    if arguments.cmake_arguments[:1] == ["--"]:
        arguments.cmake_arguments = arguments.cmake_arguments[1:]
    return arguments


def check_python():
    if sys.version_info < MINIMUM_PYTHON:
        raise BuildError("Python {}.{} or newer is required".format(*MINIMUM_PYTHON))


def select_preset(system, architecture, configuration):
    if system not in DEFAULT_ARCHITECTURE:
        raise BuildError(f"Runtime builds run on Windows or macOS, not {system}")
    architecture = architecture or DEFAULT_ARCHITECTURE[system]
    if system == "Darwin" and platform.machine() != "arm64":
        raise BuildError("The macOS runtime builds on Apple Silicon only")
    pattern = PRESETS.get((system, architecture))
    if pattern is None:
        supported = ", ".join(arch for host, arch in PRESETS if host == system)
        raise BuildError(f"{architecture} is not a supported {system} runtime; choose {supported}")
    return architecture, pattern.format(config=configuration.lower())


def preset_binary_directory(preset):
    presets = json.loads((ROOT / "CMakePresets.json").read_text(encoding="utf-8"))
    by_name = {item["name"]: item for item in presets["configurePresets"]}
    current = by_name[preset]
    while "binaryDir" not in current:
        parent = current["inherits"]
        current = by_name[parent if isinstance(parent, str) else parent[0]]
    return Path(current["binaryDir"].replace("${sourceDir}", str(ROOT)))


def initialize_submodule():
    marker = ROOT / "src/external/regamedll/regamedll"
    if marker.is_dir():
        return
    if not (ROOT / ".git").exists():
        raise BuildError("src/external/regamedll is empty and this is not a git checkout; "
                         "download ReGameDLL_CS at the pinned commit into src/external/regamedll")
    log("Initializing the ReGameDLL submodule")
    run(["git", "submodule", "sync", "--", "src/external/regamedll"])
    run(["git", "submodule", "update", "--init", "src/external/regamedll"])


def find_visual_studio():
    roots = [os.environ.get("ProgramFiles(x86)"), os.environ.get("ProgramFiles")]
    for root in filter(None, roots):
        vswhere = Path(root) / "Microsoft Visual Studio/Installer/vswhere.exe"
        if vswhere.is_file():
            output = subprocess.run(
                [str(vswhere), "-latest", "-products", "*", "-requires",
                 "Microsoft.VisualStudio.Component.VC.Tools.x86.x64", "-property", "installationPath"],
                capture_output=True, text=True)
            location = output.stdout.strip().splitlines()
            if output.returncode == 0 and location:
                return Path(location[0])
    raise BuildError("Visual Studio or the C++ Build Tools were not found. Install the 'Desktop development "
                     "with C++' workload (MSVC and the Windows SDK) from https://visualstudio.microsoft.com/")


def msvc_environment(architecture):
    environment = dict(os.environ)
    if shutil.which("cl") and environment.get("VSCMD_ARG_TGT_ARCH", "").lower() == VSCMD_TARGET[architecture]:
        return environment
    installation = find_visual_studio()
    vcvars = installation / "VC/Auxiliary/Build/vcvarsall.bat"
    if not vcvars.is_file():
        raise BuildError(f"{vcvars} is missing; repair the Visual Studio C++ workload")
    log(f"Entering the MSVC {architecture} environment from {installation}")
    # shell=True runs cmd.exe /c with this line, which strips the outer quotes it adds.
    command = f'"{vcvars}" {VCVARS_ARCHITECTURE[architecture]} >nul && set'
    output = subprocess.run(command, capture_output=True, text=True, shell=True)
    if output.returncode != 0:
        raise BuildError("vcvarsall.bat failed:\n" + output.stdout + output.stderr)
    environment = {}
    for line in output.stdout.splitlines():
        name, separator, value = line.partition("=")
        if separator and name:
            environment[name] = value
    return environment


def xcode_environments():
    """The current developer directory first, then each installed Xcode app.

    xcrun and xcodebuild reach the Metal toolchain only through Xcode, so a machine whose
    xcode-select names the Command Line Tools still works when Xcode is installed.
    """
    yield dict(os.environ)
    for developer in sorted(Path("/Applications").glob("Xcode*.app/Contents/Developer")):
        environment = dict(os.environ)
        environment["DEVELOPER_DIR"] = str(developer)
        yield environment


def metal_found(environment):
    command = ["xcrun", "--toolchain", "Metal", "--find", "metal"]
    return subprocess.run(command, capture_output=True, text=True, env=environment).returncode == 0


def ensure_metal_toolchain():
    for environment in xcode_environments():
        if metal_found(environment):
            return
    for environment in xcode_environments():
        if subprocess.run(["xcodebuild", "-version"], capture_output=True, env=environment).returncode != 0:
            continue
        log("Installing Apple's offline Metal toolchain (xcodebuild -downloadComponent MetalToolchain)")
        installed = subprocess.run(["xcodebuild", "-downloadComponent", "MetalToolchain"], env=environment)
        if installed.returncode == 0 and metal_found(environment):
            return
    raise BuildError("The Metal toolchain is missing. Install Xcode, run "
                     "'xcodebuild -downloadComponent MetalToolchain', or rerun with --no-metal")


def find_tool(name, environment):
    location = shutil.which(name, path=environment.get("PATH") or environment.get("Path"))
    if location is None:
        hint = {"cmake": "https://cmake.org/download/ (3.25 or newer)",
                "ninja": "https://ninja-build.org/"}[name]
        if platform.system() == "Darwin":
            hint = f"'brew install {name}' or {hint}"
        raise BuildError(f"{name} was not found on PATH; install it from {hint}")
    return location


def check_cmake(cmake, environment):
    output = subprocess.run([cmake, "--version"], capture_output=True, text=True, env=environment).stdout
    match = re.search(r"(\d+)\.(\d+)", output)
    if not match or (int(match.group(1)), int(match.group(2))) < MINIMUM_CMAKE:
        raise BuildError("CMake {}.{} or newer is required; found: {}".format(
            *MINIMUM_CMAKE, output.splitlines()[0] if output else "unknown"))


def runtime_location(architecture, configuration, build_directory):
    if architecture == "x86":
        return ROOT / ("output-debug" if configuration == "Debug" else "output")
    return build_directory / "runtime" / configuration


def main():
    arguments = parse_arguments()
    check_python()
    system = platform.system()
    architecture, preset = select_preset(system, arguments.arch, arguments.config)
    build_directory = (arguments.build_dir or preset_binary_directory(preset)).resolve()
    log(f"{system} {architecture} {arguments.config}: preset {preset}, build directory {build_directory}")

    initialize_submodule()
    environment = dict(os.environ)
    configure_extra = list(arguments.cmake_arguments)
    if system == "Windows":
        environment = msvc_environment(architecture)
    elif arguments.no_metal:
        configure_extra.append("-DCSE_ENABLE_METAL=OFF")
    else:
        ensure_metal_toolchain()
    cmake = find_tool("cmake", environment)
    find_tool("ninja", environment)
    check_cmake(cmake, environment)

    configure = [cmake, "--preset", preset]
    if arguments.build_dir:
        configure += ["-B", build_directory]
    run(configure + configure_extra, environment)
    build = [cmake, "--build", build_directory, "--parallel"]
    if arguments.jobs:
        build.append(str(arguments.jobs))
    if arguments.target:
        build += ["--target", arguments.target]
    run(build, environment)
    log(f"Done. Runtime: {runtime_location(architecture, arguments.config, build_directory)}")


if __name__ == "__main__":
    try:
        main()
    except BuildError as error:
        print(f"[build] error: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.exit(130)
