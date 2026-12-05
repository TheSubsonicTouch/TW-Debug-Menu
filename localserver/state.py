"""Persistent player/world state for the local Triad Wars server.

Field names and encodings follow what the client deserialises (see NOTES.md):
  * 32-bit integers, floats and bools are plain JSON values;
  * every 64-bit value (ids, UIDs, object handles, money) is a decimal *string*,
    because the client's JSON library would otherwise round it through a double;
  * symbols (e.g. LocationName) are strings that the client hashes itself.
"""
import copy
import json
import math
import os
import random
import threading
import time

import session

HERE = os.path.dirname(os.path.abspath(__file__))
STATE_PATH = os.path.join(HERE, "state.json")

with open(os.path.join(HERE, "data", "gamedb_min.json"), encoding="utf-8") as f:
    DB = json.load(f)

# ---- game database lookups ---------------------------------------------------
RACKET_TYPES = {r["$uid"]: r for r in DB["UFG::RacketType"]}
_BY_CAPTION = {}
for _r in DB["UFG::RacketType"]:
    _BY_CAPTION.setdefault(_r["mCaption"], []).append(_r)

SAFEHOUSE_UID = _BY_CAPTION["RACKET_SAFEHOUSE"][0]["$uid"]
WAREHOUSE_UID = _BY_CAPTION["RACKET_WAREHOUSE"][0]["$uid"]
TEMPLE_UID = _BY_CAPTION["RACKET_TEMPLE"][0]["$uid"]
EMPTY_UID = {r["mSize"]: r["$uid"] for r in _BY_CAPTION["Empty"]}   # SMALL / MEDIUM / LARGE

TURF_TEMPLATES = DB["UFG::TurfTemplate"]
TRIADS = DB["UFG::SelectableTriad"]
COMMODITIES = DB["UFG::CommodityType"]
COMMODITIES_BY_UID = {c["$uid"]: c for c in COMMODITIES}
# The two commodities that are money rather than goods (mVirtualCommodity): a racket's
# production of one is credited straight to the bag instead of sitting in the warehouse.
DIRTY_MONEY_UID = "3223739389318635268"     # COMMODITY_DIRTY_MONEY
CLEAN_MONEY_UID = "8315919229355564626"     # COMMODITY_CLEAN_MONEY
XP_LEVELS = DB["UFG::XPDefinitions"][0]["mAuthoredXPLevels"]    # XP needed to reach each level
METAGAME = DB["UFG::MetagameInfoWrapper"][0]                    # build/upgrade costs and times
INFORMANT_TYPES = {i["$uid"]: i for i in DB["UFG::InformantType"]}  # contacts and their favours

# Upgrade favours: favour definition UID -> {"upgrade": enforcer upgrade UID, "name", "ftpe"}.
with open(os.path.join(HERE, "data", "favour_upgrades.json"), encoding="utf-8") as f:
    FAVOUR_UPGRADES = json.load(f)
FTPE_RAID_FAVOURS = sorted(uid for uid, v in FAVOUR_UPGRADES.items() if v["ftpe"])

# Jobs ("errands") and Challenges ("community trials"), built by tools/errands.py and
# tools/challenges.py from the game's own object database. Both are optional: a server
# copied without them answers both screens with an empty but valid result, as before.
def _load_data(name, default):
    path = os.path.join(HERE, "data", name)
    try:
        with open(path, encoding="utf-8") as f:
            return json.load(f)
    except (OSError, ValueError):
        return default


ERRAND_DB = _load_data("errands.json", {})
ERRANDS = ERRAND_DB.get("errands") or []
ERRANDS_BY_UID = {e["uid"]: e for e in ERRANDS}
ERRAND_REWARDS = ERRAND_DB.get("rewards") or {}

CHALLENGE_DB = _load_data("challenges.json", {})
CHALLENGES = CHALLENGE_DB.get("challenges") or []
CHALLENGE_TUNERS = CHALLENGE_DB.get("tuners") or {}
CHALLENGE_ROTATION_SECONDS = int(CHALLENGE_DB.get("rotationDays", 7)) * 86400

# Store catalogues: store UID -> {"name", "type", "items": [store item UIDs]}. Built by
# tools/store_items.py; stores that are not listed have nothing for sale.
with open(os.path.join(HERE, "data", "store_items.json"), encoding="utf-8") as f:
    STORE_ITEMS = json.load(f)

# Everything a weapon can be: one UFG::StoreWeapon per model the game ships (the object
# database lists each model once per level, 6,395 objects for 130 guns). Built by
# tools/weapons.py. No store sells weapons - the client's rank table hands them out as
# loot - so only the unlock puts them in a profile.
WEAPONS = _load_data("weapons.json", {})
# Every UFG::EnforcerUpgrade (145): 137 are reachable through a favour card, two are real
# upgrades with no card anywhere, six are unnamed leftovers. Built by tools/upgrades.py.
UPGRADES = _load_data("enforcer_upgrades.json", {})

# The open world has seven turf sites. The client maps each site's symbol to a
# slot 1..7 and looks the owner up as opponents[slot - 1].
TURF_LOCATIONS = ["Turf-Turf%05d" % n for n in range(1, 8)]

# mRequestedBags bit for each data bag in a serialized-player-data response.
BAG_PLAYER = 0x0001
BAG_CUSTOMIZATION = 0x0002
BAG_INFORMANTS = 0x0004
BAG_FAVOURS = 0x0008
BAG_ACTIVE_FAVOURS = 0x0010
BAG_CURRENCY = 0x0040
BAG_TURF = 0x0080
BAG_INVENTORY = 0x0100
BAG_SHIELD = 0x0200
BAG_TRIALS = 0x0400
BAG_EXPORT_REWARDS = 0x0800
BAG_ENFORCER_UPGRADES = 0x1000

AI_NAMES = ["Big Smile Lee", "Uncle Po", "Sonny Wo", "Broken Nose Jiang",
            "Two Chin Tsao", "Pockmark Cheuk", "Dogeyes Lin"]

# A rival's turf answers a raid and then needs time to recover: UIScreenWorldMap asks for
# "FREE_REFRESH_RIVALS" and the client itself says "Unable to provide new rivals when all
# turfs are on cooldown", so mRemainingSeconds is the countdown until that site can be hit
# again. A fresh profile has every rival available; a successful raid puts that one site on
# this cooldown. Ten minutes keeps the seven-site roster in play in one sitting.
RIVAL_RAID_COOLDOWN = 10 * 60

# What one racket standing on a rival's turf is worth to whoever walks out with it. The
# base raid payout is fixed, so this is what makes a built-up site worth more than a bare
# one - and it is why the unlock's built-out rivals are worth raiding.
RAID_SAFE_DIRTY = 250


def racket_instance(type_uid, level=1, block=0, slot=0, state=0, staff=0):
    r = {
        "RacketTypeUID": str(type_uid),
        "RacketLevel": level,
        "Staff": staff,
        "BlockIndex": block,
        "RacketState": state,
        "SlotIndex": slot,
        "CurrentProduction": 0,
        "Stats": {
            "MaxStaff": 0,
            "OutputMultiplier": 1.0,
            "ProductionTimeDivision": 1.0,
            "UpgradeDiscountMultiplier": 1.0,
            "ProductionInputDiscountDivision": 1.0,
            "NoStaffSpawn": 0,
        },
    }
    for n in range(1, 11):
        r["Production%d" % n] = 0
    return r


SAFEHOUSE_BLOCK = -1      # BlockIndex of the safehouse / warehouse / temple (off the grid)


def new_turf(location, template_index=0, level=1):
    tpl = TURF_TEMPLATES[template_index % len(TURF_TEMPLATES)]
    return {
        "Turf": {
            "LocationName": location,
            # The safehouse, warehouse and temple are not on the block grid: the client
            # positions (and mouse-picks) them from the turf origin only when BlockIndex is
            # -1. Any grid index puts their pick boxes over that grid lot instead, so the
            # safehouse cannot be selected in the turf manager.
            "Safehouse": racket_instance(SAFEHOUSE_UID, level, SAFEHOUSE_BLOCK),
            "Warehouse": racket_instance(WAREHOUSE_UID, level, SAFEHOUSE_BLOCK),
            "Temple": racket_instance(TEMPLE_UID, level, SAFEHOUSE_BLOCK),
            "TurfTemplateUID": tpl["$uid"],
            "RacketsBuilt": "0",
        },
        # Only built rackets are listed. The client draws empty lots itself from the
        # template, and counts every entry here against the turf's build points
        # (safehouse level minus len(Rackets)), so placeholders leave none to spend.
        "Rackets": [],
        "Commodities": [],
    }


# ---- Rival turfs -------------------------------------------------------------------
# Every turf template has the same five buildable lots - three SMALL, one MEDIUM, one
# LARGE (`UFG::TurfTemplate.mTurfBlocks`) - so five rackets is a full turf. The rivals
# start with none, which left all seven sites on the world map looking abandoned while
# the player's own turf filled up. UnlockBag.All builds them out of the game's own racket
# types, one per lot, matched by size: empty-lot types are skipped, and so is any type
# asking for a higher safehouse than that rival is given.
#
# The picks are seeded per rival, so a given site always comes back built the same way -
# filling is idempotent and needs no bookkeeping in the profile.
RIVAL_TURF_LOTS = ("SMALL", "SMALL", "SMALL", "MEDIUM", "LARGE")


def _racket_types_by_size():
    by_size = {}
    for uid in sorted(RACKET_TYPES):
        rtype = RACKET_TYPES[uid]
        if rtype.get("mIsEmptyType"):
            continue
        if rtype.get("mSize") in RIVAL_TURF_LOTS:
            by_size.setdefault(rtype["mSize"], []).append(uid)
    return by_size


RACKET_TYPES_BY_SIZE = _racket_types_by_size()


def rival_safehouse_level(index):
    """The safehouse level a rival's turf is built out to: 6..9, cycling by site."""
    return 6 + index % 4


def fill_rival_turf(player, index=0):
    """Build out one rival's turf from the game's racket types.

    Idempotent: returns the number of rackets added, 0 once the turf is full. The rival's
    safehouse is raised first, because the client counts a turf's spare build points as
    safehouse level minus the rackets already standing on it - a five-racket site under a
    level-1 safehouse reads as massively over budget.
    """
    turf = player.get("TurfBag") or {}
    building = turf.get("Turf") or {}
    if not building or len(turf.get("Rackets") or []) >= len(RIVAL_TURF_LOTS):
        return 0
    level = rival_safehouse_level(index)
    rng = random.Random(0x7AD0 + index)          # stable: a site always looks the same
    built = []
    for block, size in enumerate(RIVAL_TURF_LOTS):
        choices = [uid for uid in RACKET_TYPES_BY_SIZE.get(size, [])
                   if int(RACKET_TYPES[uid].get("mSafehouseMinLevel") or 0) <= level]
        if not choices:
            continue
        uid = choices[rng.randrange(len(choices))]
        built.append(racket_instance(uid, 1 + (index + block) % 3, block))
    if not built:
        return 0
    turf["Rackets"] = built
    building["RacketsBuilt"] = str(len(built))
    for key in ("Safehouse", "Warehouse", "Temple"):
        if key in building:
            building[key]["RacketLevel"] = level
    return len(built)


def rival_racket_count(player):
    return len((player.get("TurfBag") or {}).get("Rackets") or [])


def new_customization_bag():
    """What the player is wearing (UFG::EnforcerCustomization). Zero means "as created".

    ScalingPresetCortexUID picks a body preset, ClothingOutfitCortexUID the outfit, and
    ClothingStoreItemUIDs the individual UFG::StoreClothing pieces drawn on top. The
    wardrobe screen rewrites all three through enforcer/customization; the model the
    game draws is these pieces, so they are the player model as far as the client cares.
    """
    return {
        "ScalingPresetCortexUID": "0",
        "ClothingOutfitCortexUID": "0",
        "ClothingStoreItemUIDs": [],
    }


def new_player(player_id, name, triad_index, location, template_index=0, account_id=None):
    return {
        "PlayerDataBag": {
            "PlayerDataID": str(player_id),
            "Name": name,
            "Face": "0",
            "LaunderedMoney": 0,
            "LaundrySecondsRemaining": 0,
            "EnforcerXP": 0,
            "Triad": TRIADS[triad_index % len(TRIADS)]["$uid"],
            "AccountID": str(account_id if account_id is not None else player_id),
            "LastUsedVehicle": "0",
            "GameplayState": "",
            "AvatarUrl": "",
            "PreferMatchmakingWithFriends": False,
            "IsFavourListInitialized": True,
        },
        "CurrencyBag": {"CleanMoney": "25000", "DirtyMoney": "5000", "Gold": "0"},
        "TurfBag": new_turf(location, template_index),
        "FavoursBag": [],
        "EnforcerUpgradesBag": [],
        "InventoryBag": [],
        "CustomizationBag": new_customization_bag(),
        # Job board and challenge progress; not client data bags, so they are not
        # serialised into mDataBags (see State.bags).
        "ErrandsBag": new_errand_bag(),
        "TrialsBag": new_trial_bag(),
    }


