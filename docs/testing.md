# Testing

One command runs every test that applies to the machine:

```sh
python3 -m pip install -r tests/requirements.txt
python3 tools/build.py
python3 tools/test.py
```

Tests run on macOS and Windows. Each folder below `tests/` is a suite, and so is `tools/tests`. The last lines count
what passed, failed and was left out, and any failure makes the command fail. Each suite keeps its build and its log
in `build/tests/release/<suite>/`.

| Command | Use |
| --- | --- |
| `tools/test.py native/bsp_loading music` | Run only these suites |
| `tools/test.py --list` | List the suites, with the reasons for those that are excluded |
| `tools/test.py --without-build` | Leave out the suites that need the built game |
| `tools/test.py --sanitize` | Build the CMake suites with address and undefined-behavior checks (macOS) |
| `tools/test.py --fuzz 60` | Search every fuzz target for new failures, 60 seconds each (macOS, `brew install llvm`) |
| `tools/test.py --build-dir <folder>` | Test another build of the game |

Suites run with dummy SDL video and sound drivers and with empty folders for the player's settings, so they do not
touch your own. A suite that needs the real video driver keeps its windows hidden.

Nothing runs the tests on GitHub, and a release does not wait for them. Run them before a release, on macOS and
Windows, and once with `--sanitize`.

## Fuzz targets

`tests/fuzz/` feeds changed and damaged data to the code that reads what a server, a player or a downloaded file
supplies. Each folder there is a suite with one or more programs and the folder `inputs/`, which holds small valid files
and every input that once caused a failure. A normal test run tries the saved inputs and then a fixed number of changed
copies, the same ones every time.

`--fuzz` uses Clang's libFuzzer, which looks for inputs that reach new code. When it finds a failure:

1. Copy the input that it names to `inputs/` of that target, under a name that says what is wrong with it. Now a normal
   test run fails, too.
2. Fix the parser and commit both.

For a new target, copy `tests/fuzz/wad/`. It compiles the production source, resets all state for each input and then
uses the result as the game does. Refusing an input is fine; reading or writing outside a buffer, undefined behavior, a
leak or taking longer than 10 seconds is not.

## String calls without a size limit

`tools/unsafe_string_calls.py` counts calls such as `strcpy` and `sprintf` in each source file and compares them with
`tools/unsafe_string_calls.json`. A test fails when a file gains one. After removing some, run it with `--update`.

## Adding a suite

A new folder with a `CMakeLists.txt` that registers CTest cases runs without further setup. Everything else goes into
`tests/suites.json`, which holds one entry per suite. The runner refuses to start when a folder without a CMake
project has no entry.

| Key | Meaning |
| --- | --- |
| `define` | CMake cache values |
| `commands` | Commands to run after the CMake tests, or instead of them |
| `env` | Environment changes; `null` removes a variable |
| `exclude` | Why the suite cannot run |
| `exclude_tests` | CTest cases that cannot run, each with the reason |
| `build_only` | Why a CMake suite registers no CTest cases |
| `reloads_modules` | `true` when a test loads a module again after unloading it, so that memory checks leave out global variables |
| `part_of` | The suite that uses the sources in this folder |
| `directory` | Folder of a suite outside `tests/` |
| `timeout` | Seconds for each step, 900 by default |
| `macos`, `windows`, `sanitize` | Values for one platform, or for runs with memory checks |

Values can name inputs in braces: `{root}`, `{suite}`, `{work}` (an empty folder for output), `{python}`,
`{third_party}`, `{case_sensitive}` (a folder that distinguishes case) and `{recorded}` (the unpacked
`windows-results.tar.xz` of the suite, results of the original Windows code). These come from the built game:
`{build}`, `{database}`, `{runtime}`, `{sdl_library}`, `{sdl_runtime}`, `{sdl_source}`, `{sdl_config}`,
`{metal_compiler}` and `{metal_linker}`.

A missing input is a failure, not a skipped test. Exclude a suite only when it cannot run without a person, real
devices, Steam or files that the repository may not contain, or when its code is not part of that platform's game.
