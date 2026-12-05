// session_core.cpp - the Session panel and the LAN session protocol.
//
// See session_core.h for what a session is and why it shares turfs instead of trying to put
// two players in one level. This file is the platform-independent half: encoding, parsing,
// and the panel's rows. It has no sockets and makes no game calls, so
// camera/patch/test_session.cpp can build it anywhere.
//
// The wire format is one datagram per line, '|' between fields, "TWS1|" first:
//
//     TWS1|H|session|password|name|port                     join -> host, once a second
//     TWS1|A|session|1                                     host -> join, accepted
//     TWS1|A|session|0|reason                               host -> join, refused
//     TWS1|S|session|hostname|count|member|member...        host -> all, once a second
//
// A member is "name~uuid~face~level~turfpoints~turf~look~address~rtt". Every text field is
// percent-encoded (only A-Za-z0-9 and .-_~ are left alone), so a name with a '|' or a '~'
// in it cannot break the frame; the parser decodes what it was given and ignores anything
// that does not fit, which is what makes it safe to run on whatever arrives on the port.
#include "session_core.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tw {
namespace session {

const char* const kMagic = "TWS1";
const unsigned kDefaultPort = 27700;
const unsigned kMaxMembers = 8;
const unsigned kMaxNameLength = 24;
const unsigned kMaxSites = 12;

// ---- small helpers ----------------------------------------------------------------

static std::string PercentEncode(const std::string& in) {
    static const char* hex = "0123456789ABCDEF";
    std::string out;
    out.reserve(in.size() + 8);
    for (unsigned char c : in) {
        const bool plain = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                           (c >= '0' && c <= '9') || c == '.' || c == '-' || c == '_' ||
                           c == '~';
        if (plain) {
            out.push_back(static_cast<char>(c));
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 0xF]);
        }
    }
    return out;
}

static int HexDigit(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
}

// Decodes %XX; a stray '%' is kept as-is rather than dropped, so a malformed field comes back
// as something rather than nothing (and the field is still bounded by its separator).
static std::string PercentDecode(const std::string& in) {
    std::string out;
    out.reserve(in.size());
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '%' && i + 2 < in.size()) {
            const int hi = HexDigit(in[i + 1]), lo = HexDigit(in[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out.push_back(static_cast<char>((hi << 4) | lo));
                i += 2;
                continue;
            }
        }
        out.push_back(in[i]);
    }
    return out;
}

// Splits on 'c', at most `limit` pieces (the last one keeps the rest, separators included).
static std::vector<std::string> Split(const std::string& text, char c, std::size_t limit = 0) {
    std::vector<std::string> out;
    std::string cur;
    for (char ch : text) {
        if (ch == c && (limit == 0 || out.size() + 1 < limit)) {
            out.push_back(cur);
            cur.clear();
        } else {
            cur.push_back(ch);
        }
    }
    out.push_back(cur);
    return out;
}

static bool ToInt(const std::string& text, int& out) {
    if (text.empty() || text.size() > 9) return false;
    std::size_t i = 0;
    bool negative = false;
    if (text[0] == '-') { negative = true; i = 1; if (text.size() == 1) return false; }
    long value = 0;
    for (; i < text.size(); ++i) {
        if (text[i] < '0' || text[i] > '9') return false;
        value = value * 10 + (text[i] - '0');
    }
    out = static_cast<int>(negative ? -value : value);
    return true;
}

static std::string FromInt(long value) {
    char buf[24];
    std::snprintf(buf, sizeof buf, "%ld", value);
    return buf;
}

static bool IsDigits(const std::string& text, std::size_t n) {
    if (text.size() != n) return false;
    for (char c : text)
        if (c < '0' || c > '9') return false;
    return true;
}

// ---- ids and fields ---------------------------------------------------------------

std::string NewSessionId(unsigned seed) {
    // Six digits, never leading with 0 (so it is never read as "000000" or an octal), and
    // mapped off a mulberry32 step: the id only has to be hard to guess on a LAN, and the
    // seed makes the test's expectation stable.
    unsigned x = seed * 2654435761u + 0x9E3779B9u;
    x ^= x >> 15; x *= 2246822519u;
    x ^= x >> 13; x *= 3266489917u;
    x ^= x >> 16;
    const unsigned id = 100000u + (x % 900000u);
    return FromInt(static_cast<long>(id));
}

bool ValidSessionId(const std::string& id) {
    return IsDigits(id, 6) && id != "000000";
}

bool ValidPassword(const std::string& password) {
    return password.empty() || IsDigits(password, 4);
}

