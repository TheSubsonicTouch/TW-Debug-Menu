// session_menu.cpp - the debug menu's Session page.
//
// See session_menu.h for what the page looks like and what typing does. The split here is
// the one the rest of camera/patch uses: what can be decided without a window (the edits,
// session.json) is built by camera/patch/test_session.cpp, and what needs the menu and the
// sockets is behind TW_HAVE_MENU.
#include "session_menu.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "json_util.h"

#ifdef TW_SESSION_TEST
#define TW_HAVE_MENU 0
#else
#include <windows.h>

#include "menu_core.h"
#include "session_net.h"
#define TW_HAVE_MENU 1
#endif

namespace tw {
namespace session {
namespace {

// The page's rows come from session_core.h (RowSession .. RowStatus), so there is one list
// of labels and one order: the menu is built from it and the values are looked up by it.

std::string EscapeJson(const std::string& text) {
    std::string out;
    for (char c : text) {
        switch (c) {
        case '"': out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n"; break;
        case '\r': out += "\\r"; break;
        case '\t': out += "\\t"; break;
        default:
            if (static_cast<unsigned char>(c) < 0x20) break;
            out.push_back(c);
        }
    }
    return out;
}

#if TW_HAVE_MENU

Edits g_edits;
std::string g_tookProblem;          // why a typed value was refused, for the Status row

int g_typing = -1;                  // which field is being typed into, else -1
std::string g_typed;
bool g_started = false;
std::string g_written_signature;    // what session.json was last written for

// The game folder: this DLL runs inside the game's process, so its module path is the game.
std::string GameDir() {
    char path[MAX_PATH] = { 0 };
    if (GetModuleFileNameA(nullptr, path, MAX_PATH) == 0) return std::string();
    const std::string p(path);
    const std::size_t cut = p.find_last_of("\\/");
    return cut == std::string::npos ? std::string() : p.substr(0, cut + 1);
}

// What the page shows and acts on: the net thread's status with the typed values over it.
Status Shown() {
    Status status = StatusNet();
    ApplyEdits(status, g_edits);
    return status;
}

// The row's column value. A field being typed into shows what has been typed so far.
std::string ValueFor(const Status& status, int row) {
    const std::vector<PanelText> rows = PanelRows(status);
    if (row < 0 || row >= static_cast<int>(rows.size())) return std::string();
    std::string value = rows[row].value;
    if (row == g_typing && !g_typed.empty()) value = g_typed;
    else if (row == g_typing) value = "_";
    else if (row == RowStatus && !g_tookProblem.empty()) value = g_tookProblem;
    return value;
}

void SetValue(Menu& menu, int row, const std::string& value) {
    MenuItem* item = menu.findItem(RowLabel(row));
    if (!item) return;
    if (item->options.size() != 1) item->options.assign(1, std::string());
    if (item->options[0] != value) item->options[0] = value;
}

// The row a field belongs to: a key or a edit names its row, the rules take its Field.
Field FieldOfRow(int row) {
    switch (row) {
    case RowId: return Field::SessionId;
    case RowPassword: return Field::Password;
    case RowAddress: return Field::Address;
    case RowNickname: return Field::Nickname;
    default: return Field::None;
    }
}

void StartTyping(int row) {
    g_tookProblem.clear();
    // Typing starts from nothing: the six-digit id and the four-digit password are short
    // enough that editing one digit out of the old value is more work than typing the new
    // one, and starting from the old value would look like a change that does nothing.
    g_typing = row;
    g_typed.clear();
}

bool TakeTyped(int row, std::string& problem) {
    if (g_typed.empty()) return true;             // an empty field leaves the old value
    // A typo is refused here, where the field can say so, rather than by Host or Join after
    // the player has moved on: a five-digit id would otherwise be replaced by a generated
    // one without a word.
    const Field field = FieldOfRow(row);
    if (!FieldAccepts(field, g_typed)) {
        problem = field == Field::SessionId  ? "the Session ID is six digits"
                : field == Field::Password   ? "the Password is four digits (or empty)"
                : field == Field::Nickname   ? "the Nickname is 1-24 characters"
                                             : "the address is not readable";
        return false;
    }
    g_tookProblem.clear();
    switch (row) {
    case RowId:
        g_edits.has_id = true;
        g_edits.id = g_typed;
        break;
    case RowPassword:
        g_edits.has_password = true;
        g_edits.password = g_typed;
        break;
    case RowAddress:
        g_edits.has_address = true;
        g_edits.address = g_typed;
        break;
    case RowNickname:
        g_edits.has_name = true;
        g_edits.name = g_typed;
        g_written_signature.clear();          // the others get the new name next tick
        break;
    default:
        break;
    }
    return true;
}

void HostFromMenu(Menu& menu) {
    Status status = Shown();
    if (status.hosting) {
        menu.setStatus("already hosting " + status.session_id);
        return;
    }
    if (!ValidSessionId(status.session_id)) status.session_id = NewSessionId(0x5EED);
    if (!ValidPassword(status.password)) status.password.clear();
    std::string error;
    if (Host(status, kDefaultPort, error)) {
        g_written_signature.clear();              // write session.json on the next tick
        menu.setStatus(Summary(status));
    } else {
        menu.setStatus(error);
    }
}

void JoinFromMenu(Menu& menu) {
    Status status = Shown();
    if (status.joined) {
        menu.setStatus("already in " + status.session_id);
        return;
    }
    std::string error;
    if (Join(status, status.host_address, error)) {
        g_written_signature.clear();
        menu.setStatus(Summary(status));
    } else {
        menu.setStatus(error);
    }
}

void LeaveFromMenu(Menu& menu) {
    Status status = Shown();
    Leave(status);
    g_written_signature.clear();
    menu.setStatus(status.message);
}

// What Enter on a page row does: a field starts typing, an action runs.
void ActivateRow(Menu& menu, int row) {
    Field field = Field::None;
    switch (RowAction(Shown(), row, field)) {
    case PanelAction::Host: HostFromMenu(menu); return;
    case PanelAction::Join: JoinFromMenu(menu); return;
    case PanelAction::Leave: LeaveFromMenu(menu); return;
    case PanelAction::None: break;
    }
    if (field != Field::None) StartTyping(row);
}

#endif  // TW_HAVE_MENU

}  // namespace

// ---- the edits and the status the page acts on -------------------------------------

void ApplyEdits(Status& status, const Edits& edits) {
    // The nickname is this player's whether or not a session is open: it is what the others
    // are shown, and a rename takes effect on the next STATE.
    if (edits.has_name && !edits.name.empty()) status.name = edits.name;
    if (status.name.empty()) status.name = "Player";
    // Once a session is open the net thread's values are the session's; before that, what
    // was typed is what Host and Join will use.
    if (status.hosting || status.joined) return;
    if (edits.has_id) status.session_id = edits.id;
    if (edits.has_password) status.password = edits.password;
    if (edits.has_address) status.host_address = edits.address;
}

// ---- the file the server reads ----------------------------------------------------

std::string SessionJson(const Status& status, const std::vector<Peer>& rivals,
                        const std::string& me) {
    std::string out = "{\n";
    out += "  \"session\": \"" + EscapeJson(status.session_id) + "\",\n";
    out += std::string("  \"role\": \"") + (status.hosting ? "host" : "join") + "\",\n";
    out += "  \"me\": \"" + EscapeJson(me) + "\",\n";
    out += "  \"host\": \"" + EscapeJson(status.host_address) + "\",\n";
    out += "  \"rivals\": [";
    bool first = true;
    for (const Peer& p : rivals) {
        if (p.name.empty()) continue;
        if (!first) out += ",";
        first = false;
        out += "\n    { \"id\": \"" + EscapeJson(p.session_uuid) + "\", \"name\": \"" +
               EscapeJson(p.name) + "\", \"face\": " + std::to_string(p.face) +
               ", \"level\": " + std::to_string(p.level) + ", \"look\": \"" +
               EscapeJson(p.look) + "\", \"turf\": [";
        const std::vector<Site> sites = DecodeTurf(p.turf);
        for (std::size_t s = 0; s < sites.size(); ++s) {
            if (s) out += ",";
            out += "\n      { \"block\": " + std::to_string(sites[s].block) +
                   ", \"racket\": \"" + EscapeJson(sites[s].racket_uid) +
                   "\", \"level\": " + std::to_string(sites[s].level) + " }";
        }
        if (!sites.empty()) out += "\n    ";
        out += "] }";
    }
    if (!first) out += "\n  ";
    out += "]\n}\n";
    return out;
}

// True when `game_dir` already has a session.json this menu did not write - the launcher's
// (sessionpeer.py). It names a session the menu has not joined yet, and must not be erased
// just because the menu is open and not in it: the launcher is how a joiner's game starts
// pointed at the host, and the menu finds the session on its first tick if it is open.
static bool ForeignSession(const std::string& game_dir) {
    if (game_dir.empty()) return false;
    FILE* file = std::fopen((game_dir + "LocalServer/session.json").c_str(), "rb");
    if (!file) return false;
    std::fclose(file);
    return true;
}

bool WriteSessionFile(const Status& status, const std::vector<Peer>& rivals,
                      const std::string& game_dir) {
    if (game_dir.empty()) return false;
    const std::string path = game_dir + "LocalServer/session.json";
    if (!status.hosting && !status.joined) {
        // Leaving a session puts the AI rivals back by removing the file - but only the
        // file this menu wrote. A session.json the launcher made is how the game was
        // started; erasing it under a running client would strand the joiner.
        if (ForeignSession(game_dir)) return true;
        std::remove(path.c_str());
        return true;
    }
    const std::string text = SessionJson(status, rivals, "");
    FILE* file = std::fopen(path.c_str(), "wb");
    if (!file) return false;
    const bool ok = std::fwrite(text.data(), 1, text.size(), file) == text.size();
    std::fclose(file);
    return ok;
}

// ---- this player's own profile ----------------------------------------------------

// The enforcer's level, from the XP the profile carries.
//
// The table is UFG::XPDefinitions' mAuthoredXPLevels, the game's own - the same 50 numbers
// localserver/data/gamedb_min.json carries and the server derives the level with (see
// state.XP_LEVELS). The client shows the level the profile's XP earns, and the raid screen
// compares it, so it has to be the same number: a guess here would put a level-12 player on
// a friend's map as a level 1.
int LevelForXp(long long xp);          // the test's name for it (see session_menu.h)

static int LevelFromXp(long long xp) {
    static const long long kThresholds[] = { 0, 175, 1175, 3650, 8200, 16750,
                                            31150, 50050, 78725, 115475,
                                            161300, 213800, 271175, 336175,
                                            409050, 490050, 579425, 677425,
                                            784300, 902300, 1034050, 1180300,
                                            1341800, 1519300, 1713550,
                                            1925300, 2155300, 2404300,
                                            2673050, 2962300, 3272800,
                                            3605300, 3972800, 4376800,
                                            4818800, 5300300, 5822800,
                                            6387800, 6996800, 7651300,
                                            8352800, 9102800, 9902800,
                                            10754300, 11658800, 12617800,
                                            13632800, 14705300, 15873300,
                                            17177050 };
    // The table's entry is the XP that *reaches* each level, so a player at exactly that XP
    // is that level: count the entries at or below it (the first is 0 = level 1).
    int level = 1;
    for (long long threshold : kThresholds) {
        if (threshold > 0 && xp >= threshold) ++level;
    }
    return level;
}

int LevelForXp(long long xp) { return LevelFromXp(xp); }

// "5591782374748088804" (the client's id strings) or a number, both fine.
static long long AsNumber(const tw::json::Value* v) {
    if (!v) return 0;
    if (v->isNumber()) return v->integer;
    if (v->isString()) return std::strtoll(v->str.c_str(), nullptr, 10);
    return 0;
}

// The profile's own PlayerDataID, if there is one: the one stable name a player has. The
// rival id the other machine serves is derived from it (RivalId), so the friend that raided
// this player still finds the same gang next session.
std::string ProfileKey(const std::string& game_dir);

Peer ReadOwnProfile(const std::string& game_dir) {
    Peer self;
    if (game_dir.empty()) return self;
    FILE* file = std::fopen((game_dir + "LocalServer/state.json").c_str(), "rb");
    if (!file) return self;
    std::string text;
    char buf[4096];
    std::size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, file)) > 0) text.append(buf, got);
    std::fclose(file);
    tw::json::Value root;
    if (!tw::json::parse(text, root)) return self;
    const tw::json::Value* player = root.find("player");
    if (!player) return self;
    const tw::json::Value* pdb = player->find("PlayerDataBag");
    if (pdb) {
        const tw::json::Value* name = pdb->find("Name");
        if (name && name->isString()) self.name = name->str;
        const tw::json::Value* face = pdb->find("Face");
        self.face = static_cast<int>(AsNumber(face));
        const tw::json::Value* xp = pdb->find("EnforcerXP");
        self.level = LevelFromXp(AsNumber(xp));
    }
    const tw::json::Value* cust = player->find("CustomizationBag");
    if (cust && cust->isObject()) {
        const tw::json::Value* outfit = cust->find("ClothingOutfitCortexUID");
        if (outfit) self.look = std::to_string(AsNumber(outfit));
    }
    // The turf: every racket standing on it, as the block it sits on, its type and level.
    const tw::json::Value* turf = player->find("TurfBag");
    if (turf) {
        const tw::json::Value* rackets = turf->find("Rackets");
        std::vector<Site> sites;
        if (rackets && rackets->isArray()) {
            for (const tw::json::Value& racket : rackets->array) {
                Site site;
                site.block = static_cast<int>(AsNumber(racket.find("BlockIndex")));
                site.level = static_cast<int>(AsNumber(racket.find("RacketLevel")));
                const tw::json::Value* type = racket.find("RacketTypeUID");
                if (type && type->isString()) site.racket_uid = type->str;
                else if (type) site.racket_uid = std::to_string(type->integer);
                if (site.racket_uid.empty()) continue;
                sites.push_back(site);
            }
        }
        self.turf = EncodeTurf(sites);
        self.turf_points = static_cast<int>(sites.size());
    }
    return self;
}

