#!/usr/bin/env python3
"""Run every test of this repository that applies to this machine.

    python3 tools/build.py                     build the game first; some tests load it
    python3 tools/test.py                      run every suite
    python3 tools/test.py native/demo tools    run only these suites
    python3 tools/test.py --without-build      leave out the suites that need the built game
    python3 tools/test.py --sanitize           run the CMake suites with address and undefined-behavior checks
    python3 tools/test.py --fuzz 60            search for new failures in each parser of untrusted data for 60 seconds

Each folder below tests/ with a CMake project is a suite and runs without being listed. tests/suites.json
holds what the others need: input paths, commands, or the reason why one cannot run. See docs/testing.md.
"""

import argparse
import contextlib
import json
import math
import os
import platform as host_platform
import re
import shutil
import signal
import subprocess
import sys
import tarfile
import tempfile
import time
from concurrent.futures import ThreadPoolExecutor, as_completed
from dataclasses import dataclass, field
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PLATFORMS = {"macos": "Darwin", "windows": "Windows"}
MACOS_DEPLOYMENT_TARGET = "14.0"
THIRD_PARTY = {("macos", "arm64"): "cse-arm64-macos", ("windows", "x64"): "x64-windows-static-md"}
SANITIZERS = "-fsanitize=address,undefined"
# The original code reads packed network and file data in place, which every supported processor allows.
SANITIZER_FLAGS = f"-O1 {SANITIZERS} -fno-sanitize=alignment -fno-sanitize-recover=all -fno-omit-frame-pointer"
# macOS keeps the address checks of global variables after a module is unloaded and fails when it is loaded again.
RELOAD_FLAGS = " -mllvm -asan-globals=0"
SUITE_TIMEOUT = 900  # seconds for each configure, build, test run or command of a suite
CASE_TIMEOUT = 300  # seconds for one CTest case without a limit of its own
CASE_SENSITIVE_IMAGE_SIZE = "64m"
DETAIL_LINES = 40
LANGUAGES = ("C", "CXX", "OBJC", "OBJCXX")
SUITE_FOLDERS = ("native", "fuzz")  # folders below tests/ that hold one suite in each of their own folders
FUZZ_CASE_TIMEOUT = 10  # seconds for one input; a parser that takes longer hangs the game
FUZZ_MEMORY_LIMIT = 2048  # megabytes
FUZZ_EXTRA_TIME = 120  # seconds for a fuzzer to load its inputs and to report
KEPT_FOLDERS = ("build", "corpus")
RECORDED_RESULTS = "windows-results.tar.xz"

ENTRY_KEYS = {
    "define": dict,         # CMake cache values
    "commands": list,       # commands to run after the CMake tests, or instead of them
    "env": dict,            # environment changes; null removes a variable
    "exclude": str,         # why the suite cannot run
    "exclude_tests": dict,  # CTest case -> why it cannot run
    "part_of": str,         # the suite that builds these sources
    "build_only": str,      # why a CMake suite registers no CTest cases
    "reloads_modules": bool,  # loads a module again after unloading it
    "directory": str,       # folder of a suite outside tests/
    "timeout": int,
}
REASONS = ("exclude", "build_only")
OVERLAYS = (*PLATFORMS, "sanitize")  # entries within an entry, for one platform or for --sanitize


class ListError(Exception):
    pass


class SuiteFailure(Exception):
    pass


@dataclass
class Suite:
    name: str
    directory: Path
    cmake: bool
    define: dict = field(default_factory=dict)
    commands: list = field(default_factory=list)
    env: dict = field(default_factory=dict)
    exclude: str = ""
    exclude_tests: dict = field(default_factory=dict)
    part_of: str = ""
    build_only: str = ""
    reloads_modules: bool = False
    timeout: int = SUITE_TIMEOUT


@dataclass
class Result:
    name: str
    state: str  # passed, failed, excluded or needs build
    detail: str = ""
    tests: int = 0
    seconds: float = 0