// ---- turf -------------------------------------------------------------------------

std::string EncodeTurf(const std::vector<Site>& sites) {
    std::string out;
    std::size_t written = 0;
    for (const Site& site : sites) {
        if (written >= kMaxSites) break;
        if (site.racket_uid.size() > 24) continue;      // not a UID (a 64-bit id is 20)
        if (site.level < 1 || site.level > 10 || site.block < 0 || site.block > 8) continue;
        if (!out.empty()) out.push_back(',');
        out += FromInt(site.block);
        out.push_back(':');
        out += site.racket_uid.empty() ? std::string("0") : site.racket_uid;
        out.push_back(':');
        out += FromInt(site.level);
        ++written;
    }
    return out;
}

std::vector<Site> DecodeTurf(const std::string& text) {
    std::vector<Site> sites;
    for (const std::string& piece : Split(text, ',')) {
        if (piece.empty()) continue;
        const std::vector<std::string> parts = Split(piece, ':', 3);
        if (parts.size() != 3) continue;
        Site site;
        if (!ToInt(parts[0], site.block)) continue;
        if (!ToInt(parts[2], site.level)) continue;
        if (site.block < 0 || site.block > 8) continue;
        if (site.level < 1 || site.level > 10) continue;
        site.racket_uid = (parts[1] == "0") ? std::string() : parts[1];
        if (site.racket_uid.size() > 24) continue;
        sites.push_back(site);
        if (sites.size() >= kMaxSites) break;
    }
    return sites;
}

// ---- peer -------------------------------------------------------------------------

static std::string EncodePeer(const Peer& p);   // one member, in STATE's member format

static std::string EncodePeer(const Peer& p) {
    std::string out;
    out += PercentEncode(p.name.substr(0, kMaxNameLength));
    out += '~' + PercentEncode(p.session_uuid.substr(0, 40));
    out += '~' + FromInt(p.face);
    out += '~' + FromInt(p.level);
    out += '~' + FromInt(p.turf_points);
    out += '~' + PercentEncode(EncodeTurf(DecodeTurf(p.turf)));   // normalised
    out += '~' + PercentEncode(p.look.substr(0, 40));
    out += '~' + PercentEncode(p.address.substr(0, 48));
    out += '~' + FromInt(p.rtt_ms);
    return out;
}

static bool DecodePeer(const std::string& text, Peer& out) {
    const std::vector<std::string> f = Split(text, '~');
    if (f.size() < 9) return false;
    out.name = PercentDecode(f[0]).substr(0, kMaxNameLength);
    out.session_uuid = PercentDecode(f[1]).substr(0, 40);
    if (!ToInt(f[2], out.face)) return false;
    if (!ToInt(f[3], out.level)) return false;
    if (!ToInt(f[4], out.turf_points)) return false;
    out.turf = PercentDecode(f[5]);
    out.look = PercentDecode(f[6]).substr(0, 40);
    out.address = PercentDecode(f[7]).substr(0, 48);
    if (!ToInt(f[8], out.rtt_ms)) return false;
    return !out.name.empty();
}

// ---- packets ----------------------------------------------------------------------

std::string Encode(const HelloPacket& p) {
    std::string out = kMagic;
    out += "|H|" + PercentEncode(p.session_id);
    out += "|" + PercentEncode(p.password);
    out += "|" + PercentEncode(p.name.substr(0, kMaxNameLength));
    out += "|" + FromInt(static_cast<long>(p.port ? p.port : kDefaultPort));
    // The member's own line, as STATE's member format, after the four fields above.
    Peer self = p.self;
    self.name = p.name.substr(0, kMaxNameLength);
    out += "|" + EncodePeer(self);
    return out;
}

std::string RivalId(const std::string& session_uuid, const std::string& name) {
    // The same rule as localserver/session.py's rival_id: the member's id as the server
    // writes it, so "who is this rival" has one answer on both machines. FNV-1a is enough:
    // it is not a security boundary, it only has to be stable and spread the ids out.
    std::string seed = session_uuid.empty() ? name : session_uuid;
    unsigned long long hash = 1469598103934665603ULL;
    for (char c : seed) {
        hash ^= static_cast<unsigned char>(c);
        hash *= 1099511628211ULL;
    }
    char buf[32];
    std::snprintf(buf, sizeof buf, "%llu", 900000ULL + (hash >> 33) % 90000ULL);
    return buf;
}

