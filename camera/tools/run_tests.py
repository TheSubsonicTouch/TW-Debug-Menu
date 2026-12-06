"""Build and run the free camera's and the attach row's unit tests.

    python camera/tools/run_tests.py

Seven binaries, because there are seven things that cannot be checked in game:

  * the camera core - the maths, the ini parser, the toggle/movement state machine, the
    attached pose and the menu/camera hand-over: plain C, no Windows calls;
  * the menu row - which way its switch goes, what a click means while the camera is
    still answering, and whether it follows a camera that let go on its own: the menu's
    own model, with the camera replaced by plain variables;
  * the whole path - the real row, the real hand-over and the real fc_attach, with only
    the game replaced: a click reaches the camera, an ask made before the camera is up
    is kept, and a camera that lets go puts the row back;
  * the session page - the LAN session protocol and the Session page's rows, including
    the parser against hostile input: a port open to the LAN is the one place another
    machine's bytes reach this one;
  * the weather page - the presets, the flakes' closed-form fall at any frame rate, the
    numbers the rows accept, and the shader's text against what the C++ uploads to it;
  * the session over a socket - the real session_net.cpp, over real UDP on the loopback:
    a HELLO, the joiner's published turf arriving on the host's roster, a wrong password
    refused, junk ignored, and the port given back;
  * the unlock press - the real unlock_all_content.cpp, with the menu's own JSON tree and
    filesystem helpers behind it: a fresh profile is flagged, a played one is left alone,
    and the local server then fills the profile from the same files (that last check runs
    the server's python on the result, so the two halves are checked against each other).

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


def run(cmd, exe, cwd=None, args=()):
    build = subprocess.run(cmd, capture_output=True, text=True, cwd=cwd)
    if build.returncode != 0:
        print(" ".join(cmd))
        print(build.stdout)
        print(build.stderr)
        return False
    if build.stderr.strip():
        print(build.stderr.strip())
    result = subprocess.run([exe] + list(args), capture_output=True, text=True)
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

    # The Session page: the LAN session protocol and the page's rows. One UDP port is the
    # only thing between two players, so the parser is run against hostile input here, and
    # the page is checked the way a player sees it - what each row says in each state, and
    # what Enter does to it. No sockets and no window, so this runs anywhere.
    sessions = os.path.join(work, "test_session.exe" if os.name == "nt" else "test_session")
    cmd = [cxx, "-std=c++17", "-O2", "-Wall", "-Wextra", "-DTW_SESSION_TEST",
           "-I", PATCH, "-o", sessions,
           os.path.join(PATCH, "test_session.cpp"),
           os.path.join(PATCH, "session_core.cpp"),
           os.path.join(PATCH, "session_menu.cpp")]
    print("== session page")
    ok = run(cmd, sessions) and ok

    # The Weather page: the presets, the fall's arithmetic, the shader's text. Its menu half
    # is compiled out here (TW_WEATHER_TEST), the same way the Session page's is.
    weather = os.path.join(work, "test_weather")
    cmd = [cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-DTW_WEATHER_TEST", "-I", PATCH,
           "-o", weather, os.path.join(PATCH, "test_weather.cpp"),
           os.path.join(PATCH, "weather_core.cpp"), os.path.join(PATCH, "weather_menu.cpp")]
    print("== weather page")
    ok = run(cmd, weather) and ok

    # The same page over a real UDP socket. session_net.cpp is the DLL's only socket code,
    # and it is Windows code; this compiles it against a small Winsock->POSIX shim (a macro
    # per call, no logic) so the host half can be driven by datagrams here. It is skipped on
    # Windows, where the real thing builds instead (build_dll.sh).
    if os.name != "nt":
        posix_net = os.path.join(work, "session_net_posix.cpp")
        text = open(os.path.join(PATCH, "session_net.cpp"), encoding="utf-8").read()
        text = (text.replace("#define WIN32_LEAN_AND_MEAN", "")
                    .replace("#include <winsock2.h>", '#include "posix/winsock_shim.h"')
                    .replace("#include <ws2tcpip.h>", "")
                    .replace('#pragma comment(lib, "ws2_32.lib")', "")
                    .replace("if (bind(sock,", "if (posix_bind(sock,"))
        with open(posix_net, "w", encoding="utf-8") as f:
            f.write(text)
        socktest = os.path.join(work, "test_session_socket")
        cmd = [cxx, "-std=c++17", "-O1", "-Wall", "-Wextra", "-I", PATCH, "-I", PATCH,
               "-o", socktest, os.path.join(PATCH, "test_session_socket.cpp"), posix_net,
               os.path.join(PATCH, "session_core.cpp")]
        print("== session over a socket")
        ok = run(cmd, socktest) and ok

    # The unlock press: the real file, the menu's json tree (json_util.h, as published in
    # TestingSkybox and kept next to the patch so this suite runs without a checkout of it),
    # and the vendored server as the second half of the check.
    server = os.path.join(ROOT, "..", "localserver")
    if not os.path.isdir(server):
        print("== unlock press\nno localserver/ next to camera/; skipping the unlock press")
    else:
        unlock = os.path.join(work, "test_unlock_content.exe" if os.name == "nt" else "test_unlock_content")
        cmd = [cxx, "-std=c++17", "-O2", "-Wall", "-Wextra", "-I", PATCH, "-o", unlock,
               os.path.join(PATCH, "test_unlock_content.cpp")]
        print("== unlock press")
        ok = run(cmd, unlock, cwd=server, args=[os.path.abspath(server)]) and ok
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