@dataclass
class Settings:
    root: Path
    platform: str
    architecture: str
    output: Path
    build: Path
    configuration: str = "Release"
    sanitize: bool = False
    without_build: bool = False
    fuzz: int = 0  # seconds for each fuzz target
    jobs: int = 2
    environment: dict = field(default_factory=lambda: dict(os.environ))
    case_sensitive: Path = None
    fuzzing_compiler: Path = None


def has_project(cmake_file):
    # A CMakeLists.txt without project() belongs to the folder above it.
    return re.search(r"(?mi)^\s*project\s*\(", cmake_file.read_text(encoding="utf-8")) is not None


def find_folders(root):
    tests = root / "tests"
    folders = [path for path in tests.iterdir() if path.name not in SUITE_FOLDERS]
    for name in SUITE_FOLDERS:
        if (tests / name).is_dir():
            folders += (tests / name).iterdir()
    names = {path.relative_to(tests).as_posix(): False for path in folders
             if path.is_dir() and any(item.name != "__pycache__" for item in path.iterdir())}
    for cmake_file in tests.rglob("CMakeLists.txt"):
        if has_project(cmake_file):
            names[cmake_file.parent.relative_to(tests).as_posix()] = True
    return names


def check_entry(name, entry):
    for key, value in entry.items():
        if key in OVERLAYS:
            check_entry(f"{name} ({key})", value)
        elif key not in ENTRY_KEYS:
            raise ListError(f"{name}: unknown key '{key}'")
        elif not isinstance(value, ENTRY_KEYS[key]):
            raise ListError(f"{name}: '{key}' must be a {ENTRY_KEYS[key].__name__}")
    reasons = [entry[key] for key in REASONS if key in entry] + list(entry.get("exclude_tests", {}).values())
    if any(not reason.strip() for reason in reasons):
        raise ListError(f"{name}: write the reason")


def load_suites(root, list_file, platform, sanitize=False):
    entries = json.loads(list_file.read_text(encoding="utf-8"))
    folders = find_folders(root)
    suites = []
    for name in sorted(set(folders) | set(entries)):
        entry = entries.get(name, {})
        check_entry(name, entry)
        directory = root / entry["directory"] if "directory" in entry else root / "tests" / name
        if not directory.is_dir() or (name not in folders and "directory" not in entry):
            raise ListError(f"{name}: listed in {list_file.name}, but the suite does not exist")
        values = {key: value for key, value in entry.items() if key not in OVERLAYS and key != "directory"}
        for overlay in (platform, "sanitize") if sanitize else (platform,):
            for key, value in entry.get(overlay, {}).items():
                values[key] = {**values.get(key, {}), **value} if isinstance(value, dict) else value
        suite = Suite(name=name, directory=directory, cmake=folders.get(name, False), **values)
        if suite.part_of and suite.part_of not in folders:
            raise ListError(f"{name}: '{suite.part_of}' does not exist")
        if not (suite.cmake or suite.commands or suite.exclude or suite.part_of):
            raise ListError(f"{name}: no CMake project; add its commands or the reason to exclude it "
                            f"to {list_file.name}")
        suites.append(suite)
    return [suite for suite in suites if not suite.part_of]


def built_library(settings, *names):
    runtime = settings.build / "runtime" / settings.configuration
    for name in names:
        for path in (runtime / name, *sorted(settings.build.glob(f"lib/{settings.configuration}/**/{name}"))):
            if path.is_file():
                return path
    raise SuiteFailure(f"{' or '.join(names)} is missing below {settings.build}; run tools/build.py")


def build_configuration(directory):
    """Release or Debug, as the game in this folder was built."""
    cache = directory / "CMakeCache.txt"
    text = cache.read_text(errors="replace") if cache.is_file() else ""
    match = re.search(r"^CMAKE_BUILD_TYPE:\w+=(\w+)$", text, re.MULTILINE)
    return match[1] if match else "Release"