def favour_instance(favour_id, definition_uid, is_new=1):
    """A favour the player owns (UFG::FavourInstanceData)."""
    return {
        "FavourID": str(favour_id),
        "SecondsElapsed": 0,
        "TotalSeconds": 0,
        "FavourDefinitionUID": str(definition_uid),
        "IsNew": is_new,
    }


def next_favour_id(player):
    """A favour instance id that does not collide with the ones already owned."""
    used = [int(f.get("FavourID", 0)) for f in player.get("FavoursBag", [])]
    return max([5000 + len(player.get("EnforcerUpgradesBag", []))] + used) + 1


def grant_starting_favours(player):
    """Give the two upgrade favours the first-raid results screen awards.

    The client shows these as raid rewards without asking the server for them, then
    its upgrade tutorial expects them to be owned.
    """
    owned = {f["FavourDefinitionUID"] for f in player["FavoursBag"]}
    equipped = {u["Item1"] for u in player["EnforcerUpgradesBag"]}
    next_id = 5001 + len(player["FavoursBag"]) + len(player["EnforcerUpgradesBag"])
    for uid in FTPE_RAID_FAVOURS:
        if uid in owned or FAVOUR_UPGRADES[uid]["upgrade"] in equipped:
            continue
        player["FavoursBag"].append(favour_instance(next_id, uid))
        next_id += 1


# Items the first-time-experience contacts hand over. The client never asks the server
# for them: after speaking to a contact it just re-reads the InventoryBag and expects the
# item to be there (FTPE_01 "Ridge Sport" car, FTPE_02 "Cleaver").
FTPE_STORE_ITEMS = ["5666866140888112945", "4038481858749259483"]


def inventory_item(item_id, store_item_uid, account_id):
    """An owned store item (UFG::InventoryItemInstanceData)."""
    return {
        "SecondsElapsed": 0,
        "TotalSeconds": 0,
        "StoreItemID": str(store_item_uid),
        "InventoryItemID": str(item_id),
        "AccountID": str(account_id),
    }


def grant_starting_inventory(player):
    bag = player.setdefault("InventoryBag", [])
    owned = {i.get("StoreItemID") for i in bag}
    next_id = max([7000] + [int(i.get("InventoryItemID", 0)) for i in bag]) + 1
    account = player["PlayerDataBag"].get("AccountID", "1")
    for uid in FTPE_STORE_ITEMS:
        if uid not in owned:
            bag.append(inventory_item(next_id, uid, account))
            next_id += 1


# ---- "Jobs" (errands) ----------------------------------------------------------
# The client's Jobs screen is driven by game/errands: three daily slots, each holding
# one UFG::ErrandTypeMetadata (data/errands.json, built by tools/errands.py). The
# client checks the objective itself - errand completion conditions are its own stat
# counters - and tells the server with errands/end/<slot>; the reward is paid on
# errands/claimreward/<slot>. The server owns only the board: which errands are on
# offer, their state, and the payout.
ERRAND_SLOT_COUNT = 3
ERRAND_ACTIVE = 0       # on the board, objective not met yet
ERRAND_COMPLETED = 1    # objective met, reward waiting to be collected
ERRAND_COLLECTED = 2    # reward paid
# True: a collected slot refills with the next available job the next time the board is
# read (the hub's "Next Job"), so the Jobs screen keeps working through the chain.
# False: the three slots are fixed for the day and only the UTC rollover replaces them.
ERRAND_REFILL_COLLECTED = True

# The safehouse has ten levels (mSafehouseUpgradeCosts), but four errands ask for a
# "safehouse 15" that never existed in the shipped game - they are unreachable as written,
# so the requirement is read as "the top level". They are ordinary raid/combat jobs.
ERRAND_SAFEHOUSE_CAP = len(METAGAME.get("mSafehouseUpgradeCosts") or []) or 10
# A finished repeatable job comes back after the game's own cooldown
# (UFG::MetagameInfoWrapper.mRepeatableErrandCooldownHours, 96 hours).
ERRAND_REPEATABLE_COOLDOWN = int(METAGAME.get("mRepeatableErrandCooldownHours") or 0) * 3600

# Stats the client counts and the server cannot. "Complete an Export" and "Complete 3
# Exports" read the client's own ExportsCompleted counter, which only moves when an export
# mission is handed in - so until one has been, there is nothing on the board that could
# ever be ticked (see export_chain_live). They are never treated as a prerequisite, either
# way: 49 other jobs list "Complete 3 Exports" as one, and waiting for a counter the server
# cannot see would hide most of the ladder. Everything else the client counts itself
# (kills, raids, rackets, crimes scenes, operations, purchases).
ERRAND_UNSUPPORTED_STATS = {"ExportsCompleted"}
ERRAND_UNSUPPORTED = {e["uid"] for e in ERRANDS
                      if any((c or {}).get("stat") in ERRAND_UNSUPPORTED_STATS
                             for c in e.get("conditions") or [])}
# Jobs whose objective is a thing the server does: taking goods off the market, exporting
# a shipment, laundering money. Those counters only move if the player presses the button
# the job names, so handing one out on a board that never gets pressed leaves a card that
# cannot be finished - the freeze the board had. They are offered while the faction they
# belong to is working (see export_chain_live) and skipped otherwise, rather than sitting
# on the board forever.
ERRAND_ECONOMY_STATS = {"CommodityBought", "CommoditySold", "ExportsCompleted",
                        "MoneyLaundered", "CleanMoneyEarned"}
ERRAND_ECONOMY = {e["uid"] for e in ERRANDS
                  if any((c or {}).get("stat") in ERRAND_ECONOMY_STATS
                         for c in e.get("conditions") or [])}
# Stats that belong to other players: a friend list, a friend's leaderboard position, a
# triad's rank. Offline there is no one to add, no friend to beat and no ranked triad, so
# these can never be ticked either - the same dead card the economy jobs were. The quests
# that read them are only offered on an unlocked profile, whose board is the "everything"
# one the menu promises.
ERRAND_ONLINE_STATS = {"SocialFriendsAdded", "TopOfFriendsLeaderboard",
                       "BeatFriendOnLeaderboard", "RaidCompletedFriendRival",
                       "RaidCompletedRevengeRival", "CurrentTriadRank"}
ERRAND_ONLINE = {e["uid"] for e in ERRANDS
                 if any((c or {}).get("stat") in ERRAND_ONLINE_STATS
                        for c in e.get("conditions") or [])}


def export_chain_live(player):
    """True once an export has actually been delivered on this profile.

    The two export jobs are the only ones whose objective the server cannot see, so they
    are held back until there is evidence that the client's ExportsCompleted counter runs
    on this installation - which is one delivered export (handlers.export_end records it in
    ExportBag.Completed). From then on they are offered like any other job.
    """
    bag = player.get("ExportBag") or {}
    try:
        return int(bag.get("Completed", 0) or 0) > 0
    except (TypeError, ValueError):
        return False

# 29 errands are switched off in the game data (mEnabled = false): the combat-tutorial
# variants ("Sweep Kicks", "Roundhouse Kicks", ...), the commodity collectors and a few
# others. Nothing about them is broken - the client still counts their objectives - they
# were simply never handed out in the beta. Once every enabled job has been done, the
# board falls back to them instead of going empty, which is how the ladder keeps going
# after the story runs out. Set to False to keep the board to the game's own 87.
ERRAND_BONUS_JOBS = True

RARITY_ORDER = ["Common", "Rare", "VeryRare", "Epic"]

# Reward type -> (what it pays, which ErrandRewards table it reads).
# The tables are indexed by XP level (level 1 = index 0). UFG::ErrandRewards has dirty
# money, face and GOLD tables and no clean-money ladder at all - the "clean money"
# reward types are the gold ones, and the tutorial errands pay the fixed gold amounts
# (the Jobs tutorial celebrates "GoldEarned").
ERRAND_REWARD_TABLES = {
    "REWARD_MONEY_LOW": ("DirtyMoney", "mRewardDirtyMoneyLow"),
    "REWARD_MONEY_MID": ("DirtyMoney", "mRewardDirtyMoneyMedium"),
    "REWARD_MONEY_HIGH": ("DirtyMoney", "mRewardDirtyMoneyHigh"),
    "REWARD_CLEAN_MONEY_LOW": ("Gold", "mRewardGoldLow"),
    "REWARD_CLEAN_MONEY_MID": ("Gold", "mRewardGoldMedium"),
    "REWARD_CLEAN_MONEY_HIGH": ("Gold", "mRewardGoldHigh"),
    "REWARD_FACE_LOW": ("Face", "mRewardFaceLow"),
    "REWARD_FACE_MID": ("Face", "mRewardFaceMedium"),
    "REWARD_FACE_HIGH": ("Face", "mRewardFaceHigh"),
    "REWARD_FAVOUR": ("Favour", None),
    "REWARD_CLEAN_MONEY_TUTORIAL1": ("Gold", "mRewardGoldTutorial1"),
    "REWARD_CLEAN_MONEY_TUTORIAL2": ("Gold", "mRewardGoldTutorial2"),
    "REWARD_CLEAN_MONEY_TUTORIAL3": ("Gold", "mRewardGoldTutorial3"),
}

# mRewardType in the claim reply: the job reward category the collected card shows
# (JOB_REWARD_GOLD, _CASH, _FACE, _FAVOUR - the order the client's strings appear in).
# Only the card art depends on it, so a wrong guess is cosmetic.
JOB_REWARD_GOLD = 0
JOB_REWARD_CASH = 1
JOB_REWARD_FACE = 2
JOB_REWARD_FAVOUR = 3
JOB_REWARD_TYPES = {"Gold": JOB_REWARD_GOLD, "DirtyMoney": JOB_REWARD_CASH,
                    "Face": JOB_REWARD_FACE, "Favour": JOB_REWARD_FAVOUR}


def utc_day(now=None):
    return time.strftime("%Y-%m-%d", time.gmtime(time.time() if now is None else now))


# ---- "unlock everything" ------------------------------------------------------
# UnlockBag.All is written by the menu's Unlock all content entry (freecam_unlock.cpp).
# It is not one of the client's data bags, so it never reaches the game; it only decides
# what this server offers. A profile without the flag behaves exactly as before:
#
#   * the whole job catalogue instead of the tutorial's first rung, the export-gated
#     jobs included (see ERRAND_UNSUPPORTED);
#   * every favour card at any level, the two FTPE-only ones included (favour_pool);
#   * the challenge stays live and joined across its rotations (current_challenge);
#   * rival turfs never go on the post-raid cooldown (opponent_remaining,
#     start_rival_cooldown) - see handlers.raid_end and State.opponents;
#   * the street keeps paying: the six-an-hour cap on street encounters is gone
#     (pay_world_encounter_reward), and four times as many crime scene markers are kept
#     (crime_scene_limit).
def unlocked(player):
    bag = player.get("UnlockBag")
    return isinstance(bag, dict) and bool(bag.get("All"))


# ---- the unlocked profile -------------------------------------------------------
# UnlockBag.All opens the game (see unlocked above); a profile carrying it is also *filled*,
# once. The menu press used to do the filling itself, from devdata/gamedb.json - a 15 MB
# analysis dump the server ships without - so on a fresh install it failed before it set
# the flag. The press now writes the flag and nothing else, and the server fills the
# profile from the catalogues it does ship (handlers._player runs apply_unlock on the way
# into every request, and State does it once on load). A profile without the flag is never
# touched, so deleting UnlockBag.All puts the game back to the story ladder with nothing
# else undone.
#
# What it fills:
#   * the currency the game was going to pay out over 50 levels (Gold, the errand and
#     challenge "clean money" ladder, plus the cash a full playthrough earns), so the
#     shops and the black market have something to spend;
#   * every enforcer upgrade (145, including the two with no favour card) and every
#     upgrade favour (137 cards), so the loadout screen has the whole tree;
#   * every weapon model, every vehicle, every wardrobe piece and every outfit piece -
#     i.e. everything the shops sell plus the guns, which no shop sells;
#   * the player's turf built out like a rival's and every building and racket at the
#     top level the game data gives them;
#   * the rivals: XP, levels and a built-out turf, so the world map is not seven empty
#     sites - and their timers cleared, so all seven can be raided at once;
#   * the board and the event: ErrandsBag starts empty (so the next read draws from the
#     whole catalogue) and the challenge is started and joined (see _fill_progress).

# The XP the game's own ladder needs to reach level 50 (UFG::XPDefinitions).
MAX_XP = int(XP_LEVELS[-1]) if XP_LEVELS else 0
# A warehouse, safehouse and temple at the top level cost about this much in the game's
# own tables (UFG::MetagameInfoWrapper); the cash is there so the profile can keep
# building and buying after the unlock rather than being reset to a tutorial balance.
UNLOCK_DIRTY = 5000000
UNLOCK_CLEAN = 500000
# Gold is what errand and challenge rewards pay (REWARD_CLEAN_MONEY_* -> mRewardGold*),
# and it is what the favour shop charges for packs. A profile that finishes every job
# once earns well under this; the unlock puts the end state on the profile instead of
# asking the player to grind it.
UNLOCK_GOLD = 1000000
UNLOCK_LEVEL = 10          # the top racket level the game data defines (mRacketUpgradeCosts)