std::string ProfileKey(const std::string& game_dir) {
    if (game_dir.empty()) return std::string();
    FILE* file = std::fopen((game_dir + "LocalServer/state.json").c_str(), "rb");
    if (!file) return std::string();
    std::string text;
    char buf[4096];
    std::size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, file)) > 0) text.append(buf, got);
    std::fclose(file);
    // Not a full parse: the first PlayerDataID in the file is the player's own (the
    // opponents' follow it), and this only has to be stable, not clever.
    const std::size_t at = text.find("\"PlayerDataID\"");
    if (at == std::string::npos) return std::string();
    const std::size_t colon = text.find(':', at);
    const std::size_t open = text.find('"', colon);
    const std::size_t close = open == std::string::npos ? std::string::npos
                                                       : text.find('"', open + 1);
    if (open == std::string::npos || close == std::string::npos || close <= open + 1)
        return std::string();
    const std::string id = text.substr(open + 1, close - open - 1);
    for (char c : id)
        if (c < '0' || c > '9') return std::string();   // an id is digits
    return id;
}


#if TW_HAVE_MENU

// The identity the others see: what the profile says (face, level, look, turf), under the
// nickname. Called every tick, so building a racket or earning Face reaches the session on
// the next second without the player doing anything.
void RefreshIdentity() {
    const std::string dir = GameDir();
    const Peer profile = ReadOwnProfile(dir);
    Peer self = NetSelf();
    if (!profile.name.empty()) self.name = profile.name;
    if (profile.face) self.face = profile.face;
    if (profile.level) self.level = profile.level;
    if (!profile.look.empty()) self.look = profile.look;
    if (!profile.turf.empty()) {
        self.turf = profile.turf;
        self.turf_points = profile.turf_points;
    }
    if (g_edits.has_name && !g_edits.name.empty()) self.name = g_edits.name;
    if (self.name.empty()) self.name = "Player";
    // A stable per-player id: this profile's own PlayerDataID if the file has one, so the
    // same player is the same rival across sessions and both machines agree on the id.
    if (self.session_uuid.empty()) self.session_uuid = ProfileKey(dir);
    if (self.session_uuid.empty()) self.session_uuid = "player";
    tw::session::SetIdentity(self);
}