def cached_path(settings, variable):
    """A tool that the game build found, such as Apple's separately installed Metal compiler."""
    cache = (settings.build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    match = re.search(rf"^{variable}:\w+=(.+)$", cache, re.MULTILINE)
    if not match:
        raise StopIteration
    return Path(match.group(1))


def build_inputs(settings):
    """Paths that exist only after tools/build.py, by placeholder name."""
    windows = settings.platform == "windows"
    sdl = settings.build / "dependencies/SDL3"
    return {
        "build": lambda: settings.build,
        "database": lambda: settings.build / "compile_commands.json",
        "runtime": lambda: settings.build / "runtime" / settings.configuration,
        "sdl_library": lambda: built_library(settings, "SDL3.lib" if windows else "libSDL3.0.dylib"),
        "sdl_runtime": lambda: built_library(settings, "SDL3.dll" if windows else "libSDL3.0.dylib"),
        "sdl_source": lambda: next(sdl.glob("source/SDL3-*")),
        "metal_compiler": lambda: cached_path(settings, "CSE_METAL_COMPILER"),
        "metal_linker": lambda: cached_path(settings, "CSE_METAL_LINKER"),
        "sdl_config": lambda: next(sdl.glob("upstream/include-config-*/build_config")),
    }


def tree_inputs(settings, suite, work):
    return {
        "root": settings.root,
        "suite": suite.directory,
        "work": work,
        "python": sys.executable,
        "third_party": third_party(settings),
        "case_sensitive": settings.case_sensitive or "",
    }


def recorded_results(suite, work):
    """Unpack the Windows results that a suite compares its own with."""
    archive = suite.directory / RECORDED_RESULTS
    if not archive.is_file():
        raise SuiteFailure(f"{archive} is missing")
    target = work / "recorded"
    with tarfile.open(archive) as files:
        files.extractall(target, filter="data")
    return target


def third_party(settings):
    name = THIRD_PARTY.get((settings.platform, settings.architecture), "unsupported")
    return settings.root / "src/external/installed" / name


def placeholders(suite):
    texts = [*suite.define.values(), *(value for value in suite.env.values() if value is not None),
             *(part for command in suite.commands for part in command)]
    return {name for text in texts for name in re.findall(r"\{(\w+)\}", str(text))}


def resolve_inputs(settings, suite, work):
    inputs = tree_inputs(settings, suite, work)
    built = build_inputs(settings)
    for name in placeholders(suite):
        if name in inputs:
            continue
        if name == "recorded":
            inputs[name] = recorded_results(suite, work)
            continue
        if name not in built:
            raise SuiteFailure(f"unknown input {{{name}}} in the suite list")
        if not (settings.build / "compile_commands.json").is_file():
            raise SuiteFailure(f"needs the built game, and {settings.build} has none. Run tools/build.py first, "
                               "or leave these suites out with --without-build")
        try:
            inputs[name] = built[name]()
        except StopIteration:
            raise SuiteFailure(f"{{{name}}} was not found below {settings.build}") from None
    return {name: Path(value).as_posix() if isinstance(value, Path) else value for name, value in inputs.items()}


def substitute(text, inputs):
    return re.sub(r"\{(\w+)\}", lambda match: str(inputs[match.group(1)]), str(text))


def stop(process):
    if os.name == "nt":
        subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], capture_output=True)
    else:
        with contextlib.suppress(ProcessLookupError):
            os.killpg(process.pid, signal.SIGKILL)
    process.wait()


def execute(command, log, environment, timeout, cwd):
    """Run one command, add its output to the suite's log and return that output."""
    command = [str(part) for part in command]
    with log.open("a", encoding="utf-8", errors="replace") as stream:
        stream.write(f"\n$ {subprocess.list2cmdline(command)}\n")
        stream.flush()
        start = stream.tell()
        # A process group of its own lets a timeout stop compilers and tests below the command, too.
        process = subprocess.Popen(command, stdin=subprocess.DEVNULL, stdout=stream, stderr=subprocess.STDOUT,
                                   env=environment, cwd=cwd, start_new_session=os.name != "nt")
        try:
            code = process.wait(timeout=timeout)
        except subprocess.TimeoutExpired:
            stop(process)
            raise SuiteFailure(f"{Path(command[0]).name} did not finish in {timeout} seconds") from None
        except BaseException:
            stop(process)
            raise
    with log.open("rb") as stream:
        stream.seek(start)
        output = stream.read().decode("utf-8", errors="replace")
    if code != 0:
        raise SuiteFailure(f"{Path(command[0]).name} failed with exit code {code}\n"
                           + "\n".join(output.strip().splitlines()[-DETAIL_LINES:]))
    return output