def max_level(racket, cap=UNLOCK_LEVEL):
    """Put one racket at its top level, idle and finished (no private timer keys).

    The cap is what handlers.MAX_LEVEL upgrades a turf racket to; every RacketType the game
    defines carries eleven mLevels entries (index 0 unused), so ten is also the top level
    the type itself has data for.
    """
    if not isinstance(racket, dict):
        return
    racket["RacketLevel"] = max(int(racket.get("RacketLevel") or 1), cap)
    racket["RacketState"] = 0
    racket.pop("_ready_at", None)
    racket.pop("_total", None)


# The bags the unlock fills, for anything that wants to describe it (handlers._profile).
def unlock_bag_sizes():
    return {"upgrades": len(UPGRADES), "cards": len(FAVOUR_UPGRADES),
            "items": len(WEAPONS) + len(store_item_uids())}


def _fill_progress(player, now=None):
    """A board drawn from the whole catalogue, and an event that is running and joined.

    Both are things the old menu press did to the file itself (it emptied ErrandsBag.Day so
    the next read refilled the board, and started the challenge). Doing it here means the
    press only has to set the flag, which is all a build that no longer carries the
    server's data files can rely on.
    """
    now = time.time() if now is None else now
    player["ErrandsBag"] = new_errand_bag()      # Day "" -> the board fills on the next read
    bag = trials(player)
    bag.update({"Start": int(now), "End": int(now + CHALLENGE_ROTATION_SECONDS),
                "Progress": 0, "Rewarded": [], "OptedIn": TRIAL_OPT_IN, "Name": ""})
    if CHALLENGES:
        bag["Index"] = int(bag.get("Index") or 0) % len(CHALLENGES)


def _fill_turf(player, index=0):
    """Build a turf out (five rackets, one per lot) and put every building at its top level.

    The same five lots and the same seeded picks a rival's turf gets (fill_rival_turf), so
    the player's own block looks like the ones they are raiding.
    """
    fill_rival_turf(player, index)
    bag = player.get("TurfBag") or {}
    turf = bag.get("Turf") or {}
    for key in ("Safehouse", "Warehouse", "Temple"):
        max_level(turf.get(key))
    for racket in bag.get("Rackets") or []:
        max_level(racket)


def _fill_warehouse(player):
    """Stock the warehouse: one export load of every good this turf's rackets make.

    An unlocked profile should be able to walk into the export screen and the black market
    and find something there, instead of waiting out production ticks first. The amount is
    the game's own mExportAmounts for the enforcer's level - what one export mission of that
    commodity takes - and it respects mMaxStorage.
    """
    level = xp_level(player)
    for racket in (player.get("TurfBag") or {}).get("Rackets") or []:
        uid = _racket_output(racket)
        if not uid or uid not in WAREHOUSE_STORAGE:
            continue
        need = int(_metadata_at(export_amounts(uid), level)) or 1
        give_commodity(player, uid, need)
    # Three missions already on the board (UFG::ExportMissionInvoker tops it up to three),
    # so opening the export screen on an unlocked profile shows work waiting rather than an
    # empty list. Each one reserves its own load from the goods just stocked.
    bag = export_bag(player)
    bag["Missions"] = []
    for _ in range(EXPORT_MISSIONS_AT_ONCE):
        start_export_mission(player, "unlock-%d" % len(bag["Missions"]))
    bag["Attempted"] = 0              # the seeded missions are not runs the player made


def _fill_bags(player):
    """Every favour, every upgrade, every weapon and every piece of clothing."""
    player["EnforcerUpgradesBag"] = [{"Item1": uid, "Item2": None} for uid in sorted(UPGRADES)]
    player["FavoursBag"] = [favour_instance(6000 + n, uid)
                            for n, uid in enumerate(sorted(FAVOUR_UPGRADES))]

    owned = {i.get("StoreItemID") for i in player.get("InventoryBag") or []}
    bag = player.setdefault("InventoryBag", [])
    next_id = max([7000] + [int(i.get("InventoryItemID") or 0) for i in bag]) + 1
    account = player["PlayerDataBag"].get("AccountID", "1")
    wanted = list(WEAPONS) + sorted(store_item_uids())
    for uid in wanted:
        if uid in owned:
            continue
        bag.append(inventory_item(next_id, uid, account))
        owned.add(uid)
        next_id += 1

    # The wardrobe shows what the CustomizationBag lists; the vehicles, outfits and packs
    # above are what the world and the shops read from the inventory.
    custom = player.setdefault("CustomizationBag", new_customization_bag())
    worn = set(custom.get("ClothingStoreItemUIDs") or [])
    for catalogue in STORE_ITEMS.values():
        if catalogue.get("type") == "UFG::StoreClothing":
            worn.update(catalogue["items"])
        for pieces in (catalogue.get("pieces") or {}).values():
            worn.update(pieces)
    custom["ClothingStoreItemUIDs"] = sorted(worn)


def _fill_currency(player):
    player["CurrencyBag"] = dict(player.get("CurrencyBag") or {},
                                 DirtyMoney=str(UNLOCK_DIRTY),
                                 CleanMoney=str(UNLOCK_CLEAN),
                                 Gold=str(UNLOCK_GOLD))
    pdb = player["PlayerDataBag"]
    pdb["EnforcerXP"] = MAX_XP
    # Whatever was being built when the profile was last saved is finished, so nothing
    # the unlock granted is stuck behind a timer.
    pdb["LaunderedMoney"] = 0
    pdb["LaundrySecondsRemaining"] = 0


# The fill leaves a marker inside the flag itself ({"All": true, "Filled": true}).
# Nothing reads it back except this module, and the client never sees the bag, so a
# profile the menu unlocked is filled once - not on every reply, which would also undo
# whatever the player spent the money on. Delete UnlockBag (or its All), as the README
# says, and the marker goes with it.
def filled(player):
    # Strictly True: JSON booleans are Python ints, and the flag's own "All" is True, so
    # a truthiness test here would read every unlocked profile as already filled.
    bag = player.get("UnlockBag")
    return isinstance(bag, dict) and bag.get("Filled") is True


def ensure_playable(player, index=0):
    """Make an unlocked profile whole; does nothing without the flag, and once with it."""
    if not unlocked(player) or filled(player):
        return False
    _fill_currency(player)
    _fill_bags(player)
    _fill_turf(player, index)
    _fill_warehouse(player)
    _fill_progress(player)
    player["UnlockBag"]["Filled"] = True
    return True


def ensure_rival_playable(opponent, index=0, everything=None):
    """Same for one rival: an unlocked world map is worth raiding, not seven empty sites.

    A rival has no flag of its own, so what it holds is derived from the player's: bare
    while the profile is locked, built out while it is unlocked, and idempotent both ways
    (building twice adds nothing, clearing twice removes nothing). "Built out" is tested by
    what is on the turf, not by a marker, because a raid takes rackets off a rival: the
    turf has to come back built for the next profile that reads it, whichever profile did
    the looting.
    """
    data = opponent.get("data") if isinstance(opponent, dict) else None
    if not isinstance(data, dict):
        return False
    if not everything:
        return clear_rival(opponent)
    if rival_built(opponent):
        return False
    pdb = data.get("PlayerDataBag") or {}
    pdb["EnforcerXP"] = MAX_XP
    data["CurrencyBag"] = dict(data.get("CurrencyBag") or {},
                               DirtyMoney=str(UNLOCK_DIRTY),
                               CleanMoney=str(UNLOCK_CLEAN),
                               Gold=str(UNLOCK_GOLD))
    _fill_turf(data, index)
    for key in ("FavoursBag", "EnforcerUpgradesBag", "InventoryBag"):
        data.setdefault(key, [])
    data.setdefault("CustomizationBag", new_customization_bag())
    data["UnlockBag"] = {"All": True}
    opponent["cooldown_until"] = 0
    return True


def rival_built(opponent):
    """Is this rival's turf already built out to its five lots at the unlock's levels?"""
    data = opponent.get("data") if isinstance(opponent, dict) else None
    if not isinstance(data, dict):
        return False
    turf = data.get("TurfBag") or {}
    if len(turf.get("Rackets") or []) < len(RIVAL_TURF_LOTS):
        return False
    building = turf.get("Turf") or {}
    safehouse = building.get("Safehouse") or {}
    if int(safehouse.get("RacketLevel") or 1) <= 1:
        return False
    return all(int(r.get("RacketLevel") or 0) >= 1 for r in turf.get("Rackets") or [])


def clear_rival(opponent, index=0):
    """Put one rival back to the bare state a locked profile sees (idempotent)."""
    data = opponent.get("data") if isinstance(opponent, dict) else None
    if not isinstance(data, dict):
        return False
    turf = data.get("TurfBag") or {}
    if not (turf.get("Rackets") or []) and int(
            ((turf.get("Turf") or {}).get("Safehouse") or {}).get("RacketLevel") or 1) <= 1:
        return False                         # already bare: nothing to undo
    pdb = data["PlayerDataBag"]
    pdb["EnforcerXP"] = 0
    turf["Rackets"] = []
    building = turf.get("Turf") or {}
    building["RacketsBuilt"] = "0"
    for key in ("Safehouse", "Warehouse", "Temple"):
        racket = building.get(key)
        if isinstance(racket, dict):
            racket["RacketLevel"] = 1
            racket["RacketState"] = 0
            racket.pop("_ready_at", None)
            racket.pop("_total", None)
    for key in ("FavoursBag", "EnforcerUpgradesBag", "InventoryBag"):
        data[key] = []
    grant_starting_favours(data)
    grant_starting_inventory(data)
    data["CustomizationBag"] = new_customization_bag()
    data["CurrencyBag"] = {"CleanMoney": "25000", "DirtyMoney": "5000", "Gold": "0"}
    data.pop("UnlockBag", None)
    if isinstance(opponent, dict):
        opponent["cooldown_until"] = 0
    return True


def store_item_uids():
    """Every store item any catalogue sells (the ones a purchase puts in the inventory)."""
    out = set()
    for catalogue in STORE_ITEMS.values():
        if catalogue.get("type") in ("UFG::VendorItem", "UFG::StoreCleanMoneyBundle"):
            continue    # a consumable and a gold pack are not possessions
        out.update(catalogue["items"])
        for pieces in (catalogue.get("pieces") or {}).values():
            out.update(pieces)
    return out



def seconds_to_refresh(now=None):
    """Seconds until the job board rolls over (next UTC midnight)."""
    t = time.gmtime(time.time() if now is None else now)
    return max(1, 86400 - (t.tm_hour * 3600 + t.tm_min * 60 + t.tm_sec))


def xp_level(player):
    """The player's XP level, the same way profile/playerdata reports it."""
    xp = int(player["PlayerDataBag"].get("EnforcerXP", 0))
    return max(1, sum(1 for need in XP_LEVELS if xp >= need))


def safehouse_level(player):
    return int(player["TurfBag"]["Turf"]["Safehouse"].get("RacketLevel", 1))


def new_errand_bag():
    return {"Day": "", "Slots": [None] * ERRAND_SLOT_COUNT, "Completed": {}, "Changes": 0}


def errands(player):
    bag = player.setdefault("ErrandsBag", new_errand_bag())
    for key, value in new_errand_bag().items():
        bag.setdefault(key, value)
    return bag


def errand_slot(bag, index):
    """The slot with this mSlotIndex (slots are stored in index order)."""
    if index is None:
        return None
    for slot in bag["Slots"]:
        if slot and int(slot.get("SlotIndex", -1)) == int(index):
            return slot
    return None


def errand_uid(slot):
    return slot.get("ErrandUID") if slot else None


def errand_definition(slot):
    uid = errand_uid(slot)
    return ERRANDS_BY_UID.get(uid) if uid else None


def favour_pool(errand, level=1, everything=False):
    """Upgrade favours that satisfy an errand's rarity/tag reward rule.

    Only the 137 upgrade favours are used: they are the ones the client can equip, so
    a job reward always turns into something the player can spend.

    `everything` is the unlocked profile (see unlocked). The XP level and the two
    FTPE-only cards stop filtering there, so a job can pay any of the 137 whatever the
    player's level is - the level gate is what hides 129 of them from a fresh profile.
    """
    rule = errand.get("favour") or {}
    try:
        low = RARITY_ORDER.index(rule.get("min") or "Common")
        high = RARITY_ORDER.index(rule.get("max") or "Epic")
    except ValueError:
        low, high = 0, len(RARITY_ORDER) - 1
    tags = set(rule.get("tags") or [])
    pool = []
    for uid, info in FAVOUR_UPGRADES.items():
        if info.get("ftpe") and not everything:
            continue
        rarity = info.get("rarity")
        if rarity not in RARITY_ORDER or not low <= RARITY_ORDER.index(rarity) <= high:
            continue
        if not everything and int(info.get("xpLevel", 0)) > level:
            continue
        if tags and not tags.intersection(info.get("tags") or []):
            continue
        pool.append(uid)
    if not pool:
        pool = [uid for uid, info in FAVOUR_UPGRADES.items()
                if everything or not info.get("ftpe")]
    return pool


