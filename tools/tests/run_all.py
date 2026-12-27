"""Run every test file of this folder, several at a time, because each spends most of its time on CMake."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import sys

DIRECTORY = Path(__file__).resolve().parent
PARALLEL_FILES = 5


def run(path):
    return path, subprocess.run([sys.executable, "-m", "unittest", path.stem], cwd=DIRECTORY, text=True,
                                encoding="utf-8", errors="replace", stdout=subprocess.PIPE, stderr=subprocess.STDOUT)


failed = []
with ThreadPoolExecutor(PARALLEL_FILES) as pool:
    for path, result in pool.map(run, sorted(DIRECTORY.glob("test_*.py"))):
        print(f"{path.name}\n{result.stdout}", flush=True)
        if result.returncode != 0:
            failed.append(path.name)
if failed:
    sys.exit(f"Failed: {', '.join(failed)}")
