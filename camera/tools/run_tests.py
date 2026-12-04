"""Build and run the free camera's and the attach row's unit tests.

    python camera/tools/run_tests.py

Three binaries, because there are three things that cannot be checked in game:

  * the camera core - the maths, the ini parser, the toggle/movement state machine, the
    attached pose and the menu/camera hand-over: plain C, no Windows calls;
  * the menu row - which way its switch goes, what a click means while the camera is
    still answering, and whether it follows a camera that let go on its own: the menu's
    own model, with the camera replaced by plain variables;
  * the whole path - the real row, the real hand-over and the real fc_attach, with only
    the game replaced: a click reaches the camera, an ask made before the camera is up
    is kept, and a camera that lets go puts the row back.

Any C99/C++17 compiler works; this looks for cc / gcc / clang and c++ / g++ / clang++,
and says so if none is installed.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
SRC = os.path.join(ROOT, "src")
PATCH = os.path.join(ROOT, "patch")


def find(names):
    for name in names:
        path = shutil.which(name)
        if path:
            return path
    return None


def run(cmd, exe, cwd=None):
    build = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)
    if build.returncode != 0:
        print(" ".join(cmd))
        print(build.stdout)
        print(build.stderr)
        return False
    if build.stderr.strip():
        print(build.stderr.strip())
    result = subprocess.run([exe], capture_output=True, text=True)
    sys.stdout.write(result.stdout)
    sys.stderr.write(result.stderr)
    return result.returncode == 0


def main():
    cc = find(("cc", "gcc", "clang"))
    cxx = find(("c++", "g++", "clang++"))
    if not cc or not cxx:
        print("no C/C++ compiler found (cc / gcc / clang); cannot build the tests")
        return 2

    work = tempfile.mkdtemp(prefix="freecam-tests-")
    ok = True

    core = os.path.join(work, "test_freecam.exe" if os.name == "nt" else "test_freecam")
    cmd = [cc, "-std=c99", "-O2", "-Wall", "-Wextra", "-o", core,
           os.path.join(SRC, "freecam.c"),
           os.path.join(SRC, "freecam_bus.c"),
           os.path.join(SRC, "test_freecam.c"), "-lm"]
    print("== camera core")
    ok = run(cmd, core) and ok

    row = os.path.join(work, "test_attach_menu.exe" if os.name == "nt" else "test_attach_menu")
    cmd = [cxx, "-std=c++17", "-O2", "-Wall", "-Wextra", "-DTWMENU_TEST",
           "-I", PATCH, "-o", row,
           os.path.join(PATCH, "test_attach_menu.cpp"),
           os.path.join(PATCH, "freecam_attach_menu.cpp"),
           os.path.join(PATCH, "freecam_attach_menu_core.cpp"),
           os.path.join(PATCH, "menu_core_test.cpp")]
    print("== attach row")
    ok = run(cmd, row) and ok

    bus = os.path.join(work, "test_attach_bus.exe" if os.name == "nt" else "test_attach_bus")
    cmd = [cxx, "-std=c++17", "-O2", "-Wall", "-Wextra",
           "-I", SRC, "-I", PATCH, "-o", bus,
           os.path.join(PATCH, "test_attach_bus.cpp"),
           os.path.join(PATCH, "freecam_attach_menu.cpp"),
           os.path.join(PATCH, "freecam_attach_menu_core.cpp"),
           os.path.join(PATCH, "menu_core_test.cpp"),
           os.path.join(SRC, "freecam_bus.cpp"),
           os.path.join(SRC, "freecam_glue.cpp"), "-lm"]
    print("== menu -> camera path")
    ok = run(cmd, bus) and ok

    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
