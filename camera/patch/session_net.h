// session_net.h - the only OS-specific part of the Session panel: sockets and a poll thread.
//
// Everything that can be decided without a socket - the packet format, the panel's rows,
// ids and passwords - is in session_core.h. This is what the menu links against: it owns a
// UDP port while a session is open, runs one background thread to receive, and answers
// questions the render thread asks by reading a mutex-guarded copy of the status.
//
// Why a thread: the menu's rows are built by the game's render thread, which must never
// block on a socket, and a host has to answer a joiner even while the game is paused in the
// menu. The thread wakes on a 250 ms tick, reads whatever the panel has asked for (steps),
// and leaves its answer in StatusNet(). Nothing else touches the socket.
//
// A session is a LAN session: the host's own machine is the server. Nothing is installed,
// no address needs forwarding, and the game's proxy DLL is loaded in the host's process,
// not a separate one - so leaving the session or closing the game closes it with it.
#pragma once

#include <string>
#include <vector>

#include "session_core.h"

namespace tw {
namespace session {

// Starts the poll thread. Safe to call more than once (the menu calls it when the Session
// page is first shown) and safe to call before any session exists.
void NetStart();

// The player's own name and the turf the other members see. Both are read on every tick,
// so they can change while a session is open (a rename, a new racket) and the others get
// the new value on the next STATE.
void SetIdentity(const Peer& self);
const Peer NetSelf();

// Starts hosting on `port` (0 = kDefaultPort). Writes `status.session_id` and answers
// whether it worked, with a sentence for the panel either way.
bool Host(Status& status, unsigned port, std::string& error);

// Joins the session at `address` ("1.2.3.4" or "1.2.3.4:27700"). Non-blocking: the answer
// arrives from the host as an ACK/STATE, and shows up in StatusNet(). The panel says
// "looking for 123456..." until then.
bool Join(Status& status, const std::string& address, std::string& error);

// Leaves whatever is open, closing the port if this machine was the host.
void Leave(Status& status);

// The latest status, copied under the lock, so the panel can call it every frame.
Status StatusNet();

// True while a session is open (hosting or joined) and the last word was not a failure.
bool InSession();

// True once the current session's roster has changed since `seen` was taken (the panel
// caches its rows when this is false, so it does not rebuild them 60 times a second).
bool RosterChanged(unsigned& seen);

// ---- for the game side -------------------------------------------------------------
// The members to show as rivals on this machine's map, host excluded (this player is not
// its own rival), each with the turf they published. Same data the panel lists.
std::vector<Peer> NetPeers();

// True when `uid` is a session member's published rival id (see state.py's session.py),
// so the game side can tell a real friend from one of its own AI rivals.
bool IsSessionRival(const std::string& player_data_id);

}  // namespace session
}  // namespace tw
