"""The launcher half of a LAN session: pointing the client at the right machine.

    python tools/test_sessionpeer.py

The menu can make two machines agree on a session in a second, but a client sends every
request to https://<Environment>/, and that line lives in the obfuscated UserOptions.dat read
once at startup. sessionpeer.py is what sets it:

  * host   the client already points at this machine ("localhost"), so hosting leaves it;
  * join   it becomes the host's address, and `stop` puts it back;
  * the session.json sessionpeer writes is one the server accepts (session.load reads it),
    so the map is the friend's from the first request, not only after the game's menu
    catches up;
  * a join with no id, or no address, is refused before anything is written.

Everything is written to a temporary folder: the real UserOptions.dat is never touched.
"""
import argparse
import json
import os
import shutil
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.normpath(os.path.join(HERE, ".."))
sys.path.insert(0, ROOT)

import session  # noqa: E402
import sessionpeer  # noqa: E402
import useroptions  # noqa: E402


def main():
    workdir = tempfile.mkdtemp(prefix="tw-peer-")
    real_options = useroptions.PATH
    # a client folder of our own, with the obfuscated file in it
    useroptions.PATH = os.path.join(workdir, "UserOptions.dat")
    useroptions.ORIG = useroptions.PATH + ".orig"
    session.SESSION_FILE = os.path.join(workdir, "session.json")
    sessionpeer.SESSION_FILE = session.SESSION_FILE
    # and no local server at all: the checks below are the file work, not the port
    sessionpeer.start_server = lambda: "skipped (test)"
    failures = []

    def check(name, fn):
        try:
            detail = fn()
            print("ok    %-36s %s" % (name, detail or ""))
        except AssertionError as e:
            failures.append(name)
            print("FAIL  %-36s %s" % (name, e))

    def no_session_yet():
        assert sessionpeer.read_session_file() is None
        assert sessionpeer.client_environment() == ""
        return "nothing written"

    def host_sets_localhost():
        assert sessionpeer.main(["start", "--id", "123456", "--password", "1234"]) == 0
        assert sessionpeer.client_environment() == "localhost", sessionpeer.client_environment()
        data = sessionpeer.read_session_file()
        assert data["session"] == "123456" and data["role"] == "host", data
        assert data["host"] == sessionpeer.lan_address(), data.get("host")
        return "client at localhost, host %s" % data["host"]

    def the_server_accepts_it():
        loaded = session.load(sessionpeer.SESSION_FILE)
        assert loaded is not None, "the server would not see this session"
        assert loaded["session"] == "123456", loaded
        assert loaded["rivals"] == [], loaded
        return "session.load accepts it"

    def join_points_at_the_host():
        assert sessionpeer.main(["join", "--id", "123456", "--host", "192.168.1.5"]) == 0
        assert sessionpeer.client_environment() == "192.168.1.5", sessionpeer.client_environment()
        data = sessionpeer.read_session_file()
        assert data["role"] == "join" and data["host"] == "192.168.1.5", data
        return "client at the host, role join"

    def the_original_is_kept():
        assert os.path.exists(useroptions.ORIG), "no backup was kept"
        return "UserOptions.dat.orig written"

    def join_needs_an_id():
        before = sessionpeer.client_environment()
        assert sessionpeer.main(["join", "--host", "10.0.0.9"]) == 2
        assert sessionpeer.client_environment() == before, "it wrote anyway"
        return "refused before writing"

    def join_needs_an_address():
        before = sessionpeer.client_environment()
        assert sessionpeer.main(["join", "--id", "654321"]) == 2
        assert sessionpeer.client_environment() == before, "it wrote anyway"
        return "refused before writing"

    def stop_puts_it_back():
        assert sessionpeer.main(["stop"]) == 0
        assert sessionpeer.client_environment() == "localhost", sessionpeer.client_environment()
        assert sessionpeer.read_session_file() is None
        assert session.load(sessionpeer.SESSION_FILE) is None, "the server still sees a session"
        return "localhost, no session"

    def show_is_readable():
        sessionpeer.main(["start", "--id", "222333"])
        text = []
        out = sys.stdout
        try:
            import io
            sys.stdout = io.StringIO()
            assert sessionpeer.main(["show"]) == 0
            text.append(sys.stdout.getvalue())
        finally:
            sys.stdout = out
        assert "222333" in text[0] and "localhost" in text[0], text[0]
        return "it prints the id and the address"

    check("nothing before a session", no_session_yet)
    check("host: the client stays here", host_sets_localhost)
    check("the server can read the file", the_server_accepts_it)
    check("join: the client moves", join_points_at_the_host)
    check("the original is kept", the_original_is_kept)
    check("a join without an id", join_needs_an_id)
    check("a join without an address", join_needs_an_address)
    check("stop: the client comes back", stop_puts_it_back)
    check("show: what is set", show_is_readable)

    useroptions.PATH = real_options
    shutil.rmtree(workdir, ignore_errors=True)
    print()
    if failures:
        print("%d check(s) failed: %s" % (len(failures), ", ".join(failures)))
        return 1
    print("all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
