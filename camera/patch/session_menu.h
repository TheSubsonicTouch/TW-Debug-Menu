// session_menu.h - the debug menu's Session page: its rows, its typing, and its one file.
//
// The page is nine rows with fixed labels, added once when the menu is built, so it looks
// and keys like every other page: the columns are the menu's own Selector row (which draws
// "label < value >") with a one-entry option list carrying the text, and the three commands
// are plain Action rows.
//
//     Session           < OFFLINE | HOST | JOINED >
//     Session ID        < 123456 >          Enter: type a joiner's id
//     Password          < 1234 >            Enter: type the password
//     Host address      < 192.168.1.5 >     Enter: type the host's address
//     Host session      Start it for friends on this network
//     Join session      Use the ID and password above
//     Leave session     -
//     Players           < 2/2: Kai (host), Rex >
//     Status            < hosting 123456 >
//
// Typing: the model has no text field, so Enter on one of the three field rows starts
// typing that field; digits fill it, Backspace rubs one out, Enter takes it, Escape drops
// it. While typing, the page takes those keys before the menu does (SessionKey), so the
// selection does not move and the game keeps not seeing them (its keyboard is already
// blocked while the menu is up).
//
// The sync: once a frame the page hands the net thread this player's identity and writes
// LocalServer/session.json from the roster. The local server reads that file, and that is
// what puts the other players' gangs on this machine's map in place of its seven AI rivals.
// Leaving the session (or the file going away) puts the AI rivals back.
#pragma once

#include <string>
#include <vector>

#include "session_core.h"

namespace tw {

class Menu;

namespace session {

// The values typed into the three field rows, kept apart from the net thread's own status
// so that a keystroke is never lost to a tick between the key and the row being read.
struct Edits {
    bool has_id = false;
    bool has_password = false;
    bool has_address = false;
    bool has_name = false;
    std::string id;
    std::string password;
    std::string address;
    std::string name;
};

// The status the page acts on: the net thread's, with the typed values laid over it.
void ApplyEdits(Status& status, const Edits& edits);

// Adds the page's nine rows to a menu that is already built, in the order above.
void AddSessionRows(Menu& menu);

// Once per frame while the menu is open: refresh the row values from the net thread, write
// session.json when the roster changed, and keep the page's own status line current.
void TickSessionMenu(Menu& menu);

// True while a field is being typed into.
bool SessionTyping();

// A digit, Backspace, Enter or Escape while typing. Returns true when the page took it, in
// which case the menu's own handling is skipped. Called from the game's input poll.
bool SessionKey(int vk);

// The line the status bar gets, e.g. "Session: hosting 123456 (2 players)".
std::string SessionSummary();

// This player's identity for the session: display name, face, level, and the turf that gets
// published to the others.
void SetSessionIdentity(const Peer& self);

// Reads this player's own profile - LocalServer/state.json, the file the server keeps - for
// what the others see: the enforcer's Face, its XP level, its look, and the rackets standing
// on its turf. Called by TickSessionMenu, so a racket built while in a session is published
// on the next tick without the player doing anything.
//
// Returns what it read (empty when there is no profile yet). It also keeps the nickname:
// the profile's name is the fallback, a nickname typed in the menu wins over it.
Peer ReadOwnProfile(const std::string& game_dir);

// ---- the file the server reads -----------------------------------------------------

// The roster as JSON (see the header's comment); `me` is this player's id, so the server can
// tell this player from a rival with the same name.
std::string SessionJson(const Status& status, const std::vector<Peer>& rivals,
                        const std::string& me);

// Writes it to <game_dir>/LocalServer/session.json, or deletes it when there is no session.
bool WriteSessionFile(const Status& status, const std::vector<Peer>& rivals,
                      const std::string& game_dir);

// Everyone in the session except this player.
std::vector<Peer> RivalsOut();

// The enforcer level the game would show for `xp`, from its own XP table. Exposed for the
// test, which pins it against the server's table (tools/test_session.py checks the same
// numbers from the other side).
int LevelForXp(long long xp);

}  // namespace session
}  // namespace tw