def informant_favour_pool(informant, level=1, everything=False):
    """The upgrade favours one contact (UFG::InformantType) can hand over.

    The game's own rule, from the 32 informant records: seven name the card they give in
    `mFirstFavourType` (the two tutorial contacts, "Cleaver" and "Ridge Sport", and the
    racket contacts), and the other 25 carry `mTypes` - a rarity band and a
    `UFG::FavourTypeTag` per kind of contact. Their `mPrice` is 0 on every one of them:
    contacts are not shops.

    The rarity band decides how good the card is (Common+Rare for a racket contact,
    Common..VeryRare for a world one, three of them go up to Epic). The tag does not: the
    tags the contacts name (`Racket Boss`, `Contact`, `Vendor`, ...) are kinds of
    *contact*, and no upgrade favour carries one, so requiring the tag leaves every
    rule-only contact with nothing to hand over. It is a preference instead - a card that
    carries it wins, otherwise the band decides.
    """
    first = informant.get("mFirstFavourType") or {}
    definition = first.get("$handle") if isinstance(first, dict) else None
    if definition:
        return [definition]
    everything = everything or False

    def usable(uid, info):
        if info.get("ftpe") and not everything:
            return False
        # The card a contact carries is the best one its band holds at the player's own
        # level, which is what the level gate on every favour exists for.
        return everything or int(info.get("xpLevel") or 0) <= level

    tagged, banded = [], []
    for rule in informant.get("mTypes") or []:
        if not isinstance(rule, dict):
            continue
        tag = (rule.get("favourTag") or {}).get("$handle")
        for uid, info in FAVOUR_UPGRADES.items():
            if not usable(uid, info):
                continue
            try:
                if not (RARITY_ORDER.index(rule.get("minRarity") or "Common")
                        <= RARITY_ORDER.index(info.get("rarity"))
                        <= RARITY_ORDER.index(rule.get("maxRarity") or "Epic")):
                    continue
            except ValueError:
                continue
            (tagged if tag and tag in (info.get("tags") or []) else banded).append(uid)
    pool = sorted(set(tagged)) or sorted(set(banded))
    if not pool:
        # Nothing in the data matches; a card is better than an empty contact.
        pool = sorted(uid for uid, info in FAVOUR_UPGRADES.items() if usable(uid, info))
    return pool


def _errand_record(bag, uid):
    """(times done, when it was last paid) for one errand - both formats the bag used."""
    record = bag["Completed"].get(uid)
    if record is None:
        return 0, 0
    if isinstance(record, dict):
        return int(record.get("Times") or 0), int(record.get("Last") or 0)
    return int(record or 0), 0          # an early profile kept just a count


def errand_requirement(errand, field):
    """The level/safehouse an errand asks for, with the impossible 15 read as the top."""
    value = int(errand.get(field) or 0)
    if field == "safehouseLevel":
        return min(value, ERRAND_SAFEHOUSE_CAP)
    return value


def errand_available(bag, errand, level, safehouse, now=None, bonus=False, ignore_gates=False,
                     everything=False, export_jobs=False):
    """Can this errand be put on the board?

    `bonus` allows the errands the game data switches off (see ERRAND_BONUS_JOBS); those
    also ignore their mErrandLinks, which point at other switched-off jobs. `ignore_gates`
    drops the level/safehouse requirement - the client checks the objective itself, so a
    job whose gate is out of reach is still playable; the board only falls back to that
    when nothing else is left (see errand_pool). `everything` is the unlocked profile
    (see unlocked): every job, no gate, no chain and no cooldown. `export_jobs` lets the two
    export-chain jobs through once one has been delivered (see export_chain_live).
    """
    enabled = bool(errand.get("enabled"))
    if errand["uid"] in ERRAND_UNSUPPORTED and not (everything or export_jobs):
        return False
    if errand["uid"] in ERRAND_ECONOMY and not (everything or export_jobs):
        # Nothing has been bought, sold, exported or laundered on this profile yet, so the
        # counter this job wants has never moved. See ERRAND_ECONOMY_STATS.
        return False
    if errand["uid"] in ERRAND_ONLINE and not everything:
        return False                    # see ERRAND_ONLINE_STATS: nobody to do it with
    if not enabled and not (bonus and ERRAND_BONUS_JOBS) and not everything:
        return False
    if not ignore_gates and not everything:
        if errand_requirement(errand, "xpLevel") > level:
            return False
        if errand_requirement(errand, "safehouseLevel") > safehouse:
            return False
    # mErrandLinks are the errands that must have been completed first ("Raid 2 Rivals"
    # links to "Raid A Rival"). With one link only the tutorial's first job is on offer.
    if enabled and not everything and any(link not in bag["Completed"]
                                          and link not in ERRAND_UNSUPPORTED
                                          for link in errand.get("links") or []):
        return False
    times, last = _errand_record(bag, errand["uid"])
    if not times:
        return True
    if not errand.get("repeatable"):
        return False
    now = time.time() if now is None else now
    # A repeatable job comes back after the game's own 96-hour cooldown - except on an
    # unlocked profile, where the whole catalogue is always on offer.
    if ERRAND_REPEATABLE_COOLDOWN and now - last < ERRAND_REPEATABLE_COOLDOWN and not everything:
        return False
    return True


def errand_pool(player, bag, exclude=(), now=None, bonus=True):
    """The errands the board can offer right now.

    The game's own (enabled) jobs come first. If none of them is available - the story
    ladder is finished, or every open job is on cooldown - the switched-off bonus jobs
    fill in, so the Jobs screen never runs dry.

    An unlocked profile (see unlocked) skips all of that: the whole catalogue, the
    switched-off jobs and the export-gated ones included, with no level, chain or cooldown
    requirement, so the board rotates through every job the game has.
    """
    level, safehouse = xp_level(player), safehouse_level(player)
    if unlocked(player):
        pool = [e for e in ERRANDS if e["uid"] not in exclude
                and errand_available(bag, e, level, safehouse, now, everything=True)]
        # The export jobs (ERRAND_UNSUPPORTED) go last: on an unlocked profile they are on
        # the board like any other job, but they need export missions running before they
        # can be ticked, so they never take the first card.
        pool.sort(key=lambda e: (e["uid"] in ERRAND_UNSUPPORTED, -e["priority"], e["name"]))
        return pool
    export_jobs = export_chain_live(player)
    pool = [e for e in ERRANDS
            if e["uid"] not in exclude and e["enabled"]
            and errand_available(bag, e, level, safehouse, now, export_jobs=export_jobs)]
    if not pool and bonus:
        pool = [e for e in ERRANDS
                if e["uid"] not in exclude and not e["enabled"]
                and errand_available(bag, e, level, safehouse, now, bonus=True,
                                     export_jobs=export_jobs)]
    if not pool and bonus:
        # Everything the level and safehouse open is done or on cooldown. Rather than hand
        # back an empty Jobs screen, offer the jobs whose prerequisites are met anyway,
        # easiest requirement first - the client evaluates the objective from its own stat
        # counters, so they can be played and finished.
        pool = [e for e in ERRANDS if e["uid"] not in exclude
                and errand_available(bag, e, level, safehouse, now, bonus=True, ignore_gates=True,
                                     export_jobs=export_jobs)]
        pool.sort(key=lambda e: (errand_requirement(e, "xpLevel"),
                                 errand_requirement(e, "safehouseLevel"), -e["priority"], e["name"]))
        return pool
    # The export jobs come last on purpose: they can only be finished once the client is
    # running export missions again, and they should not take a card from a job that can
    # be played today.
    pool.sort(key=lambda e: (e["uid"] in ERRAND_UNSUPPORTED, -e["priority"], e["name"]))
    return pool


def new_errand_slot(player, errand, now=None, index=0):
    level = xp_level(player)
    favours = []
    if (errand.get("reward") or "").startswith("REWARD_FAVOUR"):
        pool = favour_pool(errand, level, unlocked(player))
        if pool:
            favours = [random.choice(pool)]
    return {"SlotIndex": int(index), "ErrandUID": errand["uid"], "State": ERRAND_ACTIVE,
            "Begun": int(time.time() if now is None else now),
            "Favours": favours, "Pack": "0"}


def _board_names(bag, skip_index=None):
    """The job names already on the board.

    A few jobs exist twice in the game's data - one record per racket, with the same
    display name and the same objective ("Take Down 3 Enforcers"). Excluding by UID lets
    both land on the board at once, which reads as three cards with two of them
    identical; the unlocked catalogue makes that likely, so the board keeps one of each.
    """
    names = set()
    for slot in bag["Slots"]:
        if not slot or (skip_index is not None and int(slot.get("SlotIndex", -1)) == skip_index):
            continue
        errand = errand_definition(slot)
        if errand:
            names.add(errand["name"])
    return names


def fill_errands(player, bag, now=None):
    """Put the highest-priority available errands into empty slots."""
    slotted = {errand_uid(s) for s in bag["Slots"] if s}
    for index, slot in enumerate(bag["Slots"]):
        if slot:
            continue
        pool = errand_pool(player, bag, exclude=slotted, now=now)
        taken = _board_names(bag)
        pool = [e for e in pool if e["name"] not in taken] or pool
        if not pool:
            return
        bag["Slots"][index] = new_errand_slot(player, pool[0], now, index)
        slotted.add(pool[0]["uid"])


def refresh_errands(player, now=None):
    """Roll the board over and replace collected jobs.

    A new day (UTC) replaces every active and collected job; a completed but unclaimed
    one waits for its reward. Within a day, a collected slot gets the next available job
    the next time the board is read ("Next Job" on the hub), so finishing one job does
    not leave an empty card until midnight.
    """
    now = time.time() if now is None else now
    bag = errands(player)
    today = utc_day(now)
    if bag["Day"] != today:
        bag["Day"] = today
        bag["Changes"] = 0
        for index, slot in enumerate(bag["Slots"]):
            if slot and slot.get("State") in (ERRAND_ACTIVE, ERRAND_COLLECTED):
                bag["Slots"][index] = None
    elif ERRAND_REFILL_COLLECTED:
        for index, slot in enumerate(bag["Slots"]):
            if slot and slot.get("State") == ERRAND_COLLECTED:
                bag["Slots"][index] = None
    _drop_dead_slots(bag)
    fill_errands(player, bag, now)
    return bag


def _drop_dead_slots(bag):
    """Remove slots whose job is gone, or whose slot index does not match its place.

    A card the client cannot resolve is worse than no card: it draws a job whose definition
    is missing (or the wrong one, when the index moved), which is the "board stops
    responding" failure - the button does nothing because there is nothing behind it. A
    profile edited by hand, written by an older build, or left mid-change can end up with
    either. Clearing the slot lets fill_errands put a real job there instead.
    """
    for index, slot in enumerate(bag["Slots"]):
        if not slot:
            continue
        if errand_definition(slot) is None or int(slot.get("SlotIndex", index)) != index:
            bag["Slots"][index] = None


def change_errand(player, index, now=None):
    """Replace the errand in a slot. Returns (slot, reason); slot is None on failure."""
    bag = errands(player)
    slot = errand_slot(bag, index)
    if slot is None:
        return None, "There is no job in that slot."
    slotted = {errand_uid(s) for s in bag["Slots"] if s}
    pool = errand_pool(player, bag, exclude=slotted, now=now)
    taken = _board_names(bag, skip_index=index)
    pool = [e for e in pool if e["name"] not in taken] or pool
    if not pool:
        return None, "No jobs available to change."
    fresh = new_errand_slot(player, pool[0], now, index)
    bag["Slots"][bag["Slots"].index(slot)] = fresh
    bag["Changes"] += 1
    return fresh, ""


def end_errand(player, index, now=None):
    """The client reports that the slot's objective is done."""
    slot = errand_slot(errands(player), index)
    if slot is None:
        return None
    if slot.get("State") == ERRAND_ACTIVE:
        slot["State"] = ERRAND_COMPLETED
        slot["Ended"] = int(time.time() if now is None else now)
    return slot


def _table_amount(name, level):
    table = ERRAND_REWARDS.get(name)
    if isinstance(table, list):
        if not table:
            return 0
        return int(table[min(max(level - 1, 0), len(table) - 1)])
    return int(table or 0)


