// The Unlock all content press, run against a real profile on this machine.
//
// camera/patch/unlock_all_content.cpp is what the menu's UNLOCK page calls. It cannot be
// built without the game, but what it *writes* is nothing but JSON, so this harness gives
// it the menu's own JSON tree (json_util.h) and a few filesystem helpers with the same
// names as the menu's, then runs it on a state.json:
//
//   * a fresh profile gets the flag, an empty job board and a joined event, and nothing
//     else - the bags are the server's job now (localserver/state.py ensure_playable);
//   * a profile that was played between two presses keeps its values (only the flag and
//     the board's Day are touched);
//   * a profile without LocalServer/state.json but with state.json next to the launcher is
//     written too, and a folder with neither says "start the game once" rather than
//     pretending;
//   * the server's own rules (localserver/unlock_rules.py) work on the result: the flag is
//     what state.unlocked reads, and ensure_playable turns it into the full bags.
//
// The last check crosses into Python on purpose: the two halves of the feature - what the
// menu writes and what the server makes of it - are what has to agree, and that is the one
// thing neither repository can test on its own.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

#include <sys/stat.h>

#include "json_util.h"

static int g_checks = 0;
static int g_failures = 0;

static void check(bool ok, const char* what, const std::string& detail = "") {
    ++g_checks;
    if (!ok) ++g_failures;
    std::printf("%s  %-46s %s\n", ok ? "ok  " : "FAIL", what, detail.c_str());
}

// ---- the menu's file helpers, with the same names -------------------------------
static std::string g_dir;

// The menu's GameDir() answers with the folder *and* its separator (the game's own paths
// are built by appending "\" to it), which is what the press relies on.
static std::string GameDir() { return g_dir.empty() ? std::string() : g_dir + "/"; }

static bool ReadFileText(const std::string& path, std::string& out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    char buf[65536];
    size_t n;
    out.clear();
    while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) out.append(buf, n);
    std::fclose(f);
    return true;
}

static bool WriteFileText(const std::string& path, const std::string& text) {
    FILE* f = std::fopen(path.c_str(), "wb");
    if (!f) return false;
    std::fwrite(text.data(), 1, text.size(), f);
    std::fclose(f);
    return true;
}

static void Touch(const std::string& path) {
    FILE* f = std::fopen(path.c_str(), "ab");    // like touch(1): create or bump the mtime
    if (f) std::fclose(f);
}

static void TW_Log(const char* fmt, ...) { (void)fmt; }

#include "unlock_all_content.cpp"

// ---- profiles -------------------------------------------------------------------
static bool write_text(const std::string& path, const std::string& text) {
    return WriteFileText(path, text);
}

static bool read_json(const std::string& path, tw::json::Value& out) {
    std::string text;
    return ReadFileText(path, text) && tw::json::parse(text, out);
}

// A member that is an object: Value::operator[] does not set the type of what it creates,
// so a test that builds one says so here (the menu's own code does the same explicitly).
static tw::json::Value& object(tw::json::Value& parent, const std::string& key) {
    tw::json::Value& v = parent[key];
    v.type = tw::json::Value::Type::Object;
    return v;
}

// The shape of a profile the server writes (localserver/state.py new_player), trimmed to
// what this feature reads and writes.
static std::string profile(const std::string& extra) {
    return std::string("{\n \"version\": 8,\n \"player\": {\n") +
           "  \"PlayerDataBag\": {\"PlayerDataID\": \"1001\", \"Name\": \"Player\", \"Face\": \"0\"}\n" +
           extra + " },\n \"opponents\": []\n}\n";
}

static int run_python(const std::string& code) {
    return std::system(code.c_str());
}