// ---- the menu side ---------------------------------------------------------------

void AddSessionRows(Menu& menu) {
    if (!g_started) {
        NetStart();
        g_started = true;
    }
    static const Field kFields[RowCount] = {
        Field::None,   Field::SessionId, Field::Password, Field::Address, Field::Nickname,
        Field::None,   Field::None,      Field::None,     Field::None,    Field::None,
    };
    const Status status = Shown();
    for (int row = 0; row < RowCount; ++row) {
        MenuItem item;
        item.label = RowLabel(row);
        if (row == RowHost || row == RowJoin || row == RowLeave) {
            // An action row: the label is the whole row, as everywhere else in this menu.
            item.kind = ItemKind::Selector;
            item.options.assign(1, ValueFor(status, row));
        } else if (row == RowSession || row == RowPlayers) {
            // A read-only value, drawn "< value >".
            item.kind = ItemKind::Selector;
            item.options.assign(1, ValueFor(status, row));
        } else {
            // A field, drawn "< value >" with its hint after it.
            item.kind = ItemKind::Selector;
            item.options.assign(1, ValueFor(status, row));
        }
        menu.addItem(item);
    }
    // The rows are in the menu now; wire what Enter on each does. findItem is the menu's own
    // lookup, so nothing here depends on where the page landed among the other rows.
    for (int row = 0; row < RowCount; ++row) {
        MenuItem* item = menu.findItem(RowLabel(row));
        if (!item) continue;
        const int which = row;
        (void)kFields;
        item->onPick = [&menu, which](const std::string&) {
            ActivateRow(menu, which);          // Enter on a row: type in it, or run it
            return std::string();
        };
    }
}