def pay_errand_reward(player, errand, slot):
    """Credit the errand's reward and return what was paid (for the reply)."""
    kind, table = ERRAND_REWARD_TABLES.get(errand.get("reward"), ("None", None))
    level = xp_level(player)
    paid = {"kind": kind, "amount": 0, "favours": [], "pack": "0",
            "reward_type": JOB_REWARD_TYPES.get(kind, JOB_REWARD_GOLD)}
    if kind in ("DirtyMoney", "CleanMoney", "Gold"):
        amount = _table_amount(table, level) if table else 0
        bag = player["CurrencyBag"]
        bag[kind] = str(int(bag.get(kind, "0")) + amount)
        paid["amount"] = amount
    elif kind == "Face":
        amount = _table_amount(table, level) if table else 0
        pdb = player["PlayerDataBag"]
        pdb["Face"] = str(int(pdb.get("Face", "0")) + amount)
        paid["amount"] = amount
    elif kind == "Favour":
        pool = favour_pool(errand, level)
        picks = [uid for uid in slot.get("Favours") or [] if uid in FAVOUR_UPGRADES]
        if not picks and pool:
            picks = [random.choice(pool)]
        owned = player.setdefault("FavoursBag", [])
        for uid in picks:
            owned.append(favour_instance(next_favour_id(player), uid))
        paid["favours"] = picks
    return paid


def claim_errand(player, index, now=None):
    """Pay the slot's reward. Returns (slot, paid, reason)."""
    bag = errands(player)
    slot = errand_slot(bag, index)
    if slot is None:
        return None, None, "There is no job in that slot."
    errand = errand_definition(slot)
    if errand is None:
        return None, None, "That job no longer exists."
    if slot.get("State") == ERRAND_COLLECTED:
        return None, None, "That reward has already been collected."
    paid = pay_errand_reward(player, errand, slot)
    record = bag["Completed"].setdefault(errand["uid"], {"Times": 0, "Last": 0})
    record["Times"] += 1
    record["Last"] = int(time.time() if now is None else now)
    slot["State"] = ERRAND_COLLECTED
    slot["Claimed"] = record["Last"]
    return slot, paid, ""


def completed_errands(player):
    """One record per errand ever completed, newest first."""
    bag = errands(player)
    out = []
    for uid, record in bag["Completed"].items():
        errand = ERRANDS_BY_UID.get(uid)
        if errand is None:
            continue
        out.append({"uid": uid, "name": errand["name"],
                    "times": int(record.get("Times", 0)),
                    "last": int(record.get("Last", 0))})
    out.sort(key=lambda r: -r["last"])
    return out


# ---- World activities (operations) ----------------------------------------------
# The client runs the open-world activities itself and reports each one when it ends:
# operation/endoperation/<name>/<completed>/<successful>. The names are the game's own
# UFG::OperationType objects - Catch, Defeat, Photo, Deliver, Collect, Destroy, Hijack -
# so nothing here is invented; only the payout is the server's, and it uses the game's
# face/dirty-money ladders at the player's XP level (UFG::ErrandRewards).
OPERATION_TYPES = {o["$uid"]: o.get("mOperationTypeName", "")
                   for o in DB.get("UFG::OperationType") or []}
OPERATION_REWARDS = {
    "Catch": "REWARD_FACE_LOW",        # bring someone in alive
    "Defeat": "REWARD_MONEY_MID",      # clear a group of thugs
    "Photo": "REWARD_FACE_MID",        # photograph the scene
    "Deliver": "REWARD_MONEY_LOW",     # drive a package across town
    "Collect": "REWARD_MONEY_LOW",     # pick up a drop
    "Destroy": "REWARD_MONEY_MID",     # wreck the marked vehicles
    "Hijack": "REWARD_MONEY_MID",      # steal a specific vehicle
}


def operation_name(value):
    """'Catch' / 'catch' / the type's own UID -> the operation's name."""
    text = str(value or "").strip()
    if text in OPERATION_TYPES:
        return OPERATION_TYPES[text]
    for name in OPERATION_REWARDS:
        if text.lower() == name.lower():
            return name
    return text


def pay_operation_reward(player, name, successful=True):
    """Credit one finished activity and return what was paid (for the reply)."""
    name = operation_name(name)
    reward = OPERATION_REWARDS.get(name, "REWARD_MONEY_LOW")
    kind, table = ERRAND_REWARD_TABLES.get(reward, ("DirtyMoney", "mRewardDirtyMoneyLow"))
    amount = _table_amount(table, xp_level(player)) if successful else 0
    if amount:
        if kind == "Face":
            pdb = player["PlayerDataBag"]
            pdb["Face"] = str(int(pdb.get("Face", "0")) + amount)
        else:
            bag = player["CurrencyBag"]
            bag[kind] = str(int(bag.get(kind, "0")) + amount)
    return {"operation": name, "kind": kind, "amount": amount, "successful": bool(successful),
            "reward_type": JOB_REWARD_TYPES.get(kind, JOB_REWARD_CASH)}


# ---- Crime scenes -----------------------------------------------------------------
# Corpses and loot the client leaves in the world after a fight. The server never invents a
# position: it records the scene the client reports (openworldcrimescene/<x>/<y>/<z>/<id>)
# and hands the same coordinates back in the CrimeScenes list, so a player's own fights
# become collectible crime scenes. Collecting one pays face
# (openworldcrimescenecollection/<scene id> -> FaceCollected).
CRIME_SCENE_FACE = 10
CRIME_SCENE_LIMIT = 24          # markers kept at once; the oldest drops off
CRIME_SCENE_LIMIT_UNLOCKED = 96  # ... with UnlockBag.All, four times as many
CRIME_SCENE_TTL = 60 * 60       # an hour, then the scene is gone
CRIME_SCENE_UID_BASE = 7000000000000000000

# The unlock keeps the map littered: this many markers lying about at any time, and the
# ring of places to scatter them around.
CRIME_SCENE_SCATTER = 8
CRIME_SCENE_HOTSPOTS = 64       # remembered positions, oldest drops off
CRIME_SCENE_SCATTER_SPREAD = 24 # how far from a known spot a new one can appear


def crime_scene_limit(player):
    """Markers kept at once. The unlocked profile keeps more (see unlocked)."""
    return CRIME_SCENE_LIMIT_UNLOCKED if unlocked(player) else CRIME_SCENE_LIMIT


def crime_scene_bag(player):
    bag = player.setdefault("CrimeSceneBag", {})
    bag.setdefault("Scenes", [])
    bag.setdefault("NextUID", 0)
    return bag


def prune_crime_scenes(player, now=None):
    """Forget scenes older than CRIME_SCENE_TTL. Returns True if anything went."""
    now = time.time() if now is None else now
    bag = crime_scene_bag(player)
    keep = [s for s in bag["Scenes"] if int(s.get("Created") or 0) + CRIME_SCENE_TTL > now]
    if len(keep) == len(bag["Scenes"]):
        return False
    bag["Scenes"] = keep
    return True


def remember_hotspot(player, x, y, z):
    """Remember a place the client fought at, for scatter_crime_scenes to work from.

    Only coordinates the client reported ever end up here, so anything scattered later is
    a spot the game has already shown to be real ground the player can stand on.
    """
    spots = crime_scene_bag(player).setdefault("Hotspots", [])
    for spot in spots:
        if abs(int(spot[0]) - int(x)) <= 4 and abs(int(spot[1]) - int(y)) <= 4:
            return
    spots.append([int(x), int(y), int(z)])
    del spots[:-CRIME_SCENE_HOTSPOTS]


def scatter_crime_scenes(player, now=None):
    """Litter the map with markers around places the client has already fought.

    Only an unlocked profile does this. The server still never invents a position: every
    marker is a remembered hotspot moved a few metres, so it lands on the same street
    corner the game itself put a body on. Returns how many markers were added.
    """
    if not unlocked(player):
        return 0
    now = time.time() if now is None else now
    bag = crime_scene_bag(player)
    spots = bag.get("Hotspots") or []
    if not spots:
        return 0                       # nothing fought yet: nothing to scatter around
    live = sum(1 for s in bag["Scenes"] if not s.get("Collected"))
    added = 0
    for attempt in range((CRIME_SCENE_SCATTER - live) * 4):
        if live + added >= CRIME_SCENE_SCATTER:
            break
        # Seeded on the scene counter as well as the attempt, so every marker that does
        # land gives the next one fresh ground to try instead of re-rolling the same
        # offsets it has already deduplicated against.
        rng = random.Random(bag["NextUID"] * 7919 + attempt)
        spot = spots[rng.randrange(len(spots))]
        offset = rng.randrange(8, CRIME_SCENE_SCATTER_SPREAD + 1)
        angle = rng.uniform(0, 6.283185)
        if add_crime_scene(player,
                           int(spot[0]) + int(offset * math.cos(angle)),
                           int(spot[1]) + int(offset * math.sin(angle)),
                           int(spot[2]), now=now, remember=False):
            added += 1
    return added


def add_crime_scene(player, x, y, z, victim="", now=None, remember=True):
    """Record a scene the client reported. Returns the record, or None if it already had it.

    `remember=False` keeps the position out of the hotspot ring: that is what the scatter
    itself uses, so the ring only ever holds ground the client reported and the litter
    cannot creep away from real streets a few metres per read.
    """
    now = time.time() if now is None else now
    bag = crime_scene_bag(player)
    prune_crime_scenes(player, now)
    if remember:
        remember_hotspot(player, x, y, z)
    for scene in bag["Scenes"]:
        # The client reports the same corpse again as it stays in the world; one marker is
        # enough. 4 units is about a body's width on the map.
        if abs(int(scene["DeathX"]) - int(x)) <= 4 and abs(int(scene["DeathY"]) - int(y)) <= 4:
            return None
    bag["NextUID"] = int(bag.get("NextUID") or 0) + 1
    scene = {"OpenWorldCrimeSceneID": str(CRIME_SCENE_UID_BASE + bag["NextUID"]),
             "DeathX": int(x), "DeathY": int(y), "DeathZ": int(z),
             "VictimPlayerDataIDString": str(victim or "0"),
             "Collected": False, "Created": int(now)}
    bag["Scenes"].append(scene)
    del bag["Scenes"][:-crime_scene_limit(player)]
    return scene


# The members the client's own parser declares for one scene (devdata/endpoints.txt,
# "openworldcrimescene"); Created/CollectedAt stay on our record but are not sent.
CRIME_SCENE_FIELDS = ("OpenWorldCrimeSceneID", "DeathX", "DeathY", "DeathZ",
                      "VictimPlayerDataIDString", "Collected")


def crime_scenes(player, now=None):
    """The scenes the client should draw: everything not collected yet."""
    prune_crime_scenes(player, now)
    return [{key: scene[key] for key in CRIME_SCENE_FIELDS}
            for scene in crime_scene_bag(player)["Scenes"] if not scene.get("Collected")]


def collect_crime_scene(player, scene_id, now=None):
    """Collect one scene and pay its face. Returns (scene, face); (None, 0) if not found."""
    prune_crime_scenes(player, now)
    for scene in crime_scene_bag(player)["Scenes"]:
        if str(scene.get("OpenWorldCrimeSceneID")) == str(scene_id) and not scene.get("Collected"):
            scene["Collected"] = True
            scene["CollectedAt"] = int(time.time() if now is None else now)
            pdb = player["PlayerDataBag"]
            pdb["Face"] = str(int(pdb.get("Face", "0")) + CRIME_SCENE_FACE)
            return scene, CRIME_SCENE_FACE
    return None, 0


# ---- World encounters --------------------------------------------------------------
# The street events the client's own manager runs (Skookum TWWorldEncounterManager spawns
# the units; the server only hears about them when one ends, at
# worldencounter/endencounter/<type>/<result>). The list endpoint stays empty on purpose:
# the encounters are the client's, and handing it entries it did not spawn itself is the
# one way to get an invisible or mismatched one. Paying for the ones it does run turns the
# free-roam events into something worth stopping for - the game's own face ladder, capped
# so the street cannot out-earn the Jobs screen.
WORLD_ENCOUNTER_REWARD = "REWARD_FACE_LOW"
WORLD_ENCOUNTER_LIMIT = 6                   # payouts ...
WORLD_ENCOUNTER_WINDOW = 60 * 60            # ... per hour of play (UnlockBag.All lifts it)


def world_encounter_bag(player):
    bag = player.setdefault("WorldEncounterBag", {})
    bag.setdefault("Paid", [])
    return bag


def pay_world_encounter_reward(player, result=1, now=None):
    """Credit one finished street encounter; returns what was paid (for the reply)."""
    now = time.time() if now is None else now
    kind, table = ERRAND_REWARD_TABLES.get(WORLD_ENCOUNTER_REWARD, ("Face", "mRewardFaceLow"))
    amount = _table_amount(table, xp_level(player)) if str(result) != "0" else 0
    bag = world_encounter_bag(player)
    recent = [t for t in bag["Paid"] if now - int(t) < WORLD_ENCOUNTER_WINDOW]
    bag["Paid"] = recent
    if amount and len(recent) >= WORLD_ENCOUNTER_LIMIT and not unlocked(player):
        amount = 0                  # enough for now; the street keeps its own pace
    if amount:
        bag["Paid"].append(int(now))
        pdb = player["PlayerDataBag"]
        pdb["Face"] = str(int(pdb.get("Face", "0")) + amount)
    return {"kind": kind, "amount": amount,
            "reward_type": JOB_REWARD_TYPES.get(kind, JOB_REWARD_FACE)}