int main(int argc, char** argv) {
    const std::string server = argc > 1 ? argv[1] : "localserver";
    char tmpl[] = "/tmp/unlock-content-XXXXXX";
    if (!mkdtemp(tmpl)) {
        std::printf("cannot make a work directory\n");
        return 2;
    }
    const std::string work = tmpl;

    // ---- 1. a fresh install: only LocalServer/state.json exists ---------------------------------
    g_dir = work + "/fresh";
    run_python(("mkdir -p '" + g_dir + "/LocalServer'").c_str());
    const std::string fresh = g_dir + "/LocalServer/state.json";
    write_text(fresh, profile(""));
    {
        std::string reply = UnlockAllContent();
        tw::json::Value root;
        bool parsed = read_json(fresh, root);
        check(parsed, "the press leaves readable JSON", reply);
        tw::json::Value* player = root.find("player");
        tw::json::Value* bag = player ? player->find("UnlockBag") : nullptr;
        check(bag && bag->find("All") && bag->find("All")->boolean,
              "UnlockBag.All is set");
        tw::json::Value* errands = player ? player->find("ErrandsBag") : nullptr;
        check(errands && errands->find("Day") && errands->find("Day")->str.empty(),
              "the job board is reset (Day empty)");
        check(errands && errands->find("Slots") && errands->find("Slots")->array.size() == 3,
              "the board has its three slots");
        tw::json::Value* trials = player ? player->find("TrialsBag") : nullptr;
        const long long now = static_cast<long long>(std::time(nullptr));
        check(trials && trials->find("OptedIn") && trials->find("OptedIn")->integer == 1,
              "the event is joined");
        check(trials && trials->find("End") && trials->find("End")->integer > now,
              "the event is running");
        // The press no longer invents content: the bags wait for the server.
        check(!player->find("InventoryBag") && !player->find("FavoursBag") &&
              !player->find("EnforcerUpgradesBag"),
              "no content bags written by the menu");
        check(reply.find("no profile") == std::string::npos, "it does not ask for a profile");
        struct stat info;
        check(::stat(fresh.c_str(), &info) == 0 && info.st_size > 0,
              "the profile is written where the server reads it");
    }

    // ---- 2. pressing it twice changes nothing, and a played profile keeps its values ----
    {
        tw::json::Value root;
        read_json(fresh, root);
        tw::json::Value& player = *root.find("player");
        // what the player did between the two presses
        object(player, "CurrencyBag")["Gold"].setString("7");
        player["FavoursBag"].type = tw::json::Value::Type::Array;
        player["FavoursBag"].array.clear();
        player["EnforcerUpgradesBag"].type = tw::json::Value::Type::Array;
        player["EnforcerUpgradesBag"].array.clear();
        std::string before = tw::json::dump(root, 1);
        write_text(fresh, before);

        std::string reply = UnlockAllContent();
        std::string after;
        ReadFileText(fresh, after);
        tw::json::Value again;
        read_json(fresh, again);
        tw::json::Value& p2 = *again.find("player");
        check(p2.find("CurrencyBag") && p2.find("CurrencyBag")->find("Gold")->str == "7",
              "a spent balance stays spent", reply);
        check(p2.find("FavoursBag") && p2.find("FavoursBag")->array.empty(),
              "a bag the player emptied is not refilled");
        check(reply.find("already unlocked") != std::string::npos,
              "the second press says so", reply);
        check(before == after, "the second press writes nothing");
    }

    // ---- 3. a profile next to the launcher, with no LocalServer folder -------------------
    g_dir = work + "/portable";
    run_python(("mkdir -p '" + g_dir + "'").c_str());
    write_text(g_dir + "/state.json", profile(""));
    {
        std::string reply = UnlockAllContent();
        tw::json::Value root;
        read_json(g_dir + "/state.json", root);
        tw::json::Value* bag = root.find("player")->find("UnlockBag");
        check(bag && bag->find("All")->boolean, "state.json alone is unlocked too", reply);
    }

    // ---- 4. no profile at all -------------------------------------------------------------
    g_dir = work + "/empty";
    run_python(("mkdir -p '" + g_dir + "'").c_str());
    {
        std::string reply = UnlockAllContent();
        check(reply.find("start the game once") != std::string::npos,
              "no profile: it says to start the game", reply);
    }

    // ---- 5. the server's half of the same profile ----------------------------------------
    // The rules module reads what the press wrote and says what the server will fill; then
    // the server itself is run on the file (no socket), which must produce the bags.
    g_dir = work + "/server";
    run_python(("mkdir -p '" + g_dir + "/LocalServer'").c_str());
    write_text(g_dir + "/LocalServer/state.json", profile(""));
    {
        UnlockAllContent();
        const std::string py =
            "cd '" + server + "' && python3 - <<'PY'\n"
            "import sys\n"
            "sys.path.insert(0, '.')\n"
            "import unlock_rules, state, handlers\n"
            "rules = unlock_rules.Rules()\n"
            "print('rules:', rules.summary())\n"
            "handlers.STATE = state.State('" + g_dir + "/LocalServer/state.json')\n"
            "p = handlers._player()\n"
            "assert state.unlocked(p), 'the server did not read the flag'\n"
            "assert state.filled(p), 'the server did not fill the profile'\n"
            "bags = rules.wishlist()\n"
            "have = {\n"
            "    'EnforcerUpgradesBag': {u['Item1'] for u in p['EnforcerUpgradesBag']},\n"
            "    'FavoursBag': {f['FavourDefinitionUID'] for f in p['FavoursBag']},\n"
            "    'InventoryBag': {i['StoreItemID'] for i in p['InventoryBag']},\n"
            "    'CustomizationBag': set(p['CustomizationBag']['ClothingStoreItemUIDs']),\n"
            "}\n"
            "for key, want in bags.items():\n"
            "    missing = set(want) - have[key]\n"
            "    assert not missing, (key, sorted(missing)[:3])\n"
            "print('filled:', len(have['InventoryBag']), 'items,', len(have['FavoursBag']), 'cards')\n"
            "PY\n";
        int rc = run_python(py);
        check(rc == 0, "the server fills what the menu flagged", rc == 0 ? "" : "see above");
    }

    std::printf("%d check(s), %d failure(s)\n", g_checks, g_failures);
    run_python(("rm -rf '" + work + "'").c_str());
    return g_failures ? 1 : 0;
}