def configure_arguments(settings, suite, inputs):
    values = {
        "CMAKE_BUILD_TYPE": "Debug" if settings.sanitize else settings.configuration,
        "CMAKE_EXPORT_COMPILE_COMMANDS": "ON",
        "CSE_TARGET_ARCH": settings.architecture,
        "CSE_NATIVE_THIRD_PARTY_PREFIX": third_party(settings).as_posix(),
        "CSE_FREETYPE_PREFIX": third_party(settings).as_posix(),
        "CSE_SDL_INCLUDE": (settings.root / "src/external/SDL3/include").as_posix(),
        "Python3_EXECUTABLE": Path(sys.executable).as_posix(),
    }
    # CMake's own flags for a release define NDEBUG, which removes every check that is an assert.
    optimization = "/O2 /Ob2" if settings.platform == "windows" else "-O3"
    values.update({f"CMAKE_{language}_FLAGS_RELEASE": optimization for language in LANGUAGES})
    if settings.platform == "macos":
        values["CMAKE_OSX_ARCHITECTURES"] = settings.architecture
        values["CMAKE_OSX_DEPLOYMENT_TARGET"] = MACOS_DEPLOYMENT_TARGET
    if settings.sanitize:
        flags = SANITIZER_FLAGS + (RELOAD_FLAGS if suite.reloads_modules else "")
        values.update({f"CMAKE_{language}_FLAGS": flags for language in LANGUAGES})
        values.update({f"CMAKE_{kind}_LINKER_FLAGS": SANITIZERS for kind in ("EXE", "SHARED", "MODULE")})
    values.update({name: substitute(value, inputs) for name, value in suite.define.items()})
    return [f"-D{name}={value}" for name, value in values.items()]


def run_cmake_suite(settings, suite, inputs, work, run):
    build = work / "build"
    run(["cmake", "-S", suite.directory, "-B", build, "-G", "Ninja", *configure_arguments(settings, suite, inputs)])
    run(["cmake", "--build", build, "--parallel", settings.jobs])
    listing = json.loads(run(["ctest", "--test-dir", build, "--show-only=json-v1"]))
    cases = [case["name"] for case in listing["tests"]]
    unknown = sorted(set(suite.exclude_tests) - set(cases))
    if unknown:
        raise SuiteFailure(f"excluded cases do not exist: {', '.join(unknown)}")
    if not cases:
        if suite.build_only or suite.commands:
            return 0
        raise SuiteFailure("registers no tests")
    if suite.build_only:
        raise SuiteFailure("is listed as build_only, but registers tests")
    command = ["ctest", "--test-dir", build, "--output-on-failure", "--no-tests=error", "--timeout", CASE_TIMEOUT]
    if suite.exclude_tests:
        command += ["--exclude-regex", "^(" + "|".join(re.escape(name) for name in suite.exclude_tests) + ")$"]
    run(command)
    return len(cases) - len(suite.exclude_tests)


def find_fuzzing_compiler():
    """A Clang with libFuzzer, which Apple's does not include."""
    candidates = [os.environ.get("CXX"), "/opt/homebrew/opt/llvm/bin/clang++", "/usr/local/opt/llvm/bin/clang++"]
    for path in filter(None, candidates):
        found = shutil.which(path)
        if not found:
            continue
        runtime = subprocess.run([found, "-print-runtime-dir"], capture_output=True, text=True).stdout.strip()
        if runtime and any(Path(runtime).glob("libclang_rt.fuzzer*")):
            return Path(found)
    raise ListError("--fuzz needs a Clang with libFuzzer; run 'brew install llvm', or set CXX to one")