std::string Encode(const AckPacket& p) {
    std::string out = kMagic;
    out += "|A|" + PercentEncode(p.session_id);
    out += "|";
    out += p.ok ? "1" : "0";
    if (!p.ok && !p.reason.empty()) out += "|" + PercentEncode(p.reason);
    return out;
}

std::string Encode(const StatePacket& p) {
    std::string out = kMagic;
    out += "|S|" + PercentEncode(p.session_id);
    out += "|" + PercentEncode(p.host_name.substr(0, kMaxNameLength));
    unsigned count = 0;
    for (const Peer& peer : p.members)
        if (!peer.name.empty()) ++count;
    count = count > kMaxMembers ? kMaxMembers : count;
    out += "|" + FromInt(static_cast<long>(count));
    for (const Peer& peer : p.members) {
        if (peer.name.empty() || --count == static_cast<unsigned>(-1)) break;
        out += "|" + EncodePeer(peer);
    }
    return out;
}

bool PeekType(const std::string& text, Type& type) {
    // "TWS1|X|", exactly: anything shorter is not one of ours.
    if (text.size() < 7) return false;
    if (std::memcmp(text.data(), kMagic, 4) != 0) return false;
    if (text[4] != '|') return false;
    switch (text[5]) {
    case 'H': type = Type::Hello; break;
    case 'A': type = Type::Ack; break;
    case 'S': type = Type::State; break;
    default: return false;
    }
    return text[6] == '|';
}

static bool Header(const std::string& text, Type want, std::vector<std::string>& fields) {
    Type type;
    if (!PeekType(text, type) || type != want) return false;
    fields = Split(text, '|');
    return fields.size() >= 3 && fields[0] == kMagic;
}

bool Decode(const std::string& text, Type& type, HelloPacket& out) {
    std::vector<std::string> f;
    if (!Header(text, Type::Hello, f) || f.size() < 5) return false;
    out.session_id = PercentDecode(f[2]).substr(0, 16);
    out.password = PercentDecode(f[3]).substr(0, 16);
    out.name = PercentDecode(f[4]).substr(0, kMaxNameLength);
    out.port = kDefaultPort;
    if (f.size() > 5) {
        int port = 0;
        if (ToInt(f[5], port) && port > 1023 && port < 65536)
            out.port = static_cast<unsigned>(port);
    }
    out.self = Peer{};
    out.self.name = out.name;
    if (f.size() > 6) DecodePeer(f[6], out.self);   // the member's turf, if it sent one
    out.self.name = out.name;                       // the HELLO's own name wins
    type = Type::Hello;
    return !out.name.empty();
}

bool Decode(const std::string& text, Type& type, AckPacket& out) {
    std::vector<std::string> f;
    if (!Header(text, Type::Ack, f) || f.size() < 4) return false;
    out.session_id = PercentDecode(f[2]).substr(0, 16);
    if (f[3] != "1" && f[3] != "0") return false;     // "maybe" is not a result
    out.ok = (f[3] == "1");
    out.reason = (f.size() > 4 && !out.ok) ? PercentDecode(f[4]).substr(0, 40) : std::string();
    type = Type::Ack;
    return true;
}

bool Decode(const std::string& text, Type& type, StatePacket& out) {
    std::vector<std::string> f;
    if (!Header(text, Type::State, f) || f.size() < 5) return false;
    out.session_id = PercentDecode(f[2]).substr(0, 16);
    out.host_name = PercentDecode(f[3]).substr(0, kMaxNameLength);
    int count = 0;
    if (!ToInt(f[4], count) || count < 0) return false;
    // The count is only a hint: the members that actually decode are what comes back, and
    // there are never more than kMaxMembers of them however many the packet claims.
    out.members.clear();
    for (std::size_t i = 5; i < f.size() && out.members.size() < kMaxMembers; ++i) {
        Peer peer;
        if (DecodePeer(f[i], peer)) out.members.push_back(peer);
    }
    type = Type::State;
    return !out.members.empty();
}

// ---- the panel --------------------------------------------------------------------

std::string Summary(const Status& status) {
    if (status.hosting) {
        return "Session: hosting " + status.session_id + " (" +
               FromInt(static_cast<long>(status.peers)) + " player" +
               (status.peers == 1 ? "" : "s") + ")";
    }
    if (status.joined) {
        return "Session: joined " + status.session_id + " at " + status.host_address;
    }
    return "Session: not in one";
}

const char* RowLabel(int row) {
    switch (row) {
    case RowSession: return "Session";
    case RowId: return "Session ID";
    case RowPassword: return "Password";
    case RowAddress: return "Host address";
    case RowNickname: return "Nickname";
    case RowHost: return "Host session";
    case RowJoin: return "Join session";
    case RowLeave: return "Leave session";
    case RowPlayers: return "Players";
    case RowStatus: return "Status";
    default: return "";
    }
}

