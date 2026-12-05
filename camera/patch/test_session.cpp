// test_session.cpp - the Session panel and the LAN session protocol, on this machine.
//
//     python camera/tools/run_tests.py
//
// One UDP port is the only thing between two players, so the two things that can go wrong
// are both in this file: a packet that is not ours must be ignored (the port is shared with
// the game's own traffic and whatever else is on the LAN), and a packet that *is* ours but
// was written by a broken or hostile client must not run the host off the end of a field.
// The parser claims are checked against hostile input here: wrong magic, a count larger than
// the datagram, a member with too few fields, a name with the separators inside it, and a
// 4 KB packet consisting of nothing but separators.
//
// The panel half is checked the way a player sees it: what the rows say in each state, which
// row is editable, and what Enter does to it.
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "session_core.h"
#include "session_menu.h"

using namespace tw::session;

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* what, const std::string& detail = "") {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s  %-52s %s\n", ok ? "ok  " : "FAIL", what, detail.c_str());
}

static std::string Value(const std::vector<PanelText>& rows, const std::string& label) {
    for (const PanelText& row : rows)
        if (row.label == label) return row.value;
    return "<no row>";
}

int main() {
    // ---- ids and passwords -------------------------------------------------------
    {
        const std::string id = NewSessionId(42);
        check(ValidSessionId(id), "a generated id is valid", id);
        check(id.size() == 6 && id[0] != '0', "six digits, never leading 0", id);
        check(NewSessionId(42) == id, "the same seed is the same id", id);
        check(NewSessionId(43) != id, "a new seed is a new id", NewSessionId(43));
        check(ValidSessionId("123456"), "123456 is valid");
        check(!ValidSessionId("12345"), "five digits is not");
        check(!ValidSessionId("1234567"), "seven digits is not");
        check(!ValidSessionId("12a456"), "a letter is not");
        check(!ValidSessionId("000000"), "000000 is not");
        check(!ValidSessionId(""), "empty is not");
        check(ValidPassword(""), "no password is allowed");
        check(ValidPassword("1234"), "four digits is allowed");
        check(!ValidPassword("12345"), "five digits is not");
        check(!ValidPassword("12x4"), "a letter is not");
    }

    // ---- turf --------------------------------------------------------------------
    {
        std::vector<Site> sites;
        sites.push_back(Site{ 0, "518436766349603219", 4 });
        sites.push_back(Site{ 3, "657586769918417613", 10 });
        sites.push_back(Site{ 5, "", 1 });                 // an empty lot
        const std::string encoded = EncodeTurf(sites);
        const std::vector<Site> back = DecodeTurf(encoded);
        check(back.size() == 3, "three sites survive a round trip", encoded);
        check(back[0].racket_uid == sites[0].racket_uid && back[0].level == 4, "first site intact");
        check(back[2].racket_uid.empty(), "an empty lot stays empty");
        check(EncodeTurf(DecodeTurf(encoded)) == encoded, "the encoding is stable");

        std::vector<Site> too_many;
        for (int i = 0; i < 40; ++i) too_many.push_back(Site{ i % 9, "1", 2 });
        check(DecodeTurf(EncodeTurf(too_many)).size() <= kMaxSites, "a turf is capped");

        // junk
        check(DecodeTurf("").empty(), "an empty turf decodes to nothing");
        check(DecodeTurf(",,,,,,,").empty(), "separators only decode to nothing");
        check(DecodeTurf("1:2:3:4:5").empty(), "a site with too many parts is dropped");
        check(DecodeTurf("x:y:z").empty(), "a site that is not numbers is dropped");
        check(DecodeTurf("99:1:99").empty(), "a block and level out of range are dropped");
        check(DecodeTurf(std::string(4000, ',')).empty(), "4 KB of separators is nothing");
        check(DecodeTurf("0:123456789012345678901234567890:3").empty(),
              "a UID that is too long is dropped");
        check(DecodeTurf("0:" + std::string(3000, 'a') + ":3").empty(),
              "an oversized field is dropped");
    }

    // ---- packets -----------------------------------------------------------------
    {
        HelloPacket hello;
        hello.session_id = "123456";
        hello.password = "1234";
        hello.name = "Player";
        hello.port = 27700;
        const std::string text = Encode(hello);
        check(text.rfind("TWS1|H|123456|1234|Player|27700", 0) == 0, "a hello looks like a hello",
              text);

        Type type = Type::State;
        HelloPacket got;
        check(Decode(text, type, got) && type == Type::Hello, "a hello decodes");
        check(got.session_id == "123456" && got.password == "1234" && got.name == "Player",
              "every hello field survives", got.session_id + "/" + got.password + "/" + got.name);
        check(got.port == 27700, "the port survives");

        // a name with every separator in it, and a '%' that is not an escape
        HelloPacket odd = hello;
        odd.name = "a|b~c%d e";
        HelloPacket odd_back;
        check(Decode(Encode(odd), type, odd_back) && odd_back.name == odd.name,
              "a name with | ~ and % survives", odd_back.name);
        check(Encode(odd).find("a|b") == std::string::npos, "the separators were escaped",
              Encode(odd));

        AckPacket ack;
        ack.session_id = "123456";
        ack.ok = true;
        Type ack_type;
        AckPacket ack_back;
        check(Decode(Encode(ack), ack_type, ack_back) && ack_back.ok, "an accepted ack decodes");
        ack.ok = false;
        ack.reason = "wrong password";
        check(Decode(Encode(ack), ack_type, ack_back) && !ack_back.ok &&
                  ack_back.reason == "wrong password",
              "a refused ack keeps its reason", ack_back.reason);

        StatePacket state;
        state.session_id = "123456";
        state.host_name = "Hosty";
        for (int i = 0; i < 3; ++i) {
            Peer peer;
            peer.name = "P" + std::to_string(i);
            peer.session_uuid = "uuid-" + std::to_string(i);
            peer.face = 1000 * (i + 1);
            peer.level = 10 + i;
            peer.turf_points = 5;
            peer.turf = EncodeTurf({ Site{ i, "42", 3 } });
            peer.look = "dragon";
            peer.address = "192.168.1.20:27700";
            peer.rtt_ms = 12 * (i + 1);
            state.members.push_back(peer);
        }
        const std::string state_text = Encode(state);
        Type state_type;
        StatePacket state_back;
        check(Decode(state_text, state_type, state_back) && state_type == Type::State,
              "a state decodes", state_text.substr(0, 40));
        check(state_back.members.size() == 3, "all three members are there");
        check(state_back.host_name == "Hosty", "the host name survives");
        check(state_back.members[1].face == 2000 && state_back.members[1].level == 11,
              "face and level survive");
        check(state_back.members[1].turf == state.members[1].turf, "a member's turf survives",
              state_back.members[1].turf);
        check(state_back.members[2].rtt_ms == 36, "the round trip survives");
        check(Decode(Encode(state_back), state_type, state) && state.members.size() == 3,
              "a state re-encodes to itself");

        // ---- hostile and foreign input ------------------------------------------
        const char* junk[] = {
            "", "|", "TWS1", "TWS1|", "TWS1|H", "TWS1|X|123456|1|n",
            "TWS1|H|", "TWS1|H|1|2", "TWS1|S|1|h|5", "TWS1|S|1|h|999999999999",
            "TWS1|S|1|h|-5", "TWS1|S|1|h|2|too~few~fields", "TWS1|S|1|h|2|||||||||",
            "GET / HTTP/1.1", "{\"json\":true}", "\x01\x02\x03\x04\x05\x06\x07",
            "TWS1|A|", "TWS1|A|1", "TWS1|A|1|maybe",
        };
        bool all_refused = true;
        for (const char* raw : junk) {
            const std::string text_in(raw);
            Type t;
            HelloPacket h;
            AckPacket a;
            StatePacket s;
            if (Decode(text_in, t, h) || Decode(text_in, t, a) || Decode(text_in, t, s)) {
                all_refused = false;
                std::printf("        accepted junk: %s\n", raw);
            }
        }
        check(all_refused, "20 junk packets are all ignored");

        // a member count far larger than the packet is never a loop bound
        std::string big = "TWS1|S|123456|host|2000";
        for (int i = 0; i < 20; ++i)
            big += "|m" + std::to_string(i) + "~u~1~1~1~~l~a~1";
        Type t2;
        StatePacket s2;
        check(Decode(big, t2, s2) && s2.members.size() <= kMaxMembers,
              "a count over the limit is clamped", std::to_string(s2.members.size()));

        // and 4 KB of '|' does not loop
        check(!Decode(std::string(4096, '|'), t2, s2), "4 KB of separators is not a packet");
        check(!PeekType(std::string(4096, '|'), t2), "and PeekType agrees");

        Type peek;
        check(PeekType("TWS1|H|1", peek) && peek == Type::Hello, "PeekType spots a hello");
        check(PeekType("TWS1|S|", peek) && peek == Type::State, "PeekType spots a state");
        check(!PeekType("TWS1|H", peek), "PeekType needs the second separator");
        check(!PeekType("bombd", peek), "PeekType ignores the game's own traffic");

        // a peer with an empty name is dropped rather than shown as a blank row
        std::string nameless = "TWS1|S|123456|host|1|~u~1~1~1~~l~a~1";
        check(!Decode(nameless, t2, s2), "a nameless member is refused");
    }

    // ---- the panel ---------------------------------------------------------------
    {
        // The labels are the menu's, in the order the menu builds its rows from.
        check(std::string(RowLabel(RowSession)) == "Session", "row 0 is Session");
        check(std::string(RowLabel(RowNickname)) == "Nickname", "row 4 is Nickname");
        check(std::string(RowLabel(RowStatus)) == "Status", "row 9 is Status");

        Status off;
        off.name = "Kai";
        std::vector<PanelText> rows = PanelRows(off);
        check(rows.size() == RowCount, "ten rows", std::to_string(rows.size()));
        check(Value(rows, "Session") == "OFFLINE", "offline says OFFLINE");
        check(Value(rows, "Session ID") == "------", "an offline id reads ------");
        check(Value(rows, "Password") == "(none)", "no password reads (none)");
        check(Value(rows, "Host address") == "127.0.0.1", "a default address is offered");
        check(Value(rows, "Nickname") == "Kai", "the nickname is this player's");
        check(Summary(off) == "Session: not in one", "the summary says not in one");

        Field field = Field::None;
        check(RowAction(off, RowHost, field) == PanelAction::Host && field == Field::None,
              "Enter on Host session hosts");
        check(RowAction(off, RowJoin, field) == PanelAction::Join, "Enter on Join session joins");
        check(RowAction(off, RowLeave, field) == PanelAction::None,
              "Leave does nothing when not in a session");
        check(RowAction(off, RowId, field) == PanelAction::None && field == Field::SessionId,
              "the session id is a field");
        check(RowAction(off, RowPassword, field) == PanelAction::None && field == Field::Password,
              "the password is a field");
        check(RowAction(off, RowAddress, field) == PanelAction::None && field == Field::Address,
              "the address is a field");
        check(RowAction(off, RowNickname, field) == PanelAction::None && field == Field::Nickname,
              "the nickname is a field");

        // the four fields' rules
        check(FieldAccepts(Field::SessionId, "123456"), "an id is six digits");
        check(!FieldAccepts(Field::SessionId, "12345"), "five digits is not an id");
        check(FieldAccepts(Field::Password, ""), "an empty password is allowed");
        check(!FieldAccepts(Field::Password, "12345"), "five digits is not a password");
        check(FieldAccepts(Field::Address, "192.168.1.5:27700"), "an address takes a port");
        check(!FieldAccepts(Field::Address, ""), "an empty address is not one");
        check(FieldAccepts(Field::Nickname, "Big Smile Lee"), "a name takes spaces");
        check(!FieldAccepts(Field::Nickname, ""), "an empty name is not one");
        check(FieldLimit(Field::SessionId) == 6 && FieldLimit(Field::Password) == 4,
              "the id and password stop at their length");
        check(!FieldTakes(Field::SessionId, 'a'), "a letter is not typed into an id");
        check(FieldTakes(Field::Address, ':') && FieldTakes(Field::Address, '.'),
              "an address takes ':' and '.'");
        check(!FieldTakes(Field::Nickname, '|') && !FieldTakes(Field::Nickname, '~'),
              "a name refuses the frame's separators");

        Status host;
        host.hosting = true;
        host.name = "Kai";
        host.session_id = "123456";
        host.password = "1234";
        host.peers = 3;
        Peer p;
        p.name = "Rex";
        p.face = 4200;
        p.level = 12;
        p.rtt_ms = 8;
        host.roster.push_back(p);
        rows = PanelRows(host);
        check(Value(rows, "Session") == "HOST", "hosting says HOST");
        check(Value(rows, "Session ID") == "123456", "the host's id is shown");
        check(Value(rows, "Players") == "3: Rex (host)", "the roster is listed as given",
              Value(rows, "Players"));
        check(Summary(host) == "Session: hosting 123456 (3 players)", "the summary names the id",
              Summary(host));
        check(RowAction(host, RowId, field) == PanelAction::None && field == Field::None,
              "a host does not edit the id in place");
        check(RowAction(host, RowNickname, field) == PanelAction::None &&
                  field == Field::Nickname,
              "but a host can still rename");
        check(RowAction(host, RowLeave, field) == PanelAction::Leave,
              "Enter on Leave stops hosting");
        check(RowAction(host, RowHost, field) == PanelAction::None,
              "Host does nothing when already hosting");

        Status joined;
        joined.joined = true;
        joined.name = "Kai";
        joined.session_id = "654321";
        joined.host_address = "192.168.1.5";
        rows = PanelRows(joined);
        check(Value(rows, "Session") == "JOINED", "joining says JOINED");
        check(Value(rows, "Host address") == "192.168.1.5", "the host address is shown");
        check(RowAction(joined, RowJoin, field) == PanelAction::None,
              "Join does nothing when already in a session");
        check(RowAction(joined, RowLeave, field) == PanelAction::Leave, "Enter on Leave leaves");
        check(Summary(joined) == "Session: joined 654321 at 192.168.1.5", "the summary says joined",
              Summary(joined));

        Status with_message;
        with_message.name = "Kai";
        with_message.message = "wrong password";
        rows = PanelRows(with_message);
        check(Value(rows, "Status") == "wrong password", "a message wins over the state line");
    }

    // ---- the enforcer's level, from the game's own XP table ---------------------------
    {
        // The percentages the raid screen compares: a member at published level L must read
        // as level L on the host's map, not as level 1 (the field is XP, not a level).
        struct { long long xp; int level; } cases[] = {
            { 0, 1 }, { 174, 1 }, { 175, 2 }, { 8200, 5 }, { 213800, 12 }, { 902300, 20 },
            { 17177050, 50 }, { 99999999, 50 },
        };
        bool all = true;
        for (const auto& c : cases) {
            const int got = LevelForXp(c.xp);
            if (got != c.level) {
                all = false;
                std::printf("        xp %lld: got level %d, wanted %d\n", c.xp, got, c.level);
            }
        }
        check(all, "the XP table gives the level the server gives", "8 cases");
    }

    // ---- the rival id both machines agree on -----------------------------------------
    {
        // localserver/session.py's rival_id has to produce the same numbers; its own test
        // (tools/test_session.py) checks these same values from the python side.
        check(RivalId("1001", "x") == "958979", "rival id of 1001", RivalId("1001", "x"));
        check(RivalId("970509", "x") == "947114", "rival id of 970509", RivalId("970509", "x"));
        check(RivalId("", "Rex the Kid") == "954322", "a nickname with the separators in it",
              RivalId("", "Rex the Kid"));
        check(RivalId("1001", "x") == RivalId("1001", "another name"),
              "the id does not depend on the name when there is one");
        check(RivalId("1001", "x") != RivalId("1002", "x"), "and two players differ");
    }

    // ---- what the page hands the server ------------------------------------------
    {
        // The typed values are what Host/Join use, and once a session is open the net
        // thread's values are the session's: a keystroke cannot rewrite someone's id.
        tw::session::Edits edits;
        Status status;
        tw::session::ApplyEdits(status, edits);
        check(status.name == "Player", "an unnamed player is Player", status.name);

        edits.has_name = true;
        edits.name = "Kai";
        edits.has_id = true;
        edits.id = "123456";
        edits.has_password = true;
        edits.password = "1234";
        edits.has_address = true;
        edits.address = "192.168.1.5";
        tw::session::ApplyEdits(status, edits);
        check(status.name == "Kai" && status.session_id == "123456" &&
                  status.password == "1234" && status.host_address == "192.168.1.5",
              "the typed values are used before a session", status.host_address);

        Status live;
        live.name = "Kai";
        live.hosting = true;
        live.session_id = "999999";
        tw::session::ApplyEdits(live, edits);
        check(live.session_id == "999999", "a running session's id wins over an edit",
              live.session_id);
        check(live.name == "Kai", "the nickname is still this player's");

        // session.json: the server reads it, so what it says has to be the roster, escaped.
        Status session;
        session.hosting = true;
        session.session_id = "123456";
        std::vector<Peer> rivals;
        Peer rex;
        rex.name = "Rex \"the kid\"";
        rex.session_uuid = "k2:rex";
        rex.face = 4200;
        rex.level = 12;
        rex.look = "dragon";
        rex.turf = EncodeTurf({ Site{ 0, "518436766349603219", 3 } });
        rivals.push_back(rex);
        const std::string json = tw::session::SessionJson(session, rivals, "1001");
        check(json.find("\"session\": \"123456\"") != std::string::npos, "the session id is in it");
        check(json.find("\"role\": \"host\"") != std::string::npos, "the role is in it");
        check(json.find("\"name\": \"Rex \\\"the kid\\\"\"") != std::string::npos,
              "a quote in a name is escaped");
        check(json.find("\"face\": 4200") != std::string::npos, "the face is in it");
        check(json.find("\"racket\": \"518436766349603219\"") != std::string::npos,
              "the turf's racket is in it");
        check(json.find("\n") != std::string::npos && json.back() == '\n',
              "it is a text file with a final newline");

        // A refused typo is refused where it is typed, with the reason the row will show.
        // (SessionKey is the DLL's; these are the same rules it asks: FieldAccepts.)
        check(!FieldAccepts(Field::SessionId, "12345"), "a five-digit id is refused");
        check(!FieldAccepts(Field::Password, "12"), "a two-digit password is refused");
        check(!FieldAccepts(Field::Nickname, std::string(25, 'a')), "a 25-character name is long");
        check(FieldAccepts(Field::Nickname, std::string(24, 'a')), "24 is not");
        check(!FieldAccepts(Field::Address, std::string(49, '1')), "a 49-character address is long");

        // no session: the file is removed, which puts the AI rivals back
        Status none;
        check(!tw::session::WriteSessionFile(none, rivals, ""),
              "no game folder: nothing is claimed to be written");
        check(tw::session::SessionJson(none, {}, "1001").find("\"rivals\": []") !=
                  std::string::npos,
              "an empty roster is an empty array");
    }

    std::printf("\n%d check(s), %d failure(s)\n", g_checks, g_failures);
    return g_failures == 0 ? 0 : 1;
}