def run_fuzzer(settings, suite, inputs, work, run):
    compiler = settings.fuzzing_compiler
    build = work / "build"
    corpus = work / "corpus"
    corpus.mkdir(exist_ok=True)
    run(["cmake", "-S", suite.directory, "-B", build, "-G", "Ninja", *configure_arguments(settings, suite, inputs),
         "-DCSE_FUZZ_ENGINE=ON", f"-DCMAKE_CXX_COMPILER={compiler}",
         f"-DCMAKE_C_COMPILER={compiler.with_name(compiler.name.replace('++', ''))}"])
    run(["cmake", "--build", build, "--parallel", settings.jobs])
    fuzzers = sorted(path for path in (build / "fuzzers").iterdir() if path.is_file())
    for fuzzer in fuzzers:
        failure = work / f"{fuzzer.stem}-failure-"
        try:
            run([fuzzer, f"-max_total_time={settings.fuzz}", f"-timeout={FUZZ_CASE_TIMEOUT}",
                 f"-rss_limit_mb={FUZZ_MEMORY_LIMIT}", f"-artifact_prefix={failure}", "-print_final_stats=1",
                 corpus, suite.directory / "inputs"])
        except SuiteFailure as error:
            inputs_found = sorted(work.glob(f"{failure.name}*"))
            for path in inputs_found:
                # The next search starts with it, and so fails until the parser is fixed.
                shutil.copy(path, corpus)
            saved = ", ".join(str(path) for path in inputs_found) or "none"
            raise SuiteFailure(f"found a failure. Input: {saved}\nFix the parser and keep the input in "
                               f"{suite.directory.relative_to(settings.root) / 'inputs'}.\n{error}") from None
    return len(fuzzers)


def suite_environment(settings, suite, inputs, work):
    player = work / "player"
    player.mkdir()
    environment = dict(settings.environment)
    environment.update({
        # Keeps the player's own settings out of reach, and tests away from screens and sound devices.
        "CSE_USER_DATA_DIR": str(player), "CSE_PREFERENCES_DIR": str(player),
        "SDL_VIDEO_DRIVER": "dummy", "SDL_AUDIO_DRIVER": "dummy",
        "SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "dummy",
        # A suite that needs the real video driver must not take the keyboard from the person at this Mac.
        "SDL_MAC_BACKGROUND_APP": "1",
        "PYTHONDONTWRITEBYTECODE": "1", "PYTHONUTF8": "1",
        # Some suites build with sanitizers on their own. Without this, undefined behavior would only be printed.
        "UBSAN_OPTIONS": "print_stacktrace=1:halt_on_error=1",
    })
    if settings.platform == "windows":
        # Windows looks for the game's DLLs, such as SDL, beside the test program and then here.
        runtime = settings.build / "runtime" / settings.configuration
        path = next((name for name in environment if name.upper() == "PATH"), "PATH")
        environment[path] = os.pathsep.join([str(runtime), environment.get(path, "")])
    for name, value in suite.env.items():
        if value is None:
            environment.pop(name, None)
        else:
            environment[name] = substitute(value, inputs)
    return environment