static std::string StatusLine(const Status& status) {
    if (status.hosting)
        return std::string("hosting ") + status.session_id +
               (status.password.empty() ? " (no password)" : " - password " + status.password);
    if (status.joined)
        return std::string("joined ") + status.session_id + " at " + status.host_address;
    return "Not in a session - host one, or join with a Session ID";
}

std::vector<PanelText> PanelRows(const Status& status) {
    std::vector<PanelText> rows;
    rows.push_back(PanelText{ RowLabel(RowSession),
                              status.hosting ? "HOST" : (status.joined ? "JOINED" : "OFFLINE") });
    rows.push_back(PanelText{
        RowLabel(RowId), status.session_id.empty() ? std::string("------") : status.session_id });
    rows.push_back(PanelText{
        RowLabel(RowPassword), status.password.empty() ? std::string("(none)") : status.password });
    rows.push_back(PanelText{ RowLabel(RowAddress), status.host_address.empty()
                                                        ? std::string("127.0.0.1")
                                                        : status.host_address });
    rows.push_back(PanelText{ RowLabel(RowNickname), status.name.empty() ? std::string("Player")
                                                                        : status.name });
    rows.push_back(PanelText{ RowLabel(RowHost),
                              status.hosting ? "(hosting)"
                                             : "Start it for friends on this network" });
    rows.push_back(PanelText{ RowLabel(RowJoin),
                              status.joined ? "(joined)" : "Use the ID and password above" });
    rows.push_back(PanelText{ RowLabel(RowLeave), (status.hosting || status.joined)
                                                      ? "(Enter)"
                                                      : "(not in a session)" });
    std::string players = "0";
    if (!status.roster.empty()) {
        players = FromInt(static_cast<long>(status.peers)) + ": ";
        for (std::size_t i = 0; i < status.roster.size(); ++i) {
            if (i) players += ", ";
            players += status.roster[i].name;
            if (i == 0) players += " (host)";
        }
    }
    rows.push_back(PanelText{ RowLabel(RowPlayers), players });
    rows.push_back(PanelText{ RowLabel(RowStatus),
                              status.message.empty() ? StatusLine(status) : status.message });
    return rows;
}

Field RowField(const Status& status, int row) {
    // The fields are set up before anyone is in the session: a player can type all four
    // before pressing Host or Join. Once a session runs the page is a status board.
    if (status.hosting || status.joined) {
        if (row == RowNickname) return Field::Nickname;   // renaming works mid-session
        return Field::None;
    }
    switch (row) {
    case RowId: return Field::SessionId;
    case RowPassword: return Field::Password;
    case RowAddress: return Field::Address;
    case RowNickname: return Field::Nickname;
    default: return Field::None;
    }
}

PanelAction RowAction(const Status& status, int row, Field& field) {
    field = RowField(status, row);
    if (field != Field::None) return PanelAction::None;
    if (row == RowHost) return status.hosting ? PanelAction::None : PanelAction::Host;
    if (row == RowJoin) return status.joined ? PanelAction::None : PanelAction::Join;
    if (row == RowLeave) return (status.hosting || status.joined) ? PanelAction::Leave
                                                                  : PanelAction::None;
    return PanelAction::None;
}

std::size_t FieldLimit(Field field) {
    switch (field) {
    case Field::SessionId: return 6;
    case Field::Password: return 4;
    case Field::Nickname: return kMaxNameLength;
    default: return 48;                                  // an address, with a port
    }
}

bool FieldTakes(Field field, char c) {
    if (field == Field::Address) return (c >= '0' && c <= '9') || c == '.' || c == ':';
    if (field == Field::SessionId || field == Field::Password) return c >= '0' && c <= '9';
    // a name: letters, digits, space, and the three marks a nick tends to have. '|' and '~'
    // are the frame's separators, so they are refused here as well as escaped on the wire.
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
           c == ' ' || c == '-' || c == '_' || c == '.';
}

bool FieldAccepts(Field field, const std::string& text) {
    switch (field) {
    case Field::SessionId: return ValidSessionId(text);
    case Field::Password: return ValidPassword(text);
    case Field::Nickname: return !text.empty() && text.size() <= kMaxNameLength;
    case Field::Address: return !text.empty() && text.size() <= 48;
    default: return false;
    }
}

}  // namespace session
}  // namespace tw