std::string SessionSummary() { return Summary(Shown()); }

bool SessionTyping() { return g_typing >= 0; }

void SetSessionIdentity(const Peer& self) { tw::session::SetIdentity(self); }



// The rivals the server on THIS machine should show: the other players.
//
// The host's own map is the one it serves itself, so the host has to list the joiners it
// knows (NetPeers) - there is no other copy of them. A joiner's map is served by the host,
// so its session.json is only its own bookkeeping; but listing the host there is what lets
// a joiner see the host's gang if it ever serves its own map (a dropped connection, a
// session that ended while the game kept running).
std::vector<Peer> RivalsForFile() {
    const Status status = Shown();
    std::vector<Peer> out;
    if (status.hosting) {
        for (const Peer& peer : NetPeers()) out.push_back(peer);
        return out;
    }
    // joined: the host is the first roster entry, then the other members
    bool first = true;
    for (const Peer& peer : status.roster) {
        if (peer.name.empty()) continue;
        if (first) { first = false; continue; }     // the host is this machine's server
        out.push_back(peer);
    }
    return out;
}

std::vector<Peer> RivalsOut() { return RivalsForFile(); }

// A session the launcher started (sessionpeer.py) is already how this game was pointed at
// the host. The menu adopts it instead of starting a second one: the ID and the address come
// from that file, and the player sees JOINED on the first tick after opening the page - which
// is what makes the bat file and the menu one feature, not two.
void AdoptLauncherSession() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    const Status status = StatusNet();
    if (status.hosting || status.joined) return;
    const std::string dir = GameDir();
    if (dir.empty() || !ForeignSession(dir)) return;
    FILE* file = std::fopen((dir + "LocalServer/session.json").c_str(), "rb");
    if (!file) return;
    std::string text;
    char buf[4096];
    std::size_t got;
    while ((got = std::fread(buf, 1, sizeof buf, file)) > 0) text.append(buf, got);
    std::fclose(file);
    tw::json::Value root;
    if (!tw::json::parse(text, root)) return;
    Status adopted = status;
    const tw::json::Value* id = root.find("session");
    const tw::json::Value* host = root.find("host");
    const tw::json::Value* role = root.find("role");
    if (id && id->isString()) adopted.session_id = id->str;
    if (host && host->isString()) adopted.host_address = host->str;
    if (role && role->isString() && role->str == "join") {
        // The launcher left the password out of the file on purpose (it is not a secret
        // worth keeping); an empty one joins an open session, which is what it hosted.
        std::string error;
        Join(adopted, adopted.host_address, error);
    }
    // A host's file is its own: the client is already pointed at this machine, so there is
    // nothing to adopt - hosting again would only reopen a port.
}