def run_suite(settings, suite):
    start = time.monotonic()

    def result(state, detail="", tests=0):
        return Result(suite.name, state, detail, tests, time.monotonic() - start)

    if suite.exclude:
        return result("excluded", suite.exclude)
    if settings.sanitize and not suite.cmake:
        return result("excluded", "Has no CMake project to build with memory checks.")
    if settings.fuzz and suite.define.get("CMAKE_BUILD_TYPE") is None:
        # An optimized program tries many more inputs.
        suite.define["CMAKE_BUILD_TYPE"] = "Release"
    if settings.without_build and placeholders(suite) & set(build_inputs(settings)):
        return result("needs build")
    work = settings.output / suite.name.replace("/", "-")
    work.parent.mkdir(parents=True, exist_ok=True)
    if work.exists():
        # The last run's build folder makes this run fast, and its fuzzing inputs save a search. The rest starts empty.
        for path in work.iterdir():
            if path.name not in KEPT_FOLDERS:
                remove(path)
    work.mkdir(exist_ok=True)
    log = work / "log.txt"
    try:
        inputs = resolve_inputs(settings, suite, work)
        environment = suite_environment(settings, suite, inputs, work)

        timeout = max(suite.timeout, settings.fuzz + FUZZ_EXTRA_TIME) if settings.fuzz else suite.timeout

        def run(command):
            return execute(command, log, environment, timeout, work)

        if settings.fuzz:
            return result("passed", tests=run_fuzzer(settings, suite, inputs, work, run))
        tests = run_cmake_suite(settings, suite, inputs, work, run) if suite.cmake else 0
        if not settings.sanitize:
            for command in suite.commands:
                run([substitute(part, inputs) for part in command])
                tests += 1
        return result("passed", tests=tests)
    except SuiteFailure as failure:
        return result("failed", str(failure))


def turn_off_error_boxes():
    """Let a program that crashes or misses a DLL fail at once. Programs started from here inherit this."""
    if os.name == "nt":
        import ctypes

        fail_critical_errors, no_crash_box, no_open_file_box = 0x0001, 0x0002, 0x8000
        ctypes.windll.kernel32.SetErrorMode(fail_critical_errors | no_crash_box | no_open_file_box)


def remove(path):
    if path.is_dir() and not path.is_symlink():
        for item in path.iterdir():
            remove(item)
        path.rmdir()
    else:
        path.unlink()


def parallel_suites(settings, processors):
    # A fuzzer uses one processor for most of its time, a suite as many as it has compile jobs.
    return processors if settings.fuzz else math.ceil(processors / settings.jobs)


def run_suites(suites, settings, report=lambda result: None):
    results = []
    with ThreadPoolExecutor(max_workers=parallel_suites(settings, os.cpu_count() or 1)) as pool:
        for future in as_completed([pool.submit(run_suite, settings, suite) for suite in suites]):
            results.append(future.result())
            report(results[-1])
    return sorted(results, key=lambda result: result.name)


@contextlib.contextmanager
def case_sensitive_directory(settings, suites):
    """A folder on a case-sensitive volume, for the suites that ask for one."""
    if not any("case_sensitive" in placeholders(suite) and not suite.exclude for suite in suites):
        yield None
        return
    if settings.platform != "macos":
        directory = settings.output / "case-sensitive"
        directory.mkdir(parents=True, exist_ok=True)
        yield directory
        return
    with tempfile.TemporaryDirectory() as temporary:
        image = Path(temporary) / "volume.dmg"
        volume = Path(temporary) / "volume"
        subprocess.run(["hdiutil", "create", "-quiet", "-size", CASE_SENSITIVE_IMAGE_SIZE, "-fs",
                        "Case-sensitive APFS", "-volname", "CSE tests", image], check=True)
        subprocess.run(["hdiutil", "attach", "-quiet", "-nobrowse", "-mountpoint", volume, image], check=True)
        try:
            yield volume
        finally:
            subprocess.run(["hdiutil", "detach", "-quiet", "-force", volume], check=True)


def select_suites(suites, names):
    if not names:
        return suites
    known = {suite.name for suite in suites}
    selected = {name for wanted in names for name in known
                if name == wanted.strip("/") or name.startswith(wanted.strip("/") + "/")}
    unknown = [wanted for wanted in names
               if not any(name == wanted.strip("/") or name.startswith(wanted.strip("/") + "/") for name in known)]
    if unknown:
        raise ListError(f"no such suite: {', '.join(unknown)}")
    return [suite for suite in suites if suite.name in selected]


