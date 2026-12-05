// Unlock all content: what the menu's UNLOCK page writes into the profile.
//
// The press used to fill the bags itself - every enforcer upgrade, every weapon, every
// piece of clothing - from LocalServer/devdata/gamedb.json, a 15 MB analysis dump. The
// server does not ship that file, so on a fresh install the press stopped at
// "UnlockAll failed: gamedb.json not found" and the game stayed as it was.
//
// All of that content is served from the server's own data/*.json now, and the server
// fills the profile from them the first time it sees UnlockBag.All (state.ensure_playable,
// the same rules as unlock_rules.json). So this file's job is the one thing only the menu
// can decide: that the player wants the profile unlocked. It writes:
//
//   player.UnlockBag.All      the flag: the whole job catalogue, every favour card at any
//                             level, the event kept live and joined, no rival cooldowns,
//                             the street paying every time, and the profile filled
//   player.ErrandsBag.Day     "" so the board is drawn again from that catalogue at once,
//                             instead of at the next UTC rollover
//   player.TrialsBag.*        a rotation that starts now and is joined, so the events
//                             screen has a live challenge from the first read
//
// It writes nothing else: an existing bag, balance or level is left exactly as it was, so
// pressing this twice cannot undo what the player did in between, and a profile that was
// already unlocked is not touched at all. Deleting UnlockBag from state.json (the README's
// own instruction) puts the story ladder back with nothing else undone.
//
// These helpers come from the menu (they are what this file is included into):
//   GameDir(), ReadFileText(), WriteFileText(), Touch(), TW_Log(), and the
//   tw::json::Value tree of the menu's json_util.h (parse, dump, setInt, setString).
// The two profiles are the one the client loads (LocalServer/state.json) and the copy next
// to the launcher (state.json); whichever exists is written.
std::string UnlockAllContent() {
    using tw::json::Value;                 // the menu's json_util.h, included above this file
    const std::string dir = GameDir();
    if (dir.empty()) return "UnlockAll failed: game folder not found";

    const char* candidates[] = {"LocalServer/state.json", "state.json"};
    int seen = 0, edited = 0, unlocked = 0;
    std::string last = "";

    for (const char* rel : candidates) {
        const std::string path = dir + rel;
        std::string text;
        if (!ReadFileText(path, text)) continue;
        ++seen;
        Value root;
        if (!tw::json::parse(text, root) || !root.isObject()) {
            last = "UnlockAll failed: " + std::string(rel) + " is not readable JSON";
            continue;
        }
        Value* player = root.find("player");
        if (!player || !player->isObject()) {
            last = "UnlockAll failed: " + std::string(rel) + " has no profile in it";
            continue;
        }

        bool changed = false;

        // 1. The flag. Merged, not replaced: anything else the file keeps in the bag stays.
        Value* bag = player->find("UnlockBag");
        if (!bag || !bag->isObject()) {
            bag = &(*player)["UnlockBag"];
            bag->type = Value::Type::Object;
            bag->object.clear();
            changed = true;
        }
        Value* flag = bag->find("All");
        if (!flag || flag->type != Value::Type::Bool || !flag->boolean) {
            Value& all = (*bag)["All"];
            all.type = Value::Type::Bool;
            all.boolean = true;
            changed = true;
        }
        ++unlocked;

        // 2. The job board: an empty Day is what makes the server draw it again.
        Value* errands = player->find("ErrandsBag");
        if (!errands || !errands->isObject()) {
            errands = &(*player)["ErrandsBag"];
            errands->type = Value::Type::Object;
            errands->object.clear();
            changed = true;
        }
        Value* day = errands->find("Day");
        if (!day || !day->isString() || !day->str.empty()) {
            (*errands)["Day"].setString("");
            changed = true;
        }
        if (!errands->find("Slots")) {
            Value& slots = (*errands)["Slots"];
            slots.type = Value::Type::Array;
            for (int i = 0; i < 3; ++i) slots.array.push_back(Value{});
            changed = true;
        }

        // 3. The event: a rotation that is running now and joined, so the events screen is
        //    not "nothing running" until the next request moves it on.
        Value* trials = player->find("TrialsBag");
        if (!trials || !trials->isObject()) {
            trials = &(*player)["TrialsBag"];
            trials->type = Value::Type::Object;
            trials->object.clear();
            changed = true;
        }
        const long long now = static_cast<long long>(time(nullptr));
        const long long week = 7 * 24 * 60 * 60;
        Value* opt = trials->find("OptedIn");
        if (!opt || !opt->isNumber() || opt->integer != 1) {
            (*trials)["OptedIn"].setInt(1);
            changed = true;
        }
        Value* end = trials->find("End");
        if (!end || !end->isNumber() || end->integer <= now) {
            (*trials)["Start"].setInt(now);
            (*trials)["End"].setInt(now + week);
            (*trials)["Progress"].setInt(0);
            Value& paid = (*trials)["Rewarded"];
            paid.type = Value::Type::Array;
            paid.array.clear();
            changed = true;
        }

        if (changed) {
            if (WriteFileText(path, tw::json::dump(root, 1))) ++edited;
            else last = "UnlockAll failed: could not write " + std::string(rel);
        }
        last = rel;
    }

    if (!seen)
        return "Unlock: no profile yet - start the game once, then press this again";

    // The server only re-reads the profile when its own files change, so touch the one it
    // watches. Without it the press takes effect at the next restart, not now.
    Touch(dir + "LocalServer/handlers.py");

    if (!edited && unlocked)
        return "UnlockAll: already unlocked (" + std::to_string(unlocked) + " profile" +
               (unlocked == 1 ? "" : "s") + ")";

    TW_Log("UnlockAll: %d profile(s) unlocked, %d rewritten", unlocked, edited);
    return "Unlocked: press the shop, jobs or events screen - the server fills the profile" +
           std::string(edited ? "" : " (nothing to write)");
}
