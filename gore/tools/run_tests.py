"""Build and run the gore mod's tests.

    python3 gore/tools/run_tests.py [path/to/TriadWars.exe]

Three binaries, because there are three things that cannot be checked in game:

  * the gore core - the amplification and decal formulas at both ends of the
    intensity slider, the splatter ring's order and expiry, and the seeded
    blob layout: plain C++17, no Windows, no game;
  * the menu rows - which way each switch goes, what a click does, that a
    failed signature scan puts the master switch back to off, and that every
    switch follows the runtime rather than the last click: the menu's own
    model, with the hook installer replaced by gore_core's state;
  * the signatures - gore_signatures.h re-audited byte for byte against a
    real TriadWars.exe (the string, the LEA, the .pdata function, the
    prologue, the stolen instructions).

The signature audit needs TriadWars.exe: pass its path, set TW_EXE, or put it
in one of the locations test_signatures.py searches.

Any C++17 compiler works; this looks for c++ / g++ / clang++ and says so if
none is installed.
"""
import os
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
GORE = os.path.normpath(os.path.join(HERE, ".."))


def find(names):
    for name in names:
        path = shutil.which(name)
        if path:
            return path
    return None


def run(cmd, exe):
    build = subprocess.run(cmd, capture_output=True, text=True)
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
    cxx = find(("c++", "g++", "clang++"))
    if not cxx:
        print("no C++ compiler found (c++ / g++ / clang++); cannot build the tests")
        return 2

    work = tempfile.mkdtemp(prefix="gore-tests-")
    ok = True

    common = ["-std=c++17", "-O2", "-Wall", "-Wextra", "-DTWMENU_TEST",
              "-I", GORE, "-iquote", os.path.join(GORE, "tests")]
    sources_core = [
        os.path.join(GORE, "gore_core.cpp"),
        os.path.join(GORE, "gore_menu.cpp"),
        os.path.join(GORE, "tests", "menu_core_test.cpp"),
    ]

    core = os.path.join(work, "test_gore_core")
    cmd = [cxx] + common + ["-o", core,
           os.path.join(GORE, "tests", "test_gore_core.cpp")] + sources_core
    print("== gore core")
    ok = run(cmd, core) and ok

    row = os.path.join(work, "test_gore_menu")
    cmd = [cxx] + common + ["-o", row,
           os.path.join(GORE, "tests", "test_gore_menu.cpp")] + sources_core
    print("== gore menu rows")
    ok = run(cmd, row) and ok

    print("== signatures vs the real executable")
    py = sys.executable or "python3"
    cmd = [py, os.path.join(GORE, "tests", "test_signatures.py")]
    if len(sys.argv) > 1:
        cmd.append(sys.argv[1])
    build = subprocess.run(cmd, text=True)
    ok = (build.returncode == 0) and ok

    print()
    print("ALL PASS" if ok else "FAILURES")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