# ---- commodities: the warehouse and the black market ----------------------------
# A turf's rackets turn one commodity into another (UFG::RacketType has mRacketInput,
# mRacketInput2, mRacketOutput and mLevels[].mOutput1Amount), and the goods they make sit
# in the warehouse until the player sells them on the black market
# (blackmarket/quotes, blackmarket/buy/<commodity>/<count>, blackmarket/sell/...). The
# warehouse holds them in TurfBag.Commodities, which is the member the client's own turf
# parser declares (devdata/endpoints.txt: "TurfInstanceData", "Commodities"), and the cap
# per commodity is UFG::MetagameInfoWrapper.mWarehouseStorageInfo[mMaxStorage][level].
#
# Nothing here invents a position or a price: the prices are mFloorPrice/mCeilingPrice/
# mMarkUp, the caps are the game's table, and the production rate is the racket's own
# mOutput1Amount at its current level.
# Only the goods the warehouse table names: the two virtual commodities are money.
WAREHOUSE_STORAGE = _WAREHOUSE_STORAGE = {}
for _info in METAGAME.get("mWarehouseStorageInfo") or []:
    _handle = (_info.get("mWarehouseCommodityType") or {}).get("$handle")
    if _handle:
        _WAREHOUSE_STORAGE[_handle] = _info.get("mMaxStorage") or []

# The game's own production cycle is measured in hours (mProdTimeSeconds runs from 600 to
# 36000 seconds, and an apothecary at level 10 makes ten units in ten hours). Offline that
# is not a loop anybody can play, so the clock is compressed: every PRODUCTION_SECONDS each
# racket adds COMMODITY_TICK_SHARE of the warehouse's capacity for the good it makes. The
# capacity is the game's table (mWarehouseStorageInfo.mMaxStorage), so a full warehouse takes
# about twenty ticks and the amounts stay in the units the rest of the data is written in.
PRODUCTION_SECONDS = 45
COMMODITY_TICK_SHARE = 0.05
# A raid takes goods off the rival's rackets rather than waiting for them: one tenth of a
# full warehouse load per racket, in the spirit of UFG::RaidReward.mSafeRewardPercentage.
RAID_LOOT_SHARE = 0.1


def commodity_name(uid):
    c = COMMODITIES_BY_UID.get(str(uid)) or {}
    return c.get("mDisplayName") or ""


def commodity_quote(uid):
    """The black market's four prices for one commodity, from the game's own fields."""
    c = COMMODITIES_BY_UID.get(str(uid)) or {}
    floor = float(c.get("mFloorPrice") or 0)
    ceiling = float(c.get("mCeilingPrice") or 0)
    markup = float(c.get("mMarkUp") or 0)
    sell = (floor + ceiling) / 2.0
    buy = sell * (1.0 + markup) if markup else sell
    return {"CommodityUID": str(uid), "CommodityName": commodity_name(uid),
            "BuyPrice": round(buy, 2), "DiscountedBuyPrice": round(buy, 2),
            "SellPrice": round(sell, 2), "BonusSellPrice": round(sell, 2),
            "AmountInMarket": int(c.get("mCeilingUnits") or 0)}


def tradable_commodities():
    """The quotes the black market shows: everything that is not money."""
    return [c["$uid"] for c in COMMODITIES if not c.get("mVirtualCommodity")]


def _commodity_bag(player):
    """TurfBag.Commodities: one {CommodityUID, Amount} record per commodity held."""
    bag = player.setdefault("TurfBag", {}).setdefault("Commodities", [])
    if not isinstance(bag, list):
        bag = player["TurfBag"]["Commodities"] = []
    return bag


def commodity_amount(player, uid):
    for record in _commodity_bag(player):
        if str(record.get("CommodityUID")) == str(uid):
            return int(record.get("Amount") or 0)
    return 0


def give_commodity(player, uid, amount):
    """Add (or take, if negative) goods in the warehouse. Money commodities pay the bag.

    Returns how many were actually moved - a full warehouse stops taking goods, which is
    what mMaxStorage is for. Money goes to CurrencyBag instead, uncapped.
    """
    uid, amount = str(uid), int(amount)
    if amount == 0:
        return 0
    if uid == DIRTY_MONEY_UID or uid == CLEAN_MONEY_UID:
        key = "DirtyMoney" if uid == DIRTY_MONEY_UID else "CleanMoney"
        currency = player.setdefault("CurrencyBag", {})
        currency[key] = str(max(0, int(currency.get(key, "0")) + amount))
        return amount
    cap = warehouse_capacity(player, uid)
    have = commodity_amount(player, uid)
    moved = max(-have, min(amount, cap - have))
    if not moved:
        return 0
    bag = _commodity_bag(player)
    for record in bag:
        if str(record.get("CommodityUID")) == str(uid):
            record["Amount"] = have + moved
            break
    else:
        bag.append({"CommodityUID": uid, "Amount": have + moved})
    player["TurfBag"]["Commodities"] = [r for r in bag if int(r.get("Amount") or 0) > 0]
    return moved


def warehouse_capacity(player, uid):
    """How many of this commodity the warehouse holds: the game's table at its level.

    mMaxStorage is one entry per warehouse level (index 0 unused); the warehouse's own
    RacketLevel picks it. Commodities the table does not list (they are not warehouse
    goods) are still tradeable, so they get the lowest cap in the table rather than zero.
    """
    table = _WAREHOUSE_STORAGE.get(str(uid))
    if not table:
        return 0
    warehouse = (player.get("TurfBag") or {}).get("Turf", {}).get("Warehouse") or {}
    level = int(warehouse.get("RacketLevel") or 1)
    level = max(0, min(level - 1, len(table) - 1))   # mMaxStorage[0] is warehouse level 1
    return int(table[level])


