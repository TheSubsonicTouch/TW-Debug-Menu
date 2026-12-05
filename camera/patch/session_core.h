// session_core.h - the debug menu's LAN sessions: the Session panel, and the world it shares.
//
// This file is platform-independent on purpose: no winsock, no game calls, nothing but
// std::string. camera/patch/session_core.cpp is that core, and camera/patch/session_net.cpp
// is the one OS-specific half (UDP sockets, a background poll thread). Keeping them apart
// is what lets the panel and the protocol be built and tested on any machine:
//
//     python camera/tools/run_tests.py
//
// What a session is:
//
//   The game is asynchronous by design - a rival's gang is pre-set NPCs on their turf, and
//   there is no code in the client for two players in one world. So a session does not try
//   to put two enforcers in one level. It puts the players on each other's map: everyone
//   in the session publishes their turf (raid sites, racket levels, face) and their
//   preferences (coat of paint / favourite car / look), and every client shows the others
//   in place of its own AI rivals. Your friend then raids your real gang with the game's
//   own raid screen, and their turf shows up in your world.
//
// Transport: one UDP port (default 27700), host-and-join, no server software.
//
//   host  listens for HELLO, keeps a roster, sends STATE to everyone every second
//   join  sends HELLO to the host's address every second until an ACK or STATE comes back
//
//   HELLO  magic "TWS1", type, port, session id, password, name      (join -> host)
//   ACK    magic, type, session id(, reason)                          (host -> join)
//   STATE  magic, type, session id, host name, member count, members  (host -> all)
//
// Every datagram is one line of UTF-8 text with fields separated by '|'. Names and passwords
// are percent-encoded, so a field can never contain the separator. Nothing is trusted: the
// core parses with bounds checks, drops anything it does not understand, and never loops on a
// count a packet claims (both tests are in camera/patch/test_session.cpp).
#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace tw {
namespace session {

// ---- protocol ---------------------------------------------------------------------
extern const char* const kMagic;          // "TWS1"
extern const unsigned kDefaultPort;       // 27700

// A session id is six digits, so it can be read out over voice chat; the password is four
// digits. Both are checked before a packet is built, so a typo refuses locally instead of
// failing silently on the other machine. Empty password = open session.
std::string NewSessionId(unsigned seed);

bool ValidSessionId(const std::string& id);      // exactly six digits, not "000000"
bool ValidPassword(const std::string& password); // empty, or exactly four digits

// What one member of a session tells the others about itself.
struct Peer {
    std::string name;          // display name
    std::string session_uuid;  // stable per player and session (alpha only)
    int face = 0;              // Face score, shown on the map's leaderboard row
    int level = 0;             // enforcer XP level
    int turf_points = 0;       // how many raid sites the member's turf has
    std::string turf;          // encoded raid sites (see EncodeTurf)
    std::string look;          // the member's saved look id, if they have one
    std::string address;       // filled in by the host: "ip:port" the member came from
    int rtt_ms = 0;            // filled in by the host: round trip, 0 until measured
    unsigned last_seen = 0;    // filled in by the host: milliseconds
};

// ---- turf sharing -----------------------------------------------------------------
// One raid site: a block index on the member's turf, the racket type built there and its
// level. That is what the game's raid screen needs to name the gang; the numbers are small,
// so a whole turf is a few dozen bytes.
struct Site {
    int block = 0;
    std::string racket_uid;
    int level = 1;
};

std::string EncodeTurf(const std::vector<Site>& sites);
std::vector<Site> DecodeTurf(const std::string& text);   // never throws, drops bad entries

// ---- packets ----------------------------------------------------------------------
enum class Type { Hello, Ack, State };

struct HelloPacket {
    std::string session_id;
    std::string password;
    std::string name;
    unsigned port = kDefaultPort;
    // What the member publishes: the turf the others raid, its Face, level and look, and
    // the id its own session.json will call this player by (see RivalId). A HELLO is the
    // only chance the joiner gets to say who it is, because the host is the one that serves
    // the map - so the whole identity rides on it, and the host echoes it in STATE.
    Peer self;
};

struct AckPacket {
    std::string session_id;
    bool ok = true;
    std::string reason;        // "", "wrong password", "session full"
};

struct StatePacket {
    std::string session_id;
    std::string host_name;
    std::vector<Peer> members; // includes the host, first
};

std::string Encode(const HelloPacket& p);
std::string Encode(const AckPacket& p);
std::string Encode(const StatePacket& p);

// The id a member is known by in a session, derived from its session uuid and nickname by
// the same rule on both machines, so the friend's id in one machine's session.json is the
// id that machine's own session names it by. It is what the rival's PlayerDataID becomes
// (localserver/session.py hashes the same string), so a raid on a friend names them.
std::string RivalId(const std::string& session_uuid, const std::string& name);

// Parsers return false on anything they do not recognise (wrong magic, wrong type, a
// field that is not a number, too many members). A caller can therefore ignore a false
// and keep listening; no parser ever reads past a field it was given.
bool Decode(const std::string& text, Type& type, HelloPacket& out);
bool Decode(const std::string& text, Type& type, AckPacket& out);
bool Decode(const std::string& text, Type& type, StatePacket& out);

// The type alone, for a poll loop that does not know what it is holding yet. Returns
// false for anything that is not a TW session datagram (including the game's own traffic).
bool PeekType(const std::string& text, Type& type);

// ---- limits -------------------------------------------------------------------------
extern const unsigned kMaxMembers;        // a session is a handful of friends
extern const unsigned kMaxNameLength;
extern const unsigned kMaxSites;          // per turf

// ---- the panel ----------------------------------------------------------------------
// The Session page's state. It is pure data: the panel draws it, the net thread updates it,
// and nothing here talks to a socket. The menu uses one of these and one SessionNet.
struct Status {
    bool hosting = false;
    bool joined = false;              // joined someone else's session
    std::string session_id;
    std::string password;             // what the host chose (kept to re-announce)
    std::string host_address;         // what a joiner typed (ip or ip:port)
    std::string name;                 // this player's nickname, as the others see it
    std::string message;              // the last thing that happened, for the panel's line
    unsigned peers = 1;               // this player + everyone else in the session
    std::vector<Peer> roster;         // host and members, in the order the host lists them
    unsigned last_update_ms = 0;
};

// The page's rows: the same ten, in the same order, on every draw. The menu builds its
// items from this list once, so what a row says lives here, where it can be tested without
// a window.
//
//   0 Session        < OFFLINE | HOST | JOINED >
//   1 Session ID     < 123456 >        type a joiner's id
//   2 Password       < 1234 >          type the password
//   3 Host address   < 192.168.1.5 >   type the host's address
//   4 Nickname       < Kai >           the name the others see
//   5 Host session   start it
//   6 Join session   join with 1 and 2 at 3
//   7 Leave session  stop, or leave
//   8 Players        < 2: Kai (host), Rex >
//   9 Status         < hosting 123456 >
enum PanelRow {
    RowSession = 0,
    RowId,
    RowPassword,
    RowAddress,
    RowNickname,
    RowHost,
    RowJoin,
    RowLeave,
    RowPlayers,
    RowStatus,
    RowCount
};

struct PanelText {
    std::string label;
    std::string value;
};

enum class PanelAction { None, Host, Join, Leave };
enum class Field { None, SessionId, Password, Address, Nickname };

// The ten rows for the status, in the order above.
std::vector<PanelText> PanelRows(const Status& status);

// The row's label, for the menu to find its item by.
const char* RowLabel(int row);

// What Enter on that row does. A field row returns None and fills `field`: Enter on it
// starts typing, not an action.
PanelAction RowAction(const Status& status, int row, Field& field);

// Which field a row edits (Field::None for a row that is not a field). A session that is
// already open is a status board: its fields are what the others were given, so none of
// them is edited under them.
Field RowField(const Status& status, int row);

// What a field will accept: six digits for an id, four for a password, an address, and a
// name of up to kMaxNameLength characters with no separators in it.
bool FieldAccepts(Field field, const std::string& text);
std::size_t FieldLimit(Field field);
bool FieldTakes(Field field, char c);

// A one-line summary for the debug menu's own status line: "Session: hosting 123456 (3)".
std::string Summary(const Status& status);

}  // namespace session
}  // namespace tw