def print_result(result):
    if result.state in ("passed", "failed"):
        print(f"{result.state.upper():7}{result.name}  ({result.tests} tests, {result.seconds:.0f} s)", flush=True)
    if result.state == "failed":
        print("\n".join("       " + line for line in result.detail.splitlines()), flush=True)


def summary_lines(results):
    states = [result.state for result in results]
    yield (f"{states.count('passed')} suites passed with {sum(result.tests for result in results)} tests, "
           f"{states.count('failed')} failed, {states.count('excluded')} excluded, "
           f"{states.count('needs build')} left out because they need the built game")
    for result in results:
        if result.state == "failed":
            yield f"FAILED {result.name}: {result.detail.splitlines()[0]}"


def parse_arguments(arguments=None):
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0], epilog=__doc__.split("\n\n", 1)[1],
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("suites", nargs="*", help="suites or folders of suites (default: all)")
    parser.add_argument("--list", action="store_true", help="list the suites and the reasons for exclusions")
    parser.add_argument("--sanitize", action="store_true",
                        help="build the CMake suites with address and undefined-behavior checks")
    parser.add_argument("--fuzz", type=int, default=0, metavar="SECONDS",
                        help="search for new failures in each fuzz target for this long")
    parser.add_argument("--without-build", action="store_true", help="leave out suites that need the built game")
    parser.add_argument("--build-dir", type=Path, help="build directory of the game (default: that of tools/build.py)")
    parser.add_argument("--output", type=Path, help="folder for test builds and logs (default: build/tests)")
    parser.add_argument("--jobs", type=int, default=2, help="compile jobs per suite (default: 2)")
    return parser.parse_args(arguments)


def create_settings(arguments):
    sys.path.insert(0, str(ROOT / "tools"))
    import build

    platform = next((name for name, system in PLATFORMS.items() if system == host_platform.system()), None)
    if platform is None:
        raise ListError(f"tests do not run on {host_platform.system()}")
    if platform == "windows" and (arguments.sanitize or arguments.fuzz):
        raise ListError("--sanitize and --fuzz need Clang or GCC; run it on macOS")
    architecture = build.DEFAULT_ARCHITECTURE.get(host_platform.system(), "x64")
    game = arguments.build_dir
    if game is None:
        game = build.preset_binary_directory(build.select_preset(host_platform.system(), None, "Release")[1])
    environment = build.msvc_environment(architecture) if platform == "windows" else dict(os.environ)
    configuration = build_configuration(game)
    mode = "fuzz" if arguments.fuzz else "sanitize" if arguments.sanitize else configuration.lower()
    output = arguments.output or ROOT / "build/tests" / mode
    return Settings(root=ROOT, platform=platform, architecture=architecture, output=output.resolve(),
                    build=game.resolve(), configuration=configuration,
                    sanitize=arguments.sanitize or arguments.fuzz > 0,
                    fuzz=arguments.fuzz, fuzzing_compiler=find_fuzzing_compiler() if arguments.fuzz else None,
                    without_build=arguments.without_build, jobs=arguments.jobs, environment=environment)


def main():
    arguments = parse_arguments()
    settings = create_settings(arguments)
    suites = select_suites(load_suites(ROOT, ROOT / "tests/suites.json", settings.platform,
                                       settings.sanitize), arguments.suites)
    if settings.fuzz:
        suites = [suite for suite in suites if suite.name.startswith("fuzz/")]
    if arguments.list:
        for suite in suites:
            print(f"{suite.name}: excluded, {suite.exclude}" if suite.exclude else suite.name)
        return 0
    turn_off_error_boxes()
    with case_sensitive_directory(settings, suites) as settings.case_sensitive:
        results = run_suites(suites, settings, print_result)
    print()
    print("\n".join(summary_lines(results)))
    print(f"Logs: {settings.output}")
    return 1 if any(result.state == "failed" for result in results) else 0


if __name__ == "__main__":
    try:
        sys.exit(main())
    except ListError as error:
        print(f"[test] error: {error}", file=sys.stderr)
        sys.exit(1)
    except KeyboardInterrupt:
        sys.exit(130)