def produce_commodities(player, now=None, force=False):
    """Run every racket's production since the last tick. Returns how much was credited.

    `force` credits one tick even when the clock has not moved, which is what the racket
    panel's "move to warehouse" button asks for.

    Each racket outputs the commodity named by its type's mRacketOutput, in the amount its
    current level's mOutput1Amount gives, every PRODUCTION_SECONDS. The clock lives in
    TurfBag.ProductionAt; a profile that has never been read starts it now (no windfall
    for a save that sat on disk).
    """
    now = time.time() if now is None else now
    turf = player.setdefault("TurfBag", {})
    since = int(turf.get("ProductionAt") or 0)
    if not since:
        # A profile that has never produced starts its clock now - unless the call is the
        # warehouse panel's own "collect", which is asking for a tick and gets one.
        turf["ProductionAt"] = int(now)
        if not force:
            return 0
    ticks = int((now - since) // PRODUCTION_SECONDS)
    if ticks <= 0 and force:
        ticks = 1                       # the warehouse panel's own "collect now"
    if ticks <= 0:
        return 0
    turf["ProductionAt"] = int(since + ticks * PRODUCTION_SECONDS)
    ticks = min(ticks, PRODUCTION_MAX_TICKS)     # after a long absence, one sitting's worth
    credited = 0
    for racket in turf.get("Rackets") or []:
        credited += _produce_racket(player, racket, ticks)
    return credited


# A save left for a day should not pay out a day of goods in one reply.
PRODUCTION_MAX_TICKS = 40


def _produce_racket(player, racket, ticks):
    uid = _racket_output(racket)
    if not uid or uid not in COMMODITIES_BY_UID:
        return 0
    return max(0, give_commodity(player, uid, _racket_tick_amount(player, racket) * ticks))


def raid_commodity_loot(player, rival):
    """Goods taken off one rival's rackets by a successful raid.

    A raid steals what the site makes: every racket still standing on the rival's turf
    gives up one production tick of its output (see _produce_racket), which is what the
    results screen lists under mCommodityRewards. The warehouse cap still applies, and
    whatever does not fit is sold on the spot (mOverCapacityAmount /
    mDirtyMoneyGainedFromSale) - the same arithmetic the client shows.
    """
    turf = (rival or {}).get("TurfBag") or {}
    rewards = []
    for racket in turf.get("Rackets") or []:
        uid = _racket_output(racket)
        if not uid or uid in (DIRTY_MONEY_UID, CLEAN_MONEY_UID):
            continue
        potential = max(_racket_tick_amount(player, racket),
                        int(round(warehouse_capacity(player, uid) * RAID_LOOT_SHARE)))
        if potential <= 0:
            continue
        moved = give_commodity(player, uid, potential)
        over = max(0, potential - moved)
        sale = int(round(over * commodity_quote(uid)["SellPrice"]))
        if sale:
            currency = player.setdefault("CurrencyBag", {})
            currency["DirtyMoney"] = str(int(currency.get("DirtyMoney", "0")) + sale)
        rewards.append({"mCommodityUID": uid, "mAmount": int(moved),
                        "mPotentialAmount": int(potential), "mOverCapacityAmount": int(over),
                        "mSoldOverCapacity": bool(over),
                        "mDirtyMoneyGainedFromSale": sale})
    return rewards


def _racket_output(racket):
    rtype = RACKET_TYPES.get(str(racket.get("RacketTypeUID"))) or {}
    return (rtype.get("mRacketOutput") or {}).get("$handle")


def _racket_tick_amount(player, racket):
    """How much of its good one racket adds in one production tick.

    A share of what the warehouse holds of that good, so the goods the game measures in
    hundreds (fashion, car parts) and in singles (hot cars) both arrive at a rate a sitting
    can see, and the amounts stay the units mExportAmounts and the black market quotes are
    written in.

    The money printers (RACKET_CURRENCY, RACKET_MINIBUS, the gambling den and friends) are
    the one thing left out: their output is a virtual commodity, and the warehouse is not a
    bank. Money comes from the jobs, the raids, the exports and the market, as it does in
    the game; a racket that only prints it produces nothing here rather than an idle
    income the rest of the economy is not balanced against.
    """
    uid = _racket_output(racket)
    if not uid or uid not in COMMODITIES_BY_UID:
        return 0
    if uid in (DIRTY_MONEY_UID, CLEAN_MONEY_UID):
        return 0
    need = max(1, int(_metadata_at(export_amounts(uid), xp_level(player))))
    return max(1, int(round(max(need * 2, warehouse_capacity(player, uid)) * COMMODITY_TICK_SHARE)))


def market_buy(player, uid, count):
    """Buy goods from the black market at the quote. Returns (paid, bought, reason)."""
    count = max(0, int(count))
    if count <= 0 or str(uid) not in COMMODITIES_BY_UID:
        return 0, 0, "Inputs to the Server are Invalid."
    quote = commodity_quote(uid)
    price = int(round(quote["BuyPrice"] * count))
    if int(player["CurrencyBag"].get("DirtyMoney", "0")) < price:
        return 0, 0, "You can't afford this item."
    bought = give_commodity(player, uid, count)
    if not bought:
        return 0, 0, "The warehouse is full."
    # The warehouse may be smaller than the order; only what fits is paid for.
    paid = int(round(quote["BuyPrice"] * bought))
    player["CurrencyBag"]["DirtyMoney"] = str(int(player["CurrencyBag"]["DirtyMoney"]) - paid)
    return paid, bought, ""


def market_sell(player, uid, count):
    """Sell goods from the warehouse at the quote. Returns (earned, sold, reason).

    Goods an open export mission has reserved are not for sale: the shipment is already
    promised to the export screen, and selling it would leave a slot that pays for goods the
    warehouse no longer has.
    """
    count = max(0, int(count))
    free = commodity_amount(player, uid) - reserved_commodities(player).get(str(uid), 0)
    if count <= 0 or free <= 0:
        return 0, 0, "You have none of that to sell."
    sold = min(count, free)
    quote = commodity_quote(uid)
    earned = int(round(quote["SellPrice"] * sold))
    give_commodity(player, uid, -sold)
    player["CurrencyBag"]["DirtyMoney"] = str(int(player["CurrencyBag"].get("DirtyMoney", "0")) + earned)
    return earned, sold, ""


# ---- export missions -----------------------------------------------------------
# The warehouse's export business: the client runs the mission itself (its own
# ExportMissionSlots, the three export operation types ExportDefend/ExportEscort/
# ExportGunner) and calls export/startmission/<uid> when it begins and
# export/endmission/<uid>/<result> when it ends. Everything the server has to do is
# answer those two and pay: the payout ladders are the game's own table,
# UFG::ExportMissionMetadata, whose level 1 entries are 1.5x the black-market value in
# money and 3% of that in face. This build pays the flat money it always did and the
# face that goes with it, and keeps the running totals the profile screen asks for
# (mExportFaceEarned, which used to be hard-coded to 0).
EXPORT_MONEY = 2500                          # one finished export, dirty money
EXPORT_FACE_PERCENT = 3.0                    # ExportMissionMetadata, mFaceRewardPercentageOfMoneyReward[0]
EXPORT_MAX_PER_HOUR = 6                      # like the street encounters; lifted by UnlockBag.All


def export_bag(player):
    bag = player.setdefault("ExportBag", {})
    bag.setdefault("Attempted", 0)
    bag.setdefault("Completed", 0)
    bag.setdefault("Face", 0)
    bag.setdefault("Paid", [])
    bag.setdefault("Started", [])
    return bag


# ---- export reward slots ---------------------------------------------------------
# An export mission is one of the client's own operations, and the goods it pays for
# travel in ExportRewardsBag. The bag is not a dictionary the server invents: the client's
# own parser for it (devdata/endpoints.txt, the block that reads
# "OperationManager PopulateFromExportRewardsBag") reads exactly four members per slot:
#
#     ExportMissionSlots[]  { mCommodity1UID, mCommodity1Amount, mFaceReward, mMoneyReward }
#
# and the server used to send none of them - BAG_EXPORT_REWARDS was not even in mDataBags,
# and the bag it did build used the server's own names. The client kept asking for the slots
# and got an empty bag, so an export never registered as finished and the ExportMissionSlots
# never paid anything.
#
# Each slot is one export the profile has waiting: the goods the run brought out of the
# warehouse, and the face and money the game's own export table gives for it
# (UFG::ExportMissionMetadata: money = the black market's sell price of the goods times
# mBlackMarketSellMarkupForMoneyReward, face = that money times
# mFaceRewardPercentageOfMoneyReward). The amounts are the commodity's mExportAmounts for
# the enforcer's level, so a slot is worth more as the profile grows - exactly what the
# game's own table says it should be.
EXPORT_REWARD_SLOTS = 3
EXPORT_METADATA = DB["UFG::ExportMissionMetadata"][0]
# How many exports the client keeps waiting at once (UFG::ExportMissionInvoker
# mNumberOfNewMissions tops up to three): the same cap the slot list has.
EXPORT_MISSIONS_AT_ONCE = 3


def _metadata_at(table, level):
    table = table or []
    if not table:
        return 0.0
    return float(table[min(max(int(level) - 1, 0), len(table) - 1)])


def export_amounts(uid):
    """mExportAmounts[level]: how much of one commodity a single export takes."""
    commodity = COMMODITIES_BY_UID.get(str(uid)) or {}
    return commodity.get("mExportAmounts") or []


def export_slot_reward(uid, level):
    """The money and face one exported shipment of these goods pays, from the game's table."""
    amounts = export_amounts(uid)
    amount = int(_metadata_at(amounts, level)) if amounts else 0
    price = float((COMMODITIES_BY_UID.get(str(uid)) or {}).get("mCeilingPrice") or 0)
    money = int(round(amount * price * _metadata_at(
        EXPORT_METADATA.get("mBlackMarketSellMarkupForMoneyReward"), level)))
    face = int(round(money * _metadata_at(
        EXPORT_METADATA.get("mFaceRewardPercentageOfMoneyReward"), level) / 100.0))
    return amount, money, face


def export_mission_slots(player):
    """The export missions this profile has waiting to be handed in, as the client reads them.

    One slot per started mission that has not been handed in (see start_export_mission),
    richest first, capped at EXPORT_REWARD_SLOTS. If no mission has been started yet but the
    warehouse holds a full load, that load is offered too, so the export screen is never
    empty while there is something to ship. The goods stay in the warehouse until the
    mission is handed in: a slot that has been paid has to stop being offered, or the client
    could hand the same shipment in twice.
    """
    level = xp_level(player)
    slots = [{"mCommodity1UID": mission["commodity"],
              "mCommodity1Amount": int(mission["amount"]),
              "mFaceReward": int(mission["face"]),
              "mMoneyReward": int(mission["money"])}
             for mission in open_export_missions(player)]
    if not slots:
        for record in list(_commodity_bag(player)):
            uid = str(record.get("CommodityUID"))
            amount = int(record.get("Amount") or 0)
            need, money, face = export_slot_reward(uid, level)
            if need <= 0 or amount < need:
                continue
            slots.append({"mCommodity1UID": uid, "mCommodity1Amount": need,
                          "mFaceReward": face, "mMoneyReward": money})
        slots.sort(key=lambda slot: -slot["mMoneyReward"])
    return slots[:EXPORT_REWARD_SLOTS]


def export_rewards_bag(player):
    """ExportRewardsBag, in the shape the client's parser reads (see above)."""
    return {"ExportMissionSlots": export_mission_slots(player)}


def start_export_mission(player, mission_uid="", now=None):
    """Note that the client has begun an export. Returns the bag for the log line.

    Starting a mission is also what puts a shipment on the export screen: the games's
    ExportMissionInvoker tops the list up to three missions, so a start reserves one
    mission's worth of the goods the profile is carrying (the smallest load first, so the
    biggest shipments keep their slots). The goods are not taken out here - that happens
    when the mission is handed in - but the reserved shipment keeps its slot even after a
    part of it is sold.
    """
    now = time.time() if now is None else now
    bag = export_bag(player)
    bag["Attempted"] += 1
    bag["Started"] = [int(t) for t in bag["Started"] if now - int(t) < 3600] + [int(now)]
    bag["Last"] = str(mission_uid or "0")
    mission = {"uid": str(mission_uid or "0"), "commodity": "", "amount": 0,
               "money": 0, "face": 0, "started": int(now)}
    open_missions = [m for m in export_missions(player) if not m.get("paid")]
    if len(open_missions) < EXPORT_MISSIONS_AT_ONCE:
        pick = _free_shipment(player, open_missions)
        if pick:
            mission.update(pick)
    bag.setdefault("Missions", []).append(mission)
    return bag


def export_missions(player):
    """The missions this profile has started (paid ones included, for the log)."""
    return [m for m in (export_bag(player).get("Missions") or []) if isinstance(m, dict)]


def _free_shipment(player, open_missions):
    """The goods to put behind a new export mission: the least valuable load not spoken for."""
    level = xp_level(player)
    taken = {}
    for mission in open_missions:
        if mission.get("commodity"):
            taken[mission["commodity"]] = taken.get(mission["commodity"], 0) + int(mission["amount"])
    best = None
    for record in _commodity_bag(player):
        uid = str(record.get("CommodityUID"))
        amount = int(record.get("Amount") or 0) - taken.get(uid, 0)
        need, money, face = export_slot_reward(uid, level)
        if need <= 0 or amount < need:
            continue
        if best is None or money < best["money"]:
            best = {"commodity": uid, "amount": need, "money": money, "face": face}
    return best


def open_export_missions(player):
    """Started missions still waiting, richest first, that the warehouse can still fill.

    A mission is only offered while the goods it reserved are still in the warehouse: if
    they were sold on the black market the mission cannot be run, so it is dropped rather
    than shown as a slot that pays for goods the profile no longer has.
    """
    missions = [m for m in export_missions(player) if not m.get("paid") and m.get("commodity")]
    missions.sort(key=lambda m: -int(m.get("money") or 0))
    stock = {str(r.get("CommodityUID")): int(r.get("Amount") or 0) for r in _commodity_bag(player)}
    open_missions = []
    for mission in missions:
        uid = str(mission["commodity"])
        amount = int(mission.get("amount") or 0)
        if amount <= 0 or stock.get(uid, 0) < amount:
            continue                      # the shipment was sold or already shipped
        stock[uid] -= amount
        open_missions.append(mission)
    return open_missions


def reserved_commodities(player):
    """How much of each commodity the open export missions have spoken for."""
    reserved = {}
    for mission in open_export_missions(player):
        uid = str(mission["commodity"])
        reserved[uid] = reserved.get(uid, 0) + int(mission["amount"])
    return reserved


def pay_export_mission(player, mission_uid="", success=True, now=None):
    """Pay one finished export; returns what was paid (for the reply).

    A failed export pays nothing, which is what the client's own success flag means -
    the money and the face are the reward for the run, not for turning up. The hourly
    cap only bites on a locked profile: an unlocked one is the menu's "everything is
    open" profile, and its exports should not run dry.

    When the profile is carrying export goods (see export_mission_slots), the finished run
    ships one of them out and is paid that shipment's own money and face, and the goods
    leave the warehouse - a slot the client was shown has to disappear when it is handed
    in, or it could be handed in again. A profile with nothing in the warehouse is paid the
    flat EXPORT_MONEY/EXPORT_FACE_PERCENT rate, which is what it always got.
    """
    now = time.time() if now is None else now
    bag = export_bag(player)
    paid = {"money": 0, "face": 0, "completed": bag["Completed"], "capped": False}
    if isinstance(success, str):
        success = success not in ("0", "false", "False", "")
    bag["Last"] = str(mission_uid or "0")
    if not success:
        return paid                       # a failed run pays nothing, as before

    # The cap counts exports that were *paid* in the last hour, not ones that were
    # started: a mission that fails still used up its run.
    recent = [t for t in bag.get("Paid", []) if now - int(t) < 3600]
    bag["Paid"] = recent
    if len(recent) >= EXPORT_MAX_PER_HOUR and not unlocked(player):
        paid["capped"] = True
        return paid
    missions = open_export_missions(player)
    shipment = export_mission_slots(player)
    if missions:
        # The mission the client is running: the richest one still open (that is the order
        # the slots were offered in), and the goods it reserved leave the warehouse.
        mission = missions[0]
        give_commodity(player, mission["commodity"], -int(mission["amount"]))
        money, face = int(mission["money"]), int(mission["face"])
        mission["paid"] = True
        paid["commodity"] = mission["commodity"]
        paid["amount"] = int(mission["amount"])
    elif shipment:
        # A slot offered from the warehouse without a started mission: the load is shipped
        # straight out.
        slot = shipment[0]
        give_commodity(player, slot["mCommodity1UID"], -int(slot["mCommodity1Amount"]))
        money, face = int(slot["mMoneyReward"]), int(slot["mFaceReward"])
        paid["commodity"] = slot["mCommodity1UID"]
        paid["amount"] = int(slot["mCommodity1Amount"])
    else:
        money = EXPORT_MONEY
        face = int(round(money * EXPORT_FACE_PERCENT / 100.0))
        paid["commodity"] = ""
        paid["amount"] = 0
    currency = player["CurrencyBag"]
    currency["DirtyMoney"] = str(int(currency.get("DirtyMoney", "0")) + money)
    pdb = player["PlayerDataBag"]
    pdb["Face"] = str(int(pdb.get("Face", "0")) + face)
    bag["Paid"] = recent + [int(now)]
    bag["Completed"] += 1
    bag["Face"] += face
    paid.update({"money": money, "face": face, "completed": bag["Completed"]})
    return paid


# ---- "Challenges" (community trials) -------------------------------------------
# UIScreenTrials pages through trial containers - the previous, current and next
# challenge. The client tracks challenge progress itself (the trial names are ordinary
# stat symbols) and reports it with trial/reportprogress/<value>; trialsscreenvisits
# asks for the same report. The server keeps the reported progress, pays the reward
# tier the first time it is reached, and records the opt-in.
TRIAL_OPT_IN, TRIAL_OPT_OUT = 1, 0


def new_trial_bag():
    return {"Index": 0, "Start": 0, "End": 0, "Progress": 0, "Rewarded": [], "OptedIn": 0,
            "Name": ""}


def trial_instance_id(bag, index=None):
    """A stable id for one rotation slot: unique per challenge and start time.

    trialinstance/optin/<this id>/<name> is how the client opts in, so the id in the
    container card has to be the same value.
    """
    index = bag["Index"] if index is None else index
    return str(int(bag["Start"]) * 1000 + int(index) % 1000 + 1)


def trials(player):
    bag = player.setdefault("TrialsBag", new_trial_bag())
    for key, value in new_trial_bag().items():
        bag.setdefault(key, value)
    return bag


def current_challenge(player, now=None):
    """The challenge running now; rotates through data/challenges.json."""
    now = time.time() if now is None else now
    bag = trials(player)
    if not bag["Start"] or now >= bag["End"]:
        index = 0 if not bag["Start"] else bag["Index"] + 1
        bag["Index"] = index % max(1, len(CHALLENGES))
        bag["Start"] = int(now)
        bag["End"] = int(now + CHALLENGE_ROTATION_SECONDS)
        bag["Progress"] = 0
        bag["Rewarded"] = []
        # A new rotation asks a fresh profile to take part again. An unlocked one
        # (see unlocked) keeps whatever it last chose, so the event the unlock
        # started does not go dark a week later - and an opt-out in the events
        # screen still sticks.
        if not unlocked(player):
            bag["OptedIn"] = TRIAL_OPT_OUT
    elif bag.get("Name"):
        # The client opted into a named container: follow it rather than the rotation.
        names = {c.get("name"): i for i, c in enumerate(CHALLENGES)}
        if bag["Name"] in names and names[bag["Name"]] != bag["Index"]:
            bag["Index"] = names[bag["Name"]]
            bag["Progress"] = 0          # progress and paid tiers belong to one container
            bag["Rewarded"] = []
    return bag, (CHALLENGES[bag["Index"]] if CHALLENGES else None)


def _rarity_range(rule):
    try:
        return RARITY_ORDER.index(rule.get("min") or "Common"), \
               RARITY_ORDER.index(rule.get("max") or "Epic")
    except (AttributeError, ValueError):
        return 0, len(RARITY_ORDER) - 1


def trial_tier_reward(player, tier):
    """Pay one challenge tier and describe it for the reply.

    The tier names a UFG::GameRewardTuner from data/challenges.json; its
    mGameRewardType decides what is handed over, and mRewardValues is indexed by the
    player's XP level.
    """
    tuner_uid = str(tier.get("tuner") or "")
    tuner = CHALLENGE_TUNERS.get(tuner_uid) or {}
    kind = tuner.get("mGameRewardType") or ""
    values = tuner.get("mRewardValues") or []
    level = xp_level(player)
    amount = 0
    favours = []
    paid = "None"
    if values:
        entry = values[min(max(level - 1, 0), len(values) - 1)] or {}
        amount = int(entry.get("mMinReward", 0))
    if kind == "RewardType_DirtyMoney":
        bag = player["CurrencyBag"]
        bag["DirtyMoney"] = str(int(bag.get("DirtyMoney", "0")) + amount)
        paid = "DirtyMoney"
    elif kind == "RewardType_CleanMoney":
        bag = player["CurrencyBag"]
        bag["CleanMoney"] = str(int(bag.get("CleanMoney", "0")) + amount)
        paid = "CleanMoney"
    elif kind == "RewardType_Face":
        pdb = player["PlayerDataBag"]
        pdb["Face"] = str(int(pdb.get("Face", "0")) + amount)
        paid = "Face"
    elif kind in ("RewardType_Favours_All", "RewardType_Favours_RaidBonus"):
        rules = tuner.get("mFavourTypes") or []
        rule = rules[min(max(level - 1, 0), len(rules) - 1)] if rules else {}
        low, high = _rarity_range(rule)
        tags = {t.get("$handle") for t in rule.get("favourTags") or [] if isinstance(t, dict)}
        pool = [uid for uid, info in FAVOUR_UPGRADES.items()
                if not info.get("ftpe") and info.get("rarity") in RARITY_ORDER
                and low <= RARITY_ORDER.index(info["rarity"]) <= high
                and (not tags or tags.intersection(info.get("tags") or []))]
        if not pool:
            pool = [uid for uid, info in FAVOUR_UPGRADES.items() if not info.get("ftpe")]
        if pool:
            favours = [random.choice(pool)]
            bag = player.setdefault("FavoursBag", [])
            for uid in favours:
                bag.append(favour_instance(next_favour_id(player), uid))
        paid = "Favour"
        amount = len(favours)          # mRewardValues is the tuner's favour budget, not a count
    return {"tuner": tuner_uid, "kind": kind or paid, "paid": paid,
            "amount": amount, "favours": favours, "target": int(tier.get("target", 0))}


def trial_snapshot(player, value=None, now=None):
    """Update (optionally) and describe the challenge report."""
    bag, challenge = current_challenge(player, now)
    if value is not None:
        bag["Progress"] = max(int(bag["Progress"]), max(0, int(value)))
    tiers = (challenge or {}).get("tiers") or []
    target = max([int(t.get("target", 0)) for t in tiers] or [0])
    progress = min(int(bag["Progress"]), target) if target else int(bag["Progress"])
    granted = []
    for index, tier in enumerate(tiers):
        if progress >= int(tier.get("target", 0)) and index not in bag["Rewarded"]:
            bag["Rewarded"].append(index)
            reward = trial_tier_reward(player, tier)
            reward["index"] = index
            granted.append(reward)
    reached = [i for i, t in enumerate(tiers) if progress >= int(t.get("target", 0))]
    return bag, challenge, {"progress": progress, "target": target, "reached": reached,
                            "opted_in": bool(bag["OptedIn"]), "granted": granted}


def trial_container(bag, challenge, start, end, index):
    """One UFG::TrialContainer-shaped record (the trials screen's card)."""
    return {"mTrial": challenge.get("name", ""),
            "mTrialInstance": trial_instance_id(bag, index),
            "mTrialStartSeconds": int(start), "mTrialEndSeconds": int(end),
            "mBonusFavour": "0",
            "mDisplayName": challenge.get("title", ""),
            "mDescription": challenge.get("description", ""),
            "mImage": challenge.get("image", "")}


def opponent_remaining(opponent, now=None, everything=False):
    """Seconds until that rival's turf can be raided again (0 = right now).

    An unlocked profile (see unlocked) never waits: the world map keeps every turf
    on offer, whatever the profile was carrying when it was unlocked.
    """
    if everything:
        return 0
    now = time.time() if now is None else now
    return max(0, int(round(int(opponent.get("cooldown_until") or 0) - now)))


def start_rival_cooldown(opponent, seconds=None, now=None, everything=False):
    """Put one rival's turf on the post-raid cooldown.

    While the profile is unlocked this is a no-op: a raid clears the turf instead of
    taking it off the map for RIVAL_RAID_COOLDOWN.
    """
    if everything:
        opponent["cooldown_until"] = 0
        return 0
    now = time.time() if now is None else now
    opponent["cooldown_until"] = int(now + (RIVAL_RAID_COOLDOWN if seconds is None else seconds))
    return opponent["cooldown_until"]


def default_state():
    player = new_player(1001, "Player", 1, TURF_LOCATIONS[0], 0, account_id=1)
    grant_starting_favours(player)
    grant_starting_inventory(player)
    return {
        "version": 8,
        "created": int(time.time()),
        "player": player,
        "opponents": [
            {
                "type": 0,
                "cooldown_until": 0,
                "data": new_player(2001 + i, AI_NAMES[i], i, TURF_LOCATIONS[i], i),
            }
            for i in range(7)
        ],
        "gamestate": "",          # opaque save blob the client POSTs to playersavegame
        "gameplaystate": "",
    }


class State:
    def __init__(self, path=STATE_PATH):
        self.path = path
        self.lock = threading.RLock()
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                self.data = json.load(f)
            self._migrate()
        else:
            self.data = default_state()
            self.save()
        # A profile carrying UnlockBag.All is filled here, once per load, so it does not
        # matter how the flag got into the file - the menu, a hand edit, or a server
        # restart. See ensure_playable.
        if self.apply_unlock():
            self.save()

    def _migrate(self):
        """Bring a profile saved by an older server version up to date."""
        version = self.data.get("version", 1)
        if version >= 8:
            return
        player = self.data["player"]
        if version < 2:
            for key in ("FavoursBag", "EnforcerUpgradesBag", "InventoryBag"):
                player.setdefault(key, [])
            grant_starting_favours(player)
        if version < 3:
            # Move the safehouse-family buildings off the block grid (see new_turf).
            for owner in [player] + [o["data"] for o in self.data.get("opponents", [])]:
                turf = owner.get("TurfBag", {}).get("Turf", {})
                for key in ("Safehouse", "Warehouse", "Temple"):
                    if key in turf:
                        turf[key]["BlockIndex"] = SAFEHOUSE_BLOCK
        if version < 4:
            # Empty-lot placeholders used to be stored as rackets; drop them (see new_turf).
            empties = set(EMPTY_UID.values())
            for owner in [player] + [o["data"] for o in self.data.get("opponents", [])]:
                bag = owner.get("TurfBag")
                if bag:
                    bag["Rackets"] = [r for r in bag.get("Rackets", [])
                                      if r.get("RacketTypeUID") not in empties]
        if version < 5:
            grant_starting_inventory(player)
        if version < 6:
            # Jobs and challenges keep their state on the player, not in a data bag.
            for owner in [player] + [o["data"] for o in self.data.get("opponents", [])]:
                owner.setdefault("ErrandsBag", new_errand_bag())
                owner.setdefault("TrialsBag", new_trial_bag())
                owner.setdefault("CurrencyBag", {}).setdefault("Gold", "0")
        if version < 7:
            # The customization bag is a data bag now, so it is always present and the
            # client never reads a missing one (it is sent only when asked for).
            for owner in [player] + [o["data"] for o in self.data.get("opponents", [])]:
                owner.setdefault("CustomizationBag", new_customization_bag())
        if version < 8:
            # Every rival used to be reported as "on cooldown for 24 hours", which left the
            # world map with nothing to raid (see RIVAL_RAID_COOLDOWN). Saved profiles get
            # the countdown removed, so they start with the whole roster available.
            for opponent in self.data.get("opponents", []):
                opponent.pop("remaining_seconds", None)
                opponent["cooldown_until"] = int(opponent.get("cooldown_until") or 0)
        self.data["version"] = 8
        self.save()

    def apply_unlock(self):
        """Fill an unlocked profile (see ensure_playable); no-op once it is filled.

        Cheap enough for every request: without the flag it only tests the flag, and with
        it, once the fill has left its marker, it only tests the marker.
        """
        with self.lock:
            if filled(self.data["player"]):
                return False
            return self._settle_unlock()

    def _settle_unlock(self):
        """Fill an unlocked profile and its rivals. True when anything moved."""
        changed = ensure_playable(self.data["player"])
        everything = unlocked(self.data["player"])
        for index, opponent in enumerate(self.data.get("opponents") or []):
            changed = ensure_rival_playable(opponent, index, everything) or changed
        return changed

    def save(self):
        with self.lock:
            tmp = self.path + ".tmp"
            with open(tmp, "w", encoding="utf-8") as f:
                json.dump(self.data, f, indent=1)
            os.replace(tmp, self.path)

    # -- response builders ---------------------------------------------------
    @staticmethod
    def bags(player, mask):
        """Build an mDataBags object containing only the bags we actually hold."""
        out = {}
        have = 0
        # PlayerData/Customization/Currency/Turf are objects; Favours, Inventory and
        # EnforcerUpgrades are arrays of records (EnforcerUpgrades as {Item1: uid, Item2: slot}).
        for bit, key in ((BAG_PLAYER, "PlayerDataBag"), (BAG_CUSTOMIZATION, "CustomizationBag"),
                         (BAG_FAVOURS, "FavoursBag"), (BAG_CURRENCY, "CurrencyBag"),
                         (BAG_TURF, "TurfBag"), (BAG_INVENTORY, "InventoryBag"),
                         (BAG_ENFORCER_UPGRADES, "EnforcerUpgradesBag")):
            if mask & bit and key in player:
                out[key] = copy.deepcopy(player[key])
                have |= bit
        if mask & BAG_EXPORT_REWARDS:
            # The export reward slots are derived from the profile, never stored (see
            # export_rewards_bag): the client re-reads them with every bag reply, and
            # clearing a slot has to be visible on the next one.
            out["ExportRewardsBag"] = export_rewards_bag(player)
            have |= BAG_EXPORT_REWARDS
        out["mRequestedBags"] = have
        return out

    def player_bags(self, mask):
        with self.lock:
            return self.bags(self.data["player"], mask)

    # Per-session cooldowns for the LAN session's rivals, by member id. Not saved: a
    # restart forgets them, which is what a live session's map should do.
    _session_cooldowns = {}

    def session_cooldown(self, member_id):
        return self._session_cooldowns.get(str(member_id), 0)

    def set_session_cooldown(self, member_id, until):
        self._session_cooldowns[str(member_id)] = int(until)

    def opponents_for_session(self):
        """The roster as `opponents` sees it, members first, with their cooldowns applied.

        The AI rivals carry their cooldown in the profile; a member cannot (their site is
        someone else's machine's turf), so it is remembered here, in memory, per member:
        raid a friend's site and it greys out on this map for the same RIVAL_RAID_COOLDOWN
        the rest of the world uses, and it is forgotten when the game closes.
        """
        merged = session.with_session(self.data)["opponents"]
        for entry in merged:
            if "session_member" in entry:
                until = self._session_cooldowns.get(entry["session_member"], 0)
                entry["cooldown_until"] = until
        return merged

    def opponents(self, mask=0x1FFF):
        """Opponent summaries plus their data bags.

        The client reads these as two parallel root-level arrays: mOpponents[i]
        describes the rival and mOpponentDataBags[i] holds that rival's bags.
        """
        with self.lock:
            everything = unlocked(self.data["player"])
            infos, bags = [], []
            # A LAN session's members come first (see session.py); the AI rivals follow, so
            # leaving the session puts the world back the way it was.
            for index, o in enumerate(self.opponents_for_session()):
                p = o["data"]
                # The unlock builds each rival out once (see ensure_rival_playable): turf,
                # level and the timers. A profile without the flag sees them exactly as
                # before.
                # The unlock's build-out is for the AI rivals, whose turf this server owns.
                # A session member's turf is a real player's and is served exactly as that
                # player published it (session.py), so it is never filled in or cleared
                # here - their gang is as big as their own game says it is.
                if "session_member" not in o:
                    ensure_rival_playable(o, index, everything)
                infos.append({
                    "mPlayerDataID": p["PlayerDataBag"]["PlayerDataID"],
                    "mOpponentType": o.get("type", 0),
                    "mTriad": {},
                    "mRemainingSeconds": opponent_remaining(o, everything=everything),
                })
                bags.append(self.bags(p, mask))
            return infos, bags
