"""The Session page's launcher half: the side of a LAN session the game's menu cannot do alone.

    python sessionpeer.py start            host, and point the client at this machine
    python sessionpeer.py start --id 123456 --password 1234
    python sessionpeer.py join --id 123456 --password 1234 --host 192.168.1.5
    python sessionpeer.py stop             leave, and point the client back at localhost
    python sessionpeer.py show             what the client is pointing at, and any session

Why this exists. The menu runs inside the game and can make the two machines agree on a
session in a second - one UDP port, no setup (see camera/patch/session_net.h). But a joining
client sends every request to `https://<Environment>/...`, and `Environment` is a line in the
obfuscated UserOptions.dat, read once when the client starts. So the address a player joins
is a launcher question, not a menu question:

  * host   this machine's server is already the one the client talks to
           (`Environment localhost`), so hosting only has to say so;
  * join   `Environment` becomes the host's address, and this machine's own server is not
           used at all - the friend's machine answers every request, including which gangs
           are on the map.

Neither side installs anything or edits a file by hand. `join --host 192.168.1.5` is the
whole setup, and `stop` puts `UserOptions.dat` back.
"""
import argparse
import json
import os
import socket
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)

import useroptions  # noqa: E402

SESSION_FILE = os.path.join(HERE, "session.json")
LOCAL = "localhost"


def client_environment():
    """What the client currently resolves https://<Environment>/ to."""
    for line in useroptions.read().splitlines():
        if 'key="Environment"' in line:
            start = line.find(">", line.find("Environment")) + 1
            end = line.find("</Param>", start)
            if start > 0 and end > start:
                return line[start:end].strip()
    return ""


def point_client_at(host):
    useroptions.write(useroptions.set_param(useroptions.read(), "Environment", host))
    return client_environment()


def lan_address():
    """This machine's LAN address, as a friend on the same network would reach it.

    The trick is a UDP socket connected to a public address: no packet is sent, and the
    local address the routing table picks is the one the network uses for this machine.
    """
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    try:
        sock.connect(("192.168.255.255", 9))
        return sock.getsockname()[0]
    except OSError:
        try:
            return socket.gethostbyname(socket.gethostname())
        except OSError:
            return "127.0.0.1"
    finally:
        sock.close()


def write_session_file(session_id, role, host, password=""):
    """The same file the menu writes, so the server has a session even before the game starts.

    The password is kept here because the menu adopts this file: on a passworded session the
    joiner's menu has to know it to get in, and it is a four-digit LAN session code, not a
    credential anyone stores. The server itself never reads the field.
    """
    data = {
        "session": session_id,
        "role": role,
        "me": "",
        "host": host,
        "password": password,
        "rivals": [],
    }
    with open(SESSION_FILE, "w", encoding="utf-8") as f:
        json.dump(data, f, indent=2)
    return SESSION_FILE


def read_session_file():
    try:
        with open(SESSION_FILE, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return None


def start_server():
    """The local HTTPS server, if it is not already up."""
    try:
        probe = socket.create_connection(("127.0.0.1", 443), timeout=1)
        probe.close()
        return "already running"
    except OSError:
        pass
    python = sys.executable
    creation = getattr(subprocess, "CREATE_NO_WINDOW", 0)
    subprocess.Popen([python, os.path.join(HERE, "server.py")], cwd=HERE,
                     stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                     creationflags=creation)
    for _ in range(20):
        time.sleep(0.5)
        try:
            probe = socket.create_connection(("127.0.0.1", 443), timeout=1)
            probe.close()
            return "started"
        except OSError:
            continue
    return "did not start (is port 443 in use?)"


def cmd_start(args):
    environment = point_client_at(LOCAL)
    server = start_server()
    address = lan_address()
    session_id = args.id or "%06d" % (int(time.time()) % 900000 + 100000)
    path = write_session_file(session_id, "host", address, args.password or "")
    print("Session %s" % session_id)
    print("  Session ID   %s" % session_id)
    print("  Password     %s" % (args.password or "(none)"))
    print("  Address      %s" % address)
    print("  Client points at %s (this machine)" % environment)
    print("  Local server %s" % server)
    print("  session.json %s" % path)
    print()
    print("Give a friend the Session ID%s." % (" and the password" if args.password else ""))
    print("On their machine, in the same folder, run:")
    print("    python LocalServer\\sessionpeer.py join --id %s --host %s%s"
          % (session_id, address, (" --password " + args.password) if args.password else ""))
    return 0


def cmd_join(args):
    if not args.id:
        print("a Session ID is needed (six digits; the host's menu shows it)")
        return 2
    host = args.host or ""
    if not host:
        print("the host's address is needed: --host 192.168.1.5")
        return 2
    environment = point_client_at(host)
    path = write_session_file(args.id, "join", host, args.password or "")
    print("Joining %s on %s" % (args.id, host))
    print("  Client now points at %s" % environment)
    print("  session.json %s" % path)
    if environment != host:
        print("  WARNING: UserOptions.dat did not take the address; is the game running?")
        print("           Close the game, run this again, and start the game.")
        return 1
    print()
    print("Start the game now: the world map on this machine is the host's.")
    return 0


def cmd_stop(args):
    environment = point_client_at(LOCAL)
    try:
        os.remove(SESSION_FILE)
        removed = "removed"
    except OSError:
        removed = "was not there"
    print("Left the session: session.json %s, client points at %s" % (removed, environment))
    return 0


def cmd_show(args):
    environment = client_environment()
    data = read_session_file()
    print("Client points at   %s" % (environment or "(default)"))
    if not data:
        print("Session            none (host one, or join with a Session ID)")
        return 0
    print("Session            %s (%s)" % (data.get("session", "?"), data.get("role", "?")))
    if data.get("host"):
        print("Host               %s" % data["host"])
    rivals = data.get("rivals") or []
    print("Players            %d" % (len(rivals) + 1))
    for rival in rivals:
        name = rival.get("name") if isinstance(rival, dict) else None
        if name:
            print("  %s" % name)
    return 0


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command")
    start = sub.add_parser("start", help="host a session and start the local server")
    start.add_argument("--id")
    start.add_argument("--password")
    start.set_defaults(fn=cmd_start)
    join = sub.add_parser("join", help="join a session at the host's address")
    join.add_argument("--id")
    join.add_argument("--password")
    join.add_argument("--host")
    join.set_defaults(fn=cmd_join)
    stop = sub.add_parser("stop", help="leave, and point the client back at localhost")
    stop.set_defaults(fn=cmd_stop)
    show = sub.add_parser("show", help="print what the client points at and the session")
    show.set_defaults(fn=cmd_show)
    args = parser.parse_args(argv)
    if not getattr(args, "fn", None):
        parser.print_help()
        return 2
    return args.fn(args)


if __name__ == "__main__":
    sys.exit(main())