void TickSessionMenu(Menu& menu) {
    AdoptLauncherSession();
    const Status status = Shown();
    RefreshIdentity();
    // (A refused value's reason stays on the Status row until the next typing session
    // starts or the next value is taken - StartTyping and TakeTyped clear it - so it is
    // still there to read on the frame after the key.)
    for (int row = 0; row < RowCount; ++row) {
        if (row == RowHost || row == RowJoin || row == RowLeave) continue;
        SetValue(menu, row, ValueFor(status, row));
    }
    // session.json: written when the roster, the role or the session id changed. It is the
    // one thing that makes the other players appear on the map, so it is checked every
    // frame rather than only on a key press - a join arrives on its own from the host.
    const std::vector<Peer> rivals = RivalsForFile();
    std::string signature = (status.hosting ? "H" : (status.joined ? "J" : "O")) +
                            status.session_id + "|";
    for (const Peer& peer : rivals)
        signature += peer.session_uuid + "," + peer.name + "," + std::to_string(peer.face) +
                     "," + std::to_string(peer.level) + "," + peer.turf + ";";
    if (signature != g_written_signature) {
        g_written_signature = signature;
        WriteSessionFile(status, rivals, GameDir());
    }
}

namespace {

}  // namespace

bool SessionKey(int vk) {
    if (g_typing < 0) return false;
    char c = 0;
    if (vk >= '0' && vk <= '9') c = static_cast<char>(vk);
    else if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) c = static_cast<char>('0' + (vk - VK_NUMPAD0));
    else if (vk == VK_OEM_PERIOD || vk == VK_DECIMAL) c = '.';
    else if (vk == VK_OEM_1) c = ':';
    else if (vk >= 'A' && vk <= 'Z') c = static_cast<char>(vk + 32);      // VK_A..VK_Z
    else if (vk == VK_SPACE) c = ' ';
    else if (vk == VK_OEM_MINUS) c = '-';
    const Field field = FieldOfRow(g_typing);
    if (c && FieldTakes(field, c)) {
        if (g_typed.size() < FieldLimit(field)) g_typed.push_back(c);
        return true;
    }
    if (vk == VK_BACK) {
        if (!g_typed.empty()) g_typed.pop_back();
        else g_typing = -1;              // Backspace on an empty field lets go of it
        return true;
    }
    if (vk == VK_RETURN) {
        std::string problem;
        const int row = g_typing;
        const bool taken = TakeTyped(row, problem);
        g_typing = -1;
        if (!taken) {
            // stay armed so the typo can be finished or rubbed out, and say why
            g_typing = row;
            g_tookProblem = problem;
        }
        return true;
    }
    if (vk == VK_ESCAPE) {
        g_typing = -1;                   // drop what was typed
        return true;
    }
    return false;                        // the arrows still move the selection
}

#endif  // TW_HAVE_MENU

}  // namespace session
}  // namespace tw
