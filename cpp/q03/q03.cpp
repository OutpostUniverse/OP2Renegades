// q03.cpp  -  Outpost : Renegades - Consequences (C++ Remake)
//
// Mission 3 of the Renegades campaign. The human player's Plymouth colony (player 0) rebuilds its lost research on a
// volcanic map. Eden (player 1) holds a base in the north and one in the south. A second Plymouth colony (player 2,
// "Ply" here) comes in at the west edge, fights Eden for the south and settles there. Later a group of Ply's
// colonists defects: the player escorts their Evacuation Transport to a Residence. Quakes, meteors and an eruption
// go on all game.
//
// Written on TethysAPI; the DLL's addresses are in ../../findings/decompile/q03.md. The mission makes its calls in a
// fixed order: each time event draws from the game's random numbers when it's made, so the order of the setup and of
// the events decides the game, tick for tick.
//
// Layout, in the order the game runs it:
// - InitProc: the placement (ApplyPlacement: the players, Eden's tubes and walls), then the setup (OnInit: the
//   beacons, Eden's start, the carry-over from q02, the human player's start, the map edits, then SetupMission: the
//   groups, the first events and the objectives).
// - AIProc, every tick: the one watch (the carry-over for q04 once every objective is met), then the DLL's own event
//   runner (Ren::Events), whose callbacks all go through Fire().
// - State holds everything that lasts between ticks; GetSaveRegions saves it with the game.
// Players are 0-based (HUMAN 0, EDEN 1, PLY 2).
//
// Tiles: P(x, y) is the DLL's own tile (the game's internal one, x + 32 on this 128-wide map); S(x, y) a status-bar
// tile from a table (the DLL's tables already hold status-bar tiles). A DLL tile is status-bar (x - 31, y + 1).
// DllRect(...) is a rectangle of DLL tiles in status-bar ones; StatusRect(...) a plain status-bar rectangle.

#include "Renegades.h"
#include "Carry.h"

#include <map>
#include <string>

using namespace Ren;

// Campaign mission 3: three players, tech level up to 5, not a unit-only mission; as the original q03.dll is.
EXPORT_OP2_MISSION_SCRIPT("Outpost : Renegades - Consequences (C++ Remake)", MissionType::Campaign3, 3, "Q03.map", "Q03.tek", 5, false);

namespace {

// The players, 0-based. EDEN is Eden's AI; PLY is the second Plymouth colony, also an AI.
constexpr int HUMAN = 0, EDEN = 1, PLY = 2;
constexpr int MAXU = 4096;                     // unit ids kept in the holder / repairer tables

// ---------------------------------------------------------------------------------------------------------------
// Tiles, tech checks and game calls
// ---------------------------------------------------------------------------------------------------------------

/// A rectangle of DLL tiles in status-bar ones, a west edge off the map taken as the first column.
MapRect DllRect(int x1, int y1, int x2, int y2) { return StatusRect((std::max)(x1 - 31, 1), y1 + 1, x2 - 31, y2 + 1); }
/// The one DLL tile (x, y) as a status-bar rectangle.
MapRect RTile(int x, int y) { return StatusRect(x - 31, y + 1, x - 31, y + 1); }

/// The report of a tech id the tech tree hasn't: a log line and an in-game message to everyone.
void BadTech(const char* fn, int tech) {
  Log("q03: invalid tech id %d passed to %s() - ignored", tech, fn);
  char text[96];
  std::snprintf(text, sizeof(text), "q03: bad tech id %d (%s)", tech, fn);
  Game::AddMessage(text, SoundID(0), AllPlayers, 0, 0);
}
/// Whether the player has the tech: false, with BadTech's report, for a tech the tree hasn't.
bool HasTechChecked(int player0, int tech) {
  if (!IsValidTech(tech)) { BadTech("HasTechnology", tech); return false; }
  return Player[player0].HasTechnology(tech) != 0;
}
/// The tech marked researched for the player: ignored, with BadTech's report, for a tech the tree hasn't.
void MarkResearchChecked(int player0, int tech) {
  if (!IsValidTech(tech)) { BadTech("MarkResearchComplete", tech); return; }
  Player[player0].MarkResearchComplete(tech);
}

/// The unit goes to another player: the game's Unit::DoTransfer (0x476AF0).
void DoTransfer(Unit u, int player0) {
  if (!u.IsLive()) return;
  using Fn = void(__thiscall*)(Unit*, int);
  reinterpret_cast<Fn>(0x476AF0)(&u, player0);
}
/// Unit::ClearSpecialTarget (0x475F90).
void ClearSpecialTarget(Unit u) {
  if (!u.IsValid()) return;
  using Fn = void(__thiscall*)(Unit*);
  reinterpret_cast<Fn>(0x475F90)(&u);
}
/// The ConVec carries no kit: its cargo is None, or a type whose name reads "None".
bool NoKit(const Unit& u) {
  const MapID k = u.GetConVecCargo().unitType;
  return k == MapID::None || std::strcmp(NameOf(k), "None") == 0;
}

/// A kit trigger for a player, a kit type and a count: the game's factory at 0x4791C0. q03 uses it once, for
/// "Wait for Plymouth defectors" (Eden with a Spaceport kit), a stand-in objective the defection replaces.
Trigger KitTrigger(MapID type, int count, int player0) {
  using Fn = Trigger FASTCALL(ibool, ibool, int, MapID, int, const char*);
  // enabled, not one-shot, then the player, the kit type, the count and the no-op trigger function.
  return OP2Thunk<0x4791C0, Fn>(1, 0, player0, type, count, NoTrigger);
}
/// An evac trigger: the game's factory at 0x479260: the player has Evac Transports for all its colonists.
Trigger EvacTrigger(int player0) {
  using Fn = Trigger FASTCALL(ibool, ibool, int, const char*);
  return OP2Thunk<0x479260, Fn>(1, 0, player0, NoTrigger);
}

// ---------------------------------------------------------------------------------------------------------------
// The mission's state (saved with the game)
// ---------------------------------------------------------------------------------------------------------------

// The condition kinds of the DLL's events (Event::kind; a time event is Events::Time). TestEvent checks them:
// - K_COUNT: a player's units of a type, compared with n; K_WORKING: its working structures of a type;
// - K_GROUPCOUNT: a group's units, compared with n; K_LOSS: a group down to a share of its size when made;
// - K_AREA: any of a player's units in a rectangle; K_EMPTY: none there;
// - K_TILE: a player's unit exactly on a tile (it fires with that unit); K_RESEARCH: a player has a tech.
enum Kind { K_COUNT = 1, K_WORKING, K_GROUPCOUNT, K_LOSS, K_AREA, K_EMPTY, K_TILE, K_RESEARCH };

// The events' callbacks (Event::fn), which Fire() runs. Grouped:
// - repeating work: F_DISPATCHER (every 100), F_SALVAGE_TICK (200), F_REPAIRS (500), F_QUAKE, F_METEOR,
//   F_ESCORT_FOLLOW (50); F_NOOP stands for the volcano's music jump, which is left out;
// - the disasters: F_VOLCANO, F_LAVA_SPREADS; Ply comes: F_ARRIVE, F_REFILL (more Lynx for its column);
// - Eden's base: F_BASE_PART_2, F_ADV_LAB_LATER (wait 2200 ticks), F_ADV_LAB_WORKS, F_MINING_3, F_SALVAGE;
// - Ply's base: F_PLY_PART_1-5, F_PLY_SETTLES, F_EXIT_CHECK (Ply's leaving units vanish);
// - Eden's attacks: F_RAIDERS_TAKE, F_PLY_MINE_LOST, F_PLY_LYNX_GONE, F_RAID_LATER, F_SCOUT_RAID;
// - the defectors: F_DEFECTORS_START, F_LOADING (Ply has its Evac), F_EVAC_NO_FACTORY, F_TO_MEETING, F_DEFECTION,
//   F_ESCORT_START;
// - F_ADDED_*: the objectives research adds (a Garage, a Medical Center, a DIRT, 10 Lynx, 2 Scouts).
enum Fn {
  F_NOOP = 1, F_DISPATCHER, F_SALVAGE_TICK, F_REPAIRS, F_QUAKE, F_METEOR, F_VOLCANO, F_LAVA_SPREADS, F_ARRIVE,
  F_DEFECTORS_START, F_EXIT_CHECK, F_BASE_PART_2, F_ADV_LAB_LATER, F_ADV_LAB_WORKS, F_PLY_PART_1, F_PLY_PART_2,
  F_PLY_PART_3, F_PLY_PART_4, F_PLY_PART_5, F_MINING_3, F_PLY_SETTLES, F_REFILL, F_RAIDERS_TAKE, F_SALVAGE,
  F_PLY_MINE_LOST, F_PLY_LYNX_GONE, F_RAID_LATER, F_SCOUT_RAID, F_ESCORT_START, F_ESCORT_FOLLOW, F_DEFECTION,
  F_TO_MEETING, F_LOADING, F_EVAC_NO_FACTORY, F_ADDED_GARAGE, F_ADDED_MEDICAL, F_ADDED_DIRT, F_ADDED_LYNX,
  F_ADDED_SCOUTS,
};

// The DLL's groups, as ScGroup ids. Eden's unless the name says Ply. A replaced group gets a new id.
struct Groups {
  // mining1-3 (0x1101C054-5C): Eden's north, south and new mining; plyMining (0x1101C060): Ply's mining;
  // truckPark (0x1101C0C8): Eden's spare trucks; builders (0x1101C064): Eden's base builders; minerBuilder
  // (0x1101C068): Eden's Robo-Miner and new mine; plyBuilders (0x1101C074): Ply's base builders; unusedBuilders
  // (0x1101C070): never gets units; exit (0x1101C08C): Ply's units that drive off the map at the south-west.
  int mining1, mining2, mining3, plyMining, truckPark, builders, minerBuilder, plyBuilders, unusedBuilders, exit,
      // northGuard, ridgeGuard, eastGuard (0x1101C07C-84): Eden's guards; southRaiders (0x1101C088): hunt ConVecs in
      // the south; staging (0x1101C090): Eden's next wave; attack (0x1101C094): the wave on Ply; unusedA/B
      // (0x1101C0A0/A4): never get units; outpost (0x1101C0A8): Eden's outpost; scoutPatrol (0x1101C0AC): the raids.
      northGuard, ridgeGuard, eastGuard, southRaiders, staging, attack, unusedA, unusedB, outpost, scoutPatrol,
      // deadCode (0x1101C0C4): nothing this mission runs uses it; plyGuard (0x1101C098): Ply's arriving column;
      // defenceA-D (0x1101C0B0-BC): Ply's defences; escort (0x1101C0C0): the defectors' escort; plyUnused
      // (0x1101C09C): never gets units; factory (0x1101C06C) and plyFactory (0x1101C078): the Vehicle Factory
      // groups, which reinforce the groups recorded with them; evac (0x1101C0CC): Ply's Evac Transport.
      deadCode, plyGuard, defenceA, defenceB, defenceC, defenceD, escort, plyUnused, factory, plyFactory, evac;
};

// Units the DLL keeps (ids, 0 for none). An id can come to hold another unit once its unit dies: see AliveAs.
struct Keep {
  // mineN, mineS, smelterN, smelterS: Eden's northern and southern mine and smelter (EdenMining);
  // edenSf (0x1101C044): Eden's Structure Factory; smelterConvec (0x1101C038), tokamakConvec (0x1101C040),
  // sfConvec (0x1101C03C), ccConvec (0x1101C034): Ply's kit ConVecs; evac (0x1101C050): the defectors' Evac;
  // salvageTruck: Eden's salvage truck; gorf: Eden's GORF, which the salvage feeds; mine3 (0x1101C014), smelter3
  // (0x1101C020): what Mining 3 last found on its mine's and smelter's tiles.
  int mineN, mineS, smelterN, smelterS, edenSf, smelterConvec, tokamakConvec, sfConvec, ccConvec, evac,
      salvageTruck, gorf, mine3, smelter3;
};

// Events kept to cancel or switch on later (ids, 0 for none). part3, part4: Ply's base parts 3 and 4 waiting;
// refill (0x11020150): more Lynx for Ply's column; empty (0x11020160): Eden's south base gone; again (0x11020158):
// Ply arrives again; salvage: the salvage tick, made inactive; evacGone: Ply has lost its Evac Transport;
// noFactory: Ply has no working Vehicle Factory.
struct Evs { int part3, part4, refill, empty, again, salvage, evacGone, noFactory; };

// Triggers kept (id + 1, 0 for none). lost (0x1101C0E0): the disabled time trigger behind "the defectors lost";
// escorted (0x1101C0DC): the one behind "Escort defectors to safety"; target (0x1101C0D8): the Evac's special
// target; failure: the failure condition; wait: the "Wait for Plymouth defectors" objective.
struct Vcs { int lost, escorted, target, failure, wait; };

// Everything the mission keeps between ticks, saved with the game as it is (GetSaveRegions): ids, no pointers.
struct State {
  int d;                      // 0x1101C004: 0 Easy, 1 Normal, 2 Hard (after the carry-over's check)
  // arrivals (0x110200F4): Ply's arrivals so far; waves (0x110200F8): Eden's waves sent; waveSize (0x110200FC): the
  // last wave's size; raids (0x11020170): the scout-raid counter, at most 5. Flags, 0 or 1: attacksOn (0x1101C0EA):
  // Eden's attack manager runs; escorting (0x1101C0E8): the transfer check runs; engaged (0x1101C0EB): the escort has
  // seen the human player's Lynx; defected (0x1101C0EC): the defection has happened.
  int arrivals, waves, waveSize, raids, attacksOn, escorting, engaged, defected;
  int nLava;                  // 0x110200F0: how many tiles lava holds
  int lava[2047][2];          // 0x1101C0F0: the DLL tiles (x, y) the eruption makes lava-possible later
  int salvageAt[2];           // 0x11020148: the salvage truck's DLL tile at the last check
  int plyBuildersRecords;     // times Ply's Factory has its Builders recorded (not in the DLL)
  Groups g;                   // the groups
  Keep keep;                  // the kept units
  Evs ev;                     // the kept events
  Vcs vc;                     // the kept triggers
  int carryWins[32];          // every victory condition's trigger id, for CarryWon
  int nCarryWins;             // how many carryWins holds
  int carrySaved;             // the carry-over for q04 is written (the watch fires once)
  int holder[MAXU];           // the group that last took a unit: 0 none, 1 a destroyed group, else group id + 2
  int repairers[MAXU * 7];    // a structure's repairer by structure id * 7 + player
  Events events;              // the DLL's event list, run every tick
  Objectives obj;             // the objectives' texts, for the play log
};

// The mission's state, and whether the game's end has been handled (not saved).
State s;
bool gEnded = false;

// ---------------------------------------------------------------------------------------------------------------
// Messages and voice lines
// ---------------------------------------------------------------------------------------------------------------

constexpr int SILENT = -1;   // a silent message (see Say)

// A message to the human player. With a live `at` unit it points there (clicking it in the
// message pane goes to that unit); without one, a plain message. SILENT: no sound, the game's sound off for it.
void Say(const char* text, int sound, int atUnit = 0) {
  const Unit at(atUnit);
  if (atUnit != 0 && at.IsLive()) {
    // the unit's tile centre in pixels (32 to a tile)
    const int px = IX(at) * 32 + 16, py = IY(at) * 32 + 16;
    if (sound == SILENT) {
      int& on = GameSoundOn();
      const int was = on;
      on = 0;
      Game::AddMessage(text, SoundID(0), HUMAN, px, py);
      on = was;
    } else {
      Game::AddMessage(text, SoundID(sound), HUMAN, px, py);
    }
    Log("MessageAt: %s", text);
  } else if (sound == SILENT) {
    MessageSilent(text);
  } else {
    Message(text, sound);
  }
}
// Renegades' voice lines, sounds 178-184 (savnt228-234 in its extra.vol), play from ren228.wav-ren234.wav beside
// the mission, the message itself silent; any other sound id is a plain Say().
void Voice(const char* text, int id, int atUnit) {
  if (id >= 178 && id <= 184) {
    Say(text, SILENT, atUnit);
    char wav[32];
    std::snprintf(wav, sizeof(wav), "ren%d.wav", id + 50);
    PlayWav(wav);
  } else {
    Say(text, id, atUnit);
  }
}
// The human player's first Standard Lab (0x11001F99), where "New mission objective" points; 0 if none.
int FirstLab() { return FirstBuilding(HUMAN, MapID::StandardLab).GetID(); }

// ---------------------------------------------------------------------------------------------------------------
// Units, groups and the holder
// ---------------------------------------------------------------------------------------------------------------

// The same, as the unit's id.
int MakeId(MapID type, int player, Location at, int dir = 0, MapID weapon = MapID::None) {
  return MakeAt(type, player, at, dir, weapon).GetID();
}
/// KeptLive and AliveAs (Renegades.h). Salvage: with the truck dead the DLL's tick clears it (0x1100402D), and
/// its next salvage call picks a new truck (0x1100412D tests only the id); a slot kept with the dead id never got
/// one.

// The holder table: the group that last took each unit, 0 none, 1 a destroyed group, else
// group id + 2. Kept as a record only: the groups' lists are the game's, as q03.dll leaves them. An id outside the
// table gets a scratch slot that reads 0.
int& Holder(int uid) {
  static int none;
  if (uid <= 0 || uid >= MAXU) { none = 0; return none; }
  return s.holder[uid];
}

// The group's list has the unit.
bool IsMember(int gid, Unit u) {
  UnitList l;
  GroupUnits(gid, l);
  for (Unit v : l) if (v == u) return true;
  return false;
}

// The game's RemoveUnit (0x479BD0) behind a fault guard, as q03.dll's group mover calls it inside catch(...), which
// this DLL's old compiler lets catch a fault too (0x11007591). RemoveUnit doesn't check that the group is the unit's:
// it unlinks the node the unit's own index names (MapObject +0x31) in this group's table (0x42BD60), so on a group
// that still lists a unit another group has since taken, it can read a free node and fault (0x0042BDCA,
// findings/CRASH-LEADS.md 11). The fault stops it where the DLL's stops; false when it faulted.
static void RemoveUnchecked(int gid, int uid) { ScGroup(gid).RemoveUnit(Unit(uid)); }
bool GRemove(int gid, Unit u) {
  if (gid < 0 || !u.IsValid()) return true;
  const int uid = u.GetID();
  __try {
    RemoveUnchecked(gid, uid);
    return true;
  } __except (EXCEPTION_EXECUTE_HANDLER) {
    return false;
  }
}

// The unit out of the group when the group's list has it (0x11001F55, 0x11007720). The DLL's own call is unguarded;
// here it is guarded, which changes nothing where the DLL's doesn't fault.
void RemoveFrom(int gid, int uid) {
  if (uid == 0 || !GroupValid(gid)) return;
  const Unit u(uid);
  if (IsMember(gid, u)) {
    GRemove(gid, u);
    Holder(uid) = 0;
  }
}

// The game's TakeUnit, as q03.dll takes a unit everywhere. TakeUnit leaves the unit in its old group's
// list too, and so does the DLL: that group still counts and orders it (fed, Normal: the South raiders take Laser Lynx
// out of the Attack group at 21,603, and the Attack group's Lynx then chose their targets with them still on its list;
// removing them first made Eden's Lynx 55 choose another target at 22,012).
void Take(int gid, int uid) {
  if (uid == 0 || !GroupValid(gid)) return;
  GroupTake(gid, Unit(uid));
  Holder(uid) = gid + 2;
}

/// The group is destroyed, and every holder slot that names it becomes 1 (a destroyed group).
void DestroyGroup(int gid) {
  if (gid < 0) return;
  ScGroup(gid).Destroy();
  for (int i = 0; i < MAXU; ++i) if (s.holder[i] == gid + 2) s.holder[i] = 1;
}

// The group mover (0x11007520): `from`'s units (of `type`, if given) go to `to`, walked as the DLL's
// GroupEnumerator walks them: GetNext (0x47A850) gives a node's unit and steps to the node's next before the unit is
// removed, and nothing else is checked. Each unit: the guarded RemoveUnit from `from`, then TakeUnit into `to`, even
// when the removal faulted, as the DLL's catch(...) goes on to it (0x11007597). A unit `from` lists twice is moved twice.
void MoveUnits(int from, int to, MapID type = MapID::None) {
  if (!GroupValid(from)) return;
  const ScGroupImpl::UnitNode* node = ScGroup(from).GetImpl()->pUnitListHead_;
  while (node != nullptr) {
    const Unit v(node->pUnit);
    node = node->pNext;
    if (type != MapID::None && v.GetType() != type) continue;
    GRemove(from, v);
    if (GroupValid(to)) GroupTake(to, v);
    Holder(v.GetID()) = to + 2;
  }
}

// 0x110075D0: a player's units of a type (and weapon, if given) in a rectangle join the group.
void TakeInRect(int gid, const MapRect& r, int player0, MapID type, MapID weapon = MapID::None) {
  UnitList l;
  UnitsInRect(r, l);
  for (Unit v : l) {
    if (v.GetOwner() == player0 && (type == MapID::None || v.GetType() == type) &&
        (weapon == MapID::None || v.GetWeapon() == weapon))
      Take(gid, v.GetID());
  }
}

// IUnit::Build (Renegades' OP2EXTRA.DLL, 0x1000112F), as q03.dll orders a unit to build at (x, y) with it: a Build
// order with the waypoint at the middle of the tile's top edge (x * 32 + 16, y * 32) and the site
// (x - 1 - w, y - 1 - h)-(x, y), the game's own tiles. For a ConVec, (x, y) is first moved by ((w + 1) / 2, (h + 1) / 2)
// of its kit's size w x h; for a Robo-Miner w = h = 0. The site's terrain counts in the build time: DoDeploy's site for
// the Robo-Miner, (x - 1, y)-(x, y), built q03's mine in 800 ticks where the DLL's took 667.
void IUnitBuild(Unit u, int x, int y, int w, int h) {
  Ren::BuildRaw(u, x * 32 + 16, y * 32, MapRect(x - 1 - w, y - 1 - h, x, y));
}

/// The first unit exactly on a DLL tile: of the units in the one-tile rectangle, the first whose own tile is that
/// one. owner -2: anyone's.
Unit OnTile(int x, int y, int owner = -2) {
  UnitList l;
  UnitsInRect(RTile(x, y), l);
  for (Unit v : l) {
    if (owner != -2 && v.GetOwner() != owner) continue;
    if (SX(v) == x - 31 && SY(v) == y + 1) return v;
  }
  return Unit();
}

// A player's units or buildings of a type (0x11007420, 0x11007300).
int Count(int player0, MapID type) { return UnitCount(player0, type); }

// A player's working structures of a type is Operational (Renegades.h): the DLL's 0x11007390.

// The DLL's event comparisons, by mode: 0 ==, 1 <=, 2 >=, 3 <, 4 >.
bool Cmp(int a, int b, int mode) {
  switch (mode) {
    case 0: return a == b;
    case 1: return a <= b;
    case 2: return a >= b;
    case 3: return a < b;
    case 4: return a > b;
    default: return false;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The DLL's events (Ren::Events): time events and condition events
// ---------------------------------------------------------------------------------------------------------------
// Events::Run works the list every tick from the newest event to the oldest. A pass clears the "new" mark only on
// the events it visits, so an event made during a pass is first run two passes later (one made in the setup, on the
// second pass). A one-shot event goes once it fires; an inactive one waits until it's switched on. A time event draws
// its due time when it's made, and a repeating one again after each run: keep the calls in the DLL's order, or the
// game's random numbers come out differently.

// A time event (0x110079C0): due min + GetRand(max - min) ticks from now, or exactly min when they're equal. The draw
// comes before the list is checked, so a full list still takes a random number. Returns the id, 0 if the list is full.
int TimeEvent(bool active, bool oneShot, int min, int max, int fn) {
  if (min > max) std::swap(min, max);
  const int due = Game::Tick() + Events::Draw(min, max);
  Event* e = s.events.Add(Events::Time, fn, oneShot);
  if (e == nullptr) return 0;
  e->active = active ? 1 : 0;
  e->due = due;
  e->last = 0;
  e->min = min;
  e->max = max;
  return e->id;
}
// Active time events: a one-shot and a repeating one.
int Once(int min, int max, int fn)      { return TimeEvent(true, true, min, max, fn); }
int Repeating(int min, int max, int fn) { return TimeEvent(true, false, min, max, fn); }

// A condition event: `kind` and the arguments a0-a4 name its test, which TestEvent runs. `value` goes to fn when the
// test hands none back.
int CondEvent(bool oneShot, int kind, int fn, int value, int a0 = 0, int a1 = 0, int a2 = 0, int a3 = 0, int a4 = 0) {
  Event* e = s.events.Add(kind, fn, oneShot, value);
  if (e == nullptr) return 0;
  e->a[0] = a0; e->a[1] = a1; e->a[2] = a2; e->a[3] = a3; e->a[4] = a4;
  return e->id;
}
// 0x11007B00, one-shot: a player's units of a type, compared (cmp, Cmp's mode) with n.
int CountEvent(int player0, MapID type, int n, int cmp, int fn, int value = 0) {
  return CondEvent(true, K_COUNT, fn, value, player0, int(type), n, cmp);
}
// 0x11007870, one-shot: a player's working structures of a type, compared with n.
int WorkingEvent(int player0, MapID type, int n, int cmp, int fn) {
  return CondEvent(true, K_WORKING, fn, 0, player0, int(type), n, cmp);
}
// 0x11001121, one-shot: a group's units compared with n. The group's id is taken when the event is made; that's only
// used for Staging, which is never replaced, so it is the same group at every check.
int GroupCountEvent(int gid, int n, int cmp, int fn) { return CondEvent(true, K_GROUPCOUNT, fn, 0, gid, n, cmp); }
// 0x11007E50, one-shot: the group is down to a share of its size now. Mode 2: three quarters left,
// 3: half left, else none left.
int LossEvent(int gid, int mode, int fn) {
  const int n = GroupCount(gid);
  const int left = (mode == 2) ? (n * 3) / 4 : (mode == 3) ? n / 2 : 0;
  return CondEvent(true, K_LOSS, fn, 0, gid, left);
}
// 0x11007CC0: any of the player's units in the DLL tiles x, y to x + w, y + h.
int AreaEvent(bool oneShot, int player0, int x, int y, int w, int h, int fn) {
  const MapRect r = DllRect(x, y, x + w, y + h);
  return CondEvent(oneShot, K_AREA, fn, 0, player0, r.x1, r.y1, r.x2, r.y2);
}
// 0x11001417: none of the player's units in a rectangle.
int EmptyAreaEvent(bool oneShot, int player0, const MapRect& r, int fn) {
  return CondEvent(oneShot, K_EMPTY, fn, 0, player0, r.x1, r.y1, r.x2, r.y2);
}
// 0x11008000: the player's unit exactly on a DLL tile; it fires with that unit's id as its value.
int TileEvent(bool oneShot, int player0, int x, int y, int fn) { return CondEvent(oneShot, K_TILE, fn, 0, player0, x, y); }
// 0x110080A0, one-shot: the player has the tech.
int ResearchEvent(int tech, int player0, int fn) { return CondEvent(true, K_RESEARCH, fn, 0, tech, player0); }

// 0x11006EE0: the event is dropped at the end of the pass. Id 0 is no event.
void Cancel(int& id) { s.events.Cancel(id); }

// The test of a condition event, by kind; a tile event also hands back the unit it found.
bool TestEvent(Event& e, int* value) {
  switch (e.kind) {
    case K_COUNT:      return Cmp(Count(e.a[0], MapID(e.a[1])), e.a[2], e.a[3]);
    case K_WORKING:    return Cmp(Operational(e.a[0], MapID(e.a[1])), e.a[2], e.a[3]);
    case K_GROUPCOUNT: return Cmp(GroupCount(e.a[0]), e.a[1], e.a[2]);
    case K_LOSS:       return GroupCount(e.a[0]) <= e.a[1];
    case K_AREA:       return PlayerInRect(e.a[0], MapRect(e.a[1], e.a[2], e.a[3], e.a[4]));
    case K_EMPTY:      return !PlayerInRect(e.a[0], MapRect(e.a[1], e.a[2], e.a[3], e.a[4]));
    case K_TILE: {
      // The DLL's check (0x11007F10): the first of the player's units the game's
      // LocationEnumerator gives on the tile. It finds a structure on any tile of its footprint, but not one in its
      // first stage of being built (q03 fed, Easy: Eden's mine at (0x65, 6) from tick 19,103, found at 19,955).
      for (Unit v : LocationEnumerator(Location(e.a[1], e.a[2]))) {
        if (v.GetOwner() != e.a[0]) continue;
        *value = v.GetID();
        return true;
      }
      return false;
    }
    case K_RESEARCH:   return HasTechChecked(e.a[1], e.a[0]);
    default: return false;
  }
}

// The runner's hook: the event's callback, with the event's value or the one its test found.
void Fire(int fn, int value);
void FireEvent(Event& e, int value) { Fire(e.fn, value); }

// ---------------------------------------------------------------------------------------------------------------
// Building groups' records: lines, lists and tables, status-bar tiles
// ---------------------------------------------------------------------------------------------------------------

// A line of tubes (or walls) for a building group to keep standing, status-bar tiles. A
// straight line goes from end to end; a bent one along x, then along y from the corner, recording the corner twice.
void RecordLine(int gid, int x1, int y1, int x2, int y2, bool wall = false) {   // 0x11001634
  if (x1 != x2 && y1 != y2) {
    RecordLine(gid, x1, y1, x2, y1, wall);
    RecordLine(gid, x2, y1, x2, y2, wall);
    return;
  }
  const int dx = (x2 > x1) ? 1 : (x2 < x1) ? -1 : 0;
  const int dy = (y2 > y1) ? 1 : (y2 < y1) ? -1 : 0;
  int x = x1, y = y1;
  auto rec = [&] {
    if (wall) BuildingGroup(gid).RecordWall(S(x, y), MapID::Wall);
    else      BuildingGroup(gid).RecordTube(S(x, y));
  };
  rec();
  while (x != x2 || y != y2) {
    x += dx;
    y += dy;
    rec();
  }
}

// A table entry: a status-bar tile, a structure type, and its weapon (a Guard Post's turret).
struct Rec { int x, y; MapID type; MapID weapon; };
// A tube or wall line, status-bar tiles from end to end.
struct Line { int x1, y1, x2, y2; };

// Each building of a list (0x110018D6).
template <size_t N> void RecordList(int gid, const Rec (&list)[N]) {
  for (const Rec& b : list) RecordBuildingAt(gid, S(b.x, b.y), b.type, b.weapon);
}

// A DLL base table: structures, tube lines, wall lines and Guard Posts (count and pointer each).
struct Table {
  const Rec* structures; int nStructures;
  const Line* tubes; int nTubes;
  const Line* walls; int nWalls;
  const Rec* posts; int nPosts;
};
// 0x110017A9: a table's structures, then its tubes, walls and Guard Posts.
void RecordTable(int gid, const Table& t) {
  for (int i = 0; i < t.nStructures; ++i) RecordBuildingAt(gid, S(t.structures[i].x, t.structures[i].y), t.structures[i].type);
  for (int i = 0; i < t.nTubes; ++i) RecordLine(gid, t.tubes[i].x1, t.tubes[i].y1, t.tubes[i].x2, t.tubes[i].y2);
  for (int i = 0; i < t.nWalls; ++i) RecordLine(gid, t.walls[i].x1, t.walls[i].y1, t.walls[i].x2, t.walls[i].y2, true);
  for (int i = 0; i < t.nPosts; ++i) RecordBuildingAt(gid, S(t.posts[i].x, t.posts[i].y), MapID::GuardPost, t.posts[i].weapon);
}

using M = MapID;

// The DLL's tables (q03.dll), in status-bar tiles.
// Eden's main base, which its Builders keep standing (base part 1, and again when the group is rebuilt).
const Rec EDEN_BASE_S[] = {                                                    // 0x11014D40
  { 8, 20, M::CommandCenter }, { 49, 27, M::CommonOreMine }, { 19, 23, M::CommonOreSmelter }, { 4, 4, M::Tokamak },
  { 9, 23, M::StructureFactory }, { 8, 12, M::Residence }, { 11, 12, M::Agridome }, { 21, 18, M::CommonStorage },
  { 9, 4, M::Tokamak }, { 21, 15, M::Residence }, { 13, 22, M::Agridome }, { 13, 25, M::Residence } };
const Line EDEN_BASE_T[] = { { 8, 12, 21, 20 }, { 21, 20, 8, 12 }, { 8, 23, 21, 20 } };
const Line EDEN_BASE_W[] = { { 25, 39, 24, 38 }, { 19, 39, 22, 38 } };
const Rec EDEN_BASE_P[] = { { 84, 4, M::GuardPost, M::RailGun }, { 84, 12, M::GuardPost, M::RailGun },
                            { 45, 30, M::GuardPost, M::Laser } };
const Table EDEN_BASE = { EDEN_BASE_S, 12, EDEN_BASE_T, 3, EDEN_BASE_W, 2, EDEN_BASE_P, 3 };

// The five Laser Guard Posts round Eden's base (base part 2, 0x11014668; made with the start on Easy).
const int EDEN_POSTS[][2] = { { 22, 22 }, { 15, 24 }, { 23, 15 }, { 7, 14 }, { 14, 11 } };   // 0x11014D60

// Base part 2's plan: a Tokamak, an Advanced Lab, a Robot Command Center, a GORF and two tube lines.
const Rec EDEN_PLAN_S[] = { { 14, 4, M::Tokamak }, { 17, 15, M::AdvancedLab }, { 5, 20, M::RobotCommand },
                            { 13, 19, M::GORF } };                             // 0x11014DC0
const Line EDEN_PLAN_T[] = { { 25, 37, 19, 30 }, { 19, 37, 14, 37 } };
const Table EDEN_PLAN = { EDEN_PLAN_S, 4, EDEN_PLAN_T, 2, nullptr, 0, nullptr, 0 };

// Three Rail Gun posts, once Eden's Advanced Lab has worked 2200 ticks.
const Rec EDEN_RAILGUN_POSTS[] = { { 49, 30, M::GuardPost, M::RailGun }, { 13, 37, M::GuardPost, M::RailGun },
                                   { 4, 37, M::GuardPost, M::RailGun } };      // 0x11014AB8

// Eden's south base, rebuilt once Ply has neither Lynx nor Guard Posts (table 0x11014DA0).
const Rec EDEN_SOUTH_S[] = { { 5, 78, M::CommandCenter }, { 5, 81, M::CommonOreSmelter }, { 8, 88, M::CommonOreMine } };
const Rec EDEN_SOUTH_P[] = { { 8, 77, M::GuardPost, M::Laser }, { 5, 75, M::GuardPost, M::Laser },
                             { 21, 68, M::GuardPost, M::Laser }, { 8, 81, M::GuardPost, M::RailGun },
                             { 5, 84, M::GuardPost, M::Laser } };              // 0x11014DA0
const Table EDEN_SOUTH = { EDEN_SOUTH_S, 3, nullptr, 0, nullptr, 0, EDEN_SOUTH_P, 5 };

// Ply's base, part 2: Microwave posts, a Vehicle Factory, homes, a Tokamak, an Advanced Lab and storage.
const Rec PLY_LIST_1[] = {                                                     // 0x11014AF8
  { 13, 71, M::GuardPost, M::Microwave }, { 16, 74, M::GuardPost, M::Microwave }, { 9, 73, M::VehicleFactory },
  { 2, 77, M::GuardPost, M::Microwave }, { 10, 80, M::GuardPost, M::Microwave }, { 10, 83, M::Residence },
  { 5, 84, M::GuardPost, M::Microwave }, { 13, 74, M::Agridome }, { 5, 93, M::Tokamak }, { 13, 84, M::AdvancedLab },
  { 10, 86, M::CommonStorage }, { 16, 83, M::GuardPost, M::Microwave }, { 13, 87, M::GuardPost, M::Microwave } };
// Ply's tubes and wall (table 0x11014DE0), recorded after PLY_LIST_1.
const Line PLY_TABLE_T[] = { { 9, 73, 5, 78 }, { 10, 73, 11, 73 }, { 10, 81, 5, 78 }, { 7, 77, 7, 82 }, { 5, 84, 11, 84 } };
const Line PLY_TABLE_W[] = { { 3, 71, 3, 75 } };
const Table PLY_TABLE = { nullptr, 0, PLY_TABLE_T, 5, PLY_TABLE_W, 1, nullptr, 0 };     // 0x11014DE0
// Ply's base, part 5: RPG posts, a Nursery, a University, a Residence and an Agridome.
const Rec PLY_LIST_2[] = {                                                     // 0x11014C50
  { 13, 76, M::GuardPost, M::RPG }, { 5, 72, M::GuardPost, M::RPG }, { 3, 85, M::Nursery }, { 19, 85, M::University },
  { 16, 88, M::Residence }, { 19, 88, M::Agridome }, { 22, 87, M::GuardPost, M::RPG } };

// ---------------------------------------------------------------------------------------------------------------
// Victory conditions and the carry-over
// ---------------------------------------------------------------------------------------------------------------

/// A victory condition: logged when met (Objectives), and counted for CarryWon.
Trigger VictoryCounted(Trigger t, const char* text) {
  Trigger v = Victory(s.obj, t, text);
  if (s.nCarryWins < 32) s.carryWins[s.nCarryWins++] = v.GetID();
  return v;
}
/// Every victory condition still standing (its trigger still valid) has fired for the human player, and there is one.
bool CarryWon() {
  bool any = false;
  for (int i = 0; i < s.nCarryWins; ++i) {
    Trigger t(s.carryWins[i]);
    if (t.IsValid()) {
      if (!t.HasFired(HUMAN)) return false;
      any = true;
    }
  }
  return any;
}
// A kept trigger destroyed, if it still exists.
void DestroyTrigger(int& vc) {   // vc: id + 1
  if (vc == 0) return;
  Trigger t(vc - 1);
  if (t.IsValid()) t.Destroy();
}

// ---------------------------------------------------------------------------------------------------------------
// Eden's base and mining
// ---------------------------------------------------------------------------------------------------------------

// 0x11001FEC: of Eden's first two mines and smelters, the one with the smaller y is the northern.
// Mining 1 gets the northern pair and wants 4 trucks, Mining 2 the southern and 2. Eden's trucks split at DLL y 0x51.
void EdenMining() {                                                            // 0x11001FEC
  UnitList mines, smelters;
  Buildings(EDEN, MapID::CommonOreMine, mines);
  Buildings(EDEN, MapID::CommonOreSmelter, smelters);
  Unit m1 = mines.n > 0 ? mines[0] : Unit(), m2 = mines.n > 1 ? mines[1] : Unit();
  Unit s1 = smelters.n > 0 ? smelters[0] : Unit(), s2 = smelters.n > 1 ? smelters[1] : Unit();
  if (m1.IsValid() && m2.IsValid() && SY(m2) < SY(m1)) std::swap(m1, m2);
  if (s1.IsValid() && s2.IsValid() && SY(s2) < SY(s1)) std::swap(s1, s2);
  s.keep.mineN = m1.GetID(); s.keep.mineS = m2.GetID(); s.keep.smelterN = s1.GetID(); s.keep.smelterS = s2.GetID();
  if (m1.IsValid() && s1.IsValid()) {
    MiningGroup(s.g.mining1).Setup(m1, s1, DllRect(0x31, 0x16, 0x36, 0x18));
    ScGroup(s.g.mining1).SetTargCount(MapID::CargoTruck, MapID::None, 4);
  }
  if (m2.IsValid() && s2.IsValid()) {
    MiningGroup(s.g.mining2).Setup(m2, s2, DllRect(0x23, 0x52, 0x27, 0x56));
    ScGroup(s.g.mining2).SetTargCount(MapID::CargoTruck, MapID::None, 2);
  }
  UnitList trucks;
  Units(EDEN, MapID::CargoTruck, trucks);
  for (Unit t : trucks) {
    if (IY(t) < 0x51) Take(s.g.mining1, t.GetID()); else Take(s.g.mining2, t.GetID());
  }
}

// fight(player, rect): a new fight group, with its rectangle when one is given.
int Fight(int player0) { return NewFightGroup(player0); }
int Fight(int player0, const MapRect& r) { const int g = NewFightGroup(player0); FightGroup(g).SetRect(r); return g; }
// The group wants n of that unit, which its factory then builds.
void Targ(int gid, MapID type, MapID weapon, int n) { ScGroup(gid).SetTargCount(type, WeaponFor(type, weapon), n); }

// 0x11004A66: the computer players' groups, in the DLL's order (the game hands out the ids in it).
// The guards' and the outpost's sizes grow with the difficulty d.
void MakeGroups() {                                                            // 0x11004A66
  const int d = s.d;
  Groups& g = s.g;
  // The mining groups, Eden's truck park and the three building groups (one unused).
  g.mining1 = NewMiningGroup(EDEN);
  g.mining2 = NewMiningGroup(EDEN);
  g.mining3 = NewMiningGroup(EDEN);
  g.plyMining = NewMiningGroup(PLY);
  g.truckPark = Fight(EDEN, DllRect(0x2E, 7, 0x32, 9));
  g.builders = NewBuildingGroup(EDEN);
  Targ(g.builders, M::ConVec, M::None, 2);
  Targ(g.builders, M::Earthworker, M::None, 1);
  BuildingGroup(g.builders).SetRect(DllRect(0x25, 0x18, 0x2A, 0x1C));
  g.minerBuilder = NewBuildingGroup(EDEN);
  Targ(g.minerBuilder, M::ConVec, M::None, 1);
  BuildingGroup(g.minerBuilder).SetRect(DllRect(0x25, 0x18, 0x2A, 0x1C));
  g.plyBuilders = NewBuildingGroup(PLY);
  Targ(g.plyBuilders, M::ConVec, M::None, 1);
  Targ(g.plyBuilders, M::Earthworker, M::None, 1);
  BuildingGroup(g.plyBuilders).SetRect(DllRect(0x26, 0x4D, 0x2A, 0x50));
  g.unusedBuilders = NewBuildingGroup(EDEN);
  Targ(g.unusedBuilders, M::ConVec, M::None, 2);
  BuildingGroup(g.unusedBuilders).SetRect(DllRect(0x26, 0x4D, 0x2A, 0x50));
  // Ply's units sent here drive to the south-west corner and vanish there (ExitCheck).
  g.exit = Fight(PLY, DllRect(0x20, 100, 0x22, 0x66));
  // Eden's guards: the north one takes the Laser Lynx already there, as does the east one.
  g.northGuard = Fight(EDEN);
  TakeInRect(g.northGuard, DllRect(0x22, 8, 0x36, 0x18), EDEN, M::Lynx, M::Laser);
  Targ(g.northGuard, M::Lynx, M::Laser, d * 2 + 4);
  FightGroup(g.northGuard).DoGuardRect();
  FightGroup(g.northGuard).SetRect(DllRect(0x22, 8, 0x36, 0x18));
  FightGroup(g.northGuard).AddGuardedRect(DllRect(0x20, 0, 0x38, 0x1E));
  g.ridgeGuard = Fight(EDEN);
  Targ(g.ridgeGuard, M::Lynx, M::Laser, 4);
  FightGroup(g.ridgeGuard).DoGuardRect();
  FightGroup(g.ridgeGuard).SetRect(DllRect(0x24, 0x22, 0x33, 0x23));
  FightGroup(g.ridgeGuard).AddGuardedRect(DllRect(0x20, 0x23, 0x34, 0x26));
  g.eastGuard = Fight(EDEN);
  TakeInRect(g.eastGuard, DllRect(0x6E, 1, 0x73, 0xF), EDEN, M::Lynx, M::Laser);
  Targ(g.eastGuard, M::Lynx, M::Laser, d + 3);
  FightGroup(g.eastGuard).DoGuardRect();
  FightGroup(g.eastGuard).SetRect(DllRect(0x6E, 0, 0x71, 0xE));
  FightGroup(g.eastGuard).AddGuardedRect(DllRect(0x72, 0, 0x76, 0xE));
  // The south raiders prefer ConVecs; Staging gathers Eden's next wave; Attack takes it to Ply's base.
  g.southRaiders = Fight(EDEN);
  FightGroup(g.southRaiders).DoGuardRect();
  FightGroup(g.southRaiders).SetRect(DllRect(0x22, 0x4B, 0x27, 0x58));
  FightGroup(g.southRaiders).SetAttackType(M::ConVec);
  g.staging = Fight(EDEN);
  Targ(g.staging, M::Lynx, M::Laser, 10);
  FightGroup(g.staging).SetRect(DllRect(0x2F, 0x1D, 0x34, 0x20));
  g.attack = Fight(EDEN);
  FightGroup(g.attack).SetCombineFire();
  FightGroup(g.attack).SetAttackType(M::Lynx);
  FightGroup(g.attack).DoGuardRect();
  FightGroup(g.attack).SetRect(DllRect(0x22, 0x48, 0x2B, 0x56));
  FightGroup(g.attack).AddGuardedRect(DllRect(0x20, 0x44, 0x32, 0x61));
  // Two groups that never get units.
  g.unusedA = Fight(EDEN, DllRect(0x2A, 0x51, 0x2F, 0x57));
  g.unusedB = Fight(EDEN, DllRect(0x21, 0x46, 0x2F, 0x4A));
  // Eden's outpost: takes its Laser Lynx and guards three rectangles; Rail Gun Lynx only above Easy.
  g.outpost = Fight(EDEN);
  TakeInRect(g.outpost, DllRect(0x50, 0x26, 0x54, 0x29), EDEN, M::Lynx, M::Laser);
  FightGroup(g.outpost).SetRect(DllRect(0x50, 0x26, 0x54, 0x2A));
  FightGroup(g.outpost).AddGuardedRect(DllRect(0x52, 0x2B, 0x5A, 0x31));
  FightGroup(g.outpost).AddGuardedRect(DllRect(0x55, 0x30, 0x59, 0x33));
  FightGroup(g.outpost).AddGuardedRect(DllRect(0x49, 0x22, 0x50, 0x2C));
  Targ(g.outpost, M::Lynx, M::Laser, d + 2);
  Targ(g.outpost, M::Lynx, M::RailGun, d);
  // The scout patrol's route (0x1101C0D0), DLL tiles.
  g.scoutPatrol = Fight(EDEN);
  {
    static const int pts[][2] = { { 0x36, 0x28 }, { 0x4B, 0x5C }, { 0x4D, 0x3A }, { 0x63, 7 }, { 0x85, 0x13 },
                                  { 0x84, 0x45 }, { 0x6E, 0x40 }, { 0x79, 0x12 }, { 0x53, 0x2A }, { 0x58, 0xE },
                                  { 0x49, 0x1D } };
    Location route[11];
    for (int i = 0; i < 11; ++i) route[i] = P(pts[i][0], pts[i][1]);
    SetPatrol(g.scoutPatrol, route, 11);
  }
  // Ply's Guard: its arriving column. It guards the south and prefers Guard Posts.
  g.deadCode = Fight(EDEN, DllRect(0x20, 0x47, 0x29, 0x5A));
  g.plyGuard = Fight(PLY);
  FightGroup(g.plyGuard).DoGuardRect();
  FightGroup(g.plyGuard).SetRect(DllRect(0x22, 0x4C, 0x25, 0x55));
  FightGroup(g.plyGuard).AddGuardedRect(DllRect(0x20, 0x47, 0x29, 0x5A));
  FightGroup(g.plyGuard).SetCombineFire();
  FightGroup(g.plyGuard).SetAttackType(M::GuardPost);
  // Ply's four defence groups and the escort, set up by its base parts and the defection.
  g.defenceA = Fight(PLY);
  g.defenceB = Fight(PLY);
  g.defenceC = Fight(PLY);
  g.defenceD = Fight(PLY);
  g.escort = Fight(PLY);
  g.plyUnused = Fight(PLY);
  FightGroup(g.plyUnused).DoGuardRect();
  FightGroup(g.plyUnused).SetRect(DllRect(0x2A, 0x14, 0x36, 0x1C));
  FightGroup(g.plyUnused).AddGuardedRect(DllRect(0x25, 9, 0x2B, 0x14));
  FightGroup(g.plyUnused).SetCombineFire();
  // Eden's Factory group: its Vehicle Factory builds for each group recorded here, by priority.
  g.factory = NewBuildingGroup(EDEN);
  BuildingGroup f(g.factory);
  f.RecordVehReinforceGroup(ScGroup(g.mining1), 600);
  f.RecordVehReinforceGroup(ScGroup(g.mining2), 900);
  f.RecordVehReinforceGroup(ScGroup(g.northGuard), 800);
  f.RecordVehReinforceGroup(ScGroup(g.ridgeGuard), 500);
  f.RecordVehReinforceGroup(ScGroup(g.eastGuard), 200);
  f.RecordVehReinforceGroup(ScGroup(g.builders), 400);
  f.RecordVehReinforceGroup(ScGroup(g.outpost), 50);
  // Ply's Factory group (it takes Ply's Vehicle Factory in part 3), and the Evac group: one Evac Transport.
  g.plyFactory = NewBuildingGroup(PLY);
  g.evac = Fight(PLY);
  Targ(g.evac, M::EvacuationTransport, M::None, 1);
  FightGroup(g.evac).SetRect(DllRect(0x27, 0x51, 0x2B, 0x53));
  EdenMining();
}

// 2200 ticks after Eden's Advanced Lab works, Staging wants Rail Gun Lynx too, and the Builders
// record three Rail Gun posts.
void AdvancedLabWorks() {                                                      // 0x110022AB
  ScGroup(s.g.staging).ClearTargCount();
  Targ(s.g.staging, M::Lynx, M::Laser, 7);
  Targ(s.g.staging, M::Lynx, M::RailGun, 4);
  RecordList(s.g.builders, EDEN_RAILGUN_POSTS);
}

// Eden's base plan, part 2. A Nursery, a University, a Vehicle Factory (its output to the Factory
// group), storage, the five Laser posts and EDEN_PLAN; then the wait for a working Advanced Lab (> 0).
void BasePart2() {                                                             // 0x110021C8
  const int b = s.g.builders;
  RecordBuildingAt(b, P(0x31, 0x12), M::Nursery);
  RecordBuildingAt(b, P(0x2A, 0xE), M::University);
  if (s.g.factory >= 0) BuildingGroup(b).RecordBuilding(P(0x32, 0x1A), M::VehicleFactory, M::None, ScGroup(s.g.factory));
  RecordBuildingAt(b, P(0x2D, 0xD), M::CommonStorage);
  for (const auto& p : EDEN_POSTS) RecordBuildingAt(b, S(p[0], p[1]), M::GuardPost, M::Laser);
  RecordTable(b, EDEN_PLAN);
  WorkingEvent(EDEN, M::AdvancedLab, 0, 4, F_ADV_LAB_LATER);                   // 0x11002292
}

// Eden's base plan, part 1. The Builders take Eden's ConVecs and Structure Factory and record EDEN_BASE
// and a Standard Lab. On Easy the posts and the Lab stand from the start, so part 2 follows at once; otherwise it
// waits for a working Standard Lab. Then a wall line.
void BasePart1() {                                                             // 0x110022F0
  UnitList convecs;
  Units(EDEN, M::ConVec, convecs);
  for (Unit v : convecs) Take(s.g.builders, v.GetID());
  s.keep.edenSf = FirstBuilding(EDEN, M::StructureFactory).GetID();            // 0x1101C044
  if (s.keep.edenSf) Take(s.g.builders, s.keep.edenSf);
  RecordTable(s.g.builders, EDEN_BASE);
  RecordBuildingAt(s.g.builders, P(0x30, 0xB), M::StandardLab);
  if (s.d != 0) WorkingEvent(EDEN, M::StandardLab, 0, 4, F_BASE_PART_2);
  else          BasePart2();
  // DLL tiles written as status-bar ones (x - 31, y + 1).
  RecordLine(s.g.builders, 0x2D - 31, 0x26 + 1, 0x21 - 31, 0x24 + 1, true);
}

// ---------------------------------------------------------------------------------------------------------------
// Ply's base
// ---------------------------------------------------------------------------------------------------------------

// Ply's Factory reinforces the Builders at 200. Parts 3 and 5 both record it, so it's counted, and PlySettles takes
// every record off before the group goes (not in the DLL).
void RecordPlyBuilders() {
  Reinforce(s.g.plyFactory, s.g.plyBuilders, 200);
  s.plyBuildersRecords += 1;
}

// Ply's base, part 5 (4200 ticks after part 4): Ply gets tech 5602, its defences want Microwave and RPG Lynx
// (Defence D guards a rectangle, but nothing reinforces it), and the Builders record PLY_LIST_2.
void PlyPart5() {                                                              // 0x11003CD5
  MarkResearchChecked(PLY, 5602);
  auto wants = [](int grp, int mw, int rpg) {
    ScGroup(grp).ClearTargCount();
    Targ(grp, M::Lynx, M::Microwave, mw);
    Targ(grp, M::Lynx, M::RPG, rpg);
  };
  wants(s.g.defenceA, 2, 1);
  wants(s.g.defenceB, 3, 2);
  wants(s.g.defenceC, 2, 1);
  FightGroup(s.g.defenceD).DoGuardRect();
  FightGroup(s.g.defenceD).SetRect(DllRect(0x2A, 0x54, 0x2F, 0x58));
  FightGroup(s.g.defenceD).AddGuardedRect(DllRect(0x23, 0x4A, 0x38, 0x57));
  Targ(s.g.defenceD, M::Lynx, M::Microwave, 2);
  Targ(s.g.defenceD, M::Lynx, M::RPG, 1);
  RecordPlyBuilders();
  RecordList(s.g.plyBuilders, PLY_LIST_2);
}

// Below.
void DefectorsStart();

// Ply's base, part 4: Ply has a working Advanced Lab. A tube and two walls; Eden's Outpost reinforced at 500
// instead of 50; part 5 in 4200 ticks; the defectors start.
void PlyPart4() {                                                              // 0x11003C21
  Cancel(s.ev.part4);
  s.ev.part4 = 0;
  RecordLine(s.g.plyBuilders, 0x30 - 31, 0x54 + 1, 0x2F - 31, 0x55 + 1);
  RecordLine(s.g.plyBuilders, 0x32 - 31, 0x50 + 1, 0x34 - 31, 0x52 + 1, true);
  RecordLine(s.g.plyBuilders, 0x35 - 31, 0x54 + 1, 0x37 - 31, 0x54 + 1, true);
  Unrecord(s.g.factory, s.g.outpost);
  Reinforce(s.g.factory, s.g.outpost, 500);
  Once(4200, 4200, F_PLY_PART_5);
  DefectorsStart();
}

// Ply's base, part 3: Ply has a working Vehicle Factory. Ply's Factory group takes it and reinforces the Builders, the
// defences and the mining; part 4 waits for a working Advanced Lab.
void PlyPart3() {                                                              // 0x11003B26
  Cancel(s.ev.part3);
  s.ev.part3 = 0;
  const Unit vf = FirstBuilding(PLY, M::VehicleFactory);
  if (vf.IsValid()) Take(s.g.plyFactory, vf.GetID());
  RecordPlyBuilders();
  Reinforce(s.g.plyFactory, s.g.defenceA, 500);
  Reinforce(s.g.plyFactory, s.g.defenceB, 1200);
  Reinforce(s.g.plyFactory, s.g.defenceC, 800);
  Reinforce(s.g.plyFactory, s.g.plyMining, 300);
  Targ(s.g.defenceA, M::Lynx, M::Microwave, 2);
  Targ(s.g.defenceB, M::Lynx, M::Microwave, 4);
  Targ(s.g.defenceC, M::Lynx, M::Microwave, 2);
  Cancel(s.ev.part4);
  s.ev.part4 = WorkingEvent(PLY, M::AdvancedLab, 0, 4, F_PLY_PART_4);
}

// A live unit leaves Ply's Builders for the Exit group, which drives it off the map.
void ToExit(int& uid) {                                // 0x11003A0B, 0x11003A58, 0x110035D1
  if (KeptLive(uid)) {
    RemoveFrom(s.g.plyBuilders, uid);
    Take(s.g.exit, uid);
  }
}

// Ply's base, part 2: Ply has a working Structure Factory. The Builders take it and record PLY_LIST_1, a wall and
// PLY_TABLE; Defences A-C get new rectangles; the kit ConVecs leave; after tick 50,000 a spare ConVec comes; part 3
// waits for a working Vehicle Factory; Eden's Mining 1 wants 5 trucks.
void PlyPart2() {                                                              // 0x11003880
  const Unit sf = FirstBuilding(PLY, M::StructureFactory);
  if (sf.IsValid()) Take(s.g.plyBuilders, sf.GetID());
  RecordList(s.g.plyBuilders, PLY_LIST_1);
  RecordLine(s.g.plyBuilders, 0x29 - 31, 0x43 + 1, 0x2F - 31, 0x47 + 1, true);
  RecordTable(s.g.plyBuilders, PLY_TABLE);
  // A defence group's new post: its guarded rectangles cleared, a new rectangle, new guarded ones.
  auto guard = [](int grp, const MapRect& rect, std::initializer_list<MapRect> guarded) {
    FightGroup(grp).ClearGuardedRects();
    FightGroup(grp).DoGuardRect();
    FightGroup(grp).SetRect(rect);
    for (const MapRect& r : guarded) FightGroup(grp).AddGuardedRect(r);
  };
  guard(s.g.defenceA, DllRect(0x22, 0x4B, 0x2C, 0x53), { DllRect(0x20, 0x46, 0x2E, 0x58), DllRect(0x2A, 0x41, 0x31, 0x46),
                                                    DllRect(0x20, 0x59, 0x27, 100) });
  guard(s.g.defenceB, DllRect(0x2D, 0x44, 0x32, 0x48), { DllRect(0x22, 0x46, 0x2F, 0x54) });
  guard(s.g.defenceC, DllRect(0x20, 0x44, 0x23, 0x4A), { DllRect(0x20, 0x44, 0x2E, 0x53) });
  ToExit(s.keep.smelterConvec);
  ToExit(s.keep.tokamakConvec);
  if (Game::Tick() > 50000 && Count(PLY, M::ConVec) < 2) {
    const int convec = MakeId(M::ConVec, PLY, P(0x20, 0x5E), 0);
    Take(s.g.plyBuilders, convec);
  }
  Cancel(s.ev.part3);
  s.ev.part3 = WorkingEvent(PLY, M::VehicleFactory, 0, 4, F_PLY_PART_3);
  Targ(s.g.mining1, M::CargoTruck, M::None, 5);
}

// Ply's first mine and smelter for its mining group, which wants 2 trucks.
void PlyMining() {                                                             // 0x11002BE0
  const Unit mine = FirstBuilding(PLY, M::CommonOreMine);
  const Unit smelter = FirstBuilding(PLY, M::CommonOreSmelter);
  if (mine.IsValid() && smelter.IsValid()) {
    MiningGroup(s.g.plyMining).Setup(mine, smelter, DllRect(0x23, 0x52, 0x27, 0x56));
    Targ(s.g.plyMining, M::CargoTruck, M::None, 2);
  }
}

// Ply's base, part 1: Ply has a smelter. A Structure Factory kit ConVec if it has no factory; a Tokamak kit ConVec
// if no Tokamak has 800 damage or less (it dismantles what stands on the spot first); trucks; two Lynx for Defence B;
// part 2 waits for a working Structure Factory. With value 1 (the count event below) it only hands the Tokamak ConVec
// on.
void PlyPart1(int value) {                                                     // 0x11003503
  if (value == 1) {
    if (AliveAs(s.keep.tokamakConvec)) Take(s.g.plyBuilders, s.keep.tokamakConvec);
    return;
  }
  const int trucks = Count(PLY, M::CargoTruck);
  int tokamaks = 0;
  // The Tokamak's damage: its type's MaxHP less the hit points it has left.
  for (Unit t : PlayerBuildingEnum(PLY, M::Tokamak)) if (MaxHP(t) - (t.GetMaxHitpoints() - t.GetDamage()) <= 800) ++tokamaks;
  // Each kit ConVec is made with its kit, as the DLL makes it (CreateUnit's cargo: 0x2F, 0x3A, 0x36, 0x1C). An
  // empty ConVec given the kit afterwards (SetCargo) holds another value in the kit's upper half (0x00FF, not
  // the game's 0x7FFF), and the building it puts up keeps part of it: Ply's base was made with 0 at +0x24
  // where the original's has 127, and Eden's Lynx then chose other targets (fed, Normal, tick 22,019).
  if (Count(PLY, M::StructureFactory) == 0) {
    ToExit(s.keep.sfConvec);
    s.keep.sfConvec = MakeId(M::ConVec, PLY, P(0x20, 0x5F), 0, M::StructureFactory);  // 0x1101C03C, with its kit
    RecordBuildingAt(s.g.plyBuilders, P(0x29, 0x4C), M::StructureFactory);
  }
  if (!KeptLive(s.keep.sfConvec)) s.keep.sfConvec = MakeId(M::ConVec, PLY, P(0x20, 0x5F), 0);   // 0x1100365F
  Take(s.g.plyBuilders, s.keep.sfConvec);
  if (tokamaks == 0) {
    if (KeptLive(s.keep.tokamakConvec)) Take(s.g.exit, s.keep.tokamakConvec);  // 0x110036D2
    s.keep.tokamakConvec = MakeId(M::ConVec, PLY, P(0x20, 0x60), 0, M::Tokamak);       // 0x1101C040, with its kit
    Unit tc(s.keep.tokamakConvec);
    RecordBuildingAt(s.g.plyBuilders, P(0x24, 0x5F), M::Tokamak);
    const Unit there = OnTile(0x24, 0x5F);
    if (!there.IsValid()) {
      IUnitBuild(tc, 0x24 + 1, 0x5F + 1, 2, 2);  // IUnit::Build(0x24, 0x5F), a Tokamak kit (2 x 2): corner (0x25, 0x60)
      Take(s.g.plyBuilders, s.keep.tokamakConvec);
    } else {
      if (tc.IsLive() && there.IsValid()) tc.DoDismantle(there);
      // Once Ply has no Tokamak left: part 1 again with value 1.
      CountEvent(PLY, M::Tokamak, 0, 0, F_PLY_PART_1, 1);
    }
  }
  // Up to two trucks in all, at (0x20, 0x5C + n) facing North (6); the Lynx below face North-East (7).
  for (int n = trucks; n <= 1; ++n) Take(s.g.plyMining, MakeId(M::CargoTruck, PLY, P(0x20, 0x5C + n), 6));
  PlyMining();
  Targ(s.g.plyMining, M::CargoTruck, M::None, 3);
  for (int i = 0; i < 2; ++i) Take(s.g.defenceB, MakeId(M::Lynx, PLY, P(0x1F, 0x5C), 7, M::Microwave));
  FightGroup(s.g.defenceB).DoGuardRect();
  FightGroup(s.g.defenceB).SetRect(DllRect(0x2B, 0x4C, 0x2F, 0x4E));
  FightGroup(s.g.defenceB).AddGuardedRect(DllRect(0x22, 0x46, 0x2F, 0x4C));
  FightGroup(s.g.defenceB).AddGuardedRect(DllRect(0x33, 0x42, 0x35, 0x44));
  WorkingEvent(PLY, M::StructureFactory, 0, 4, F_PLY_PART_2);
}

// The DLL's LocationEnumerator::GetNext into a kept Unit: the first unit of any player the
// enumerator gives on the tile, which finds a structure on any tile of its footprint and a vehicle on its own tile.
// With nothing there the slot keeps what it held, as GetNext leaves the Unit as it was.
void FirstAt(int& slot, int x, int y) {
  for (Unit v : LocationEnumerator(Location(x, y))) {
    slot = v.GetID();
    return;
  }
}

// 0x11002B0D: Eden's third mining group at the new mine (0x65, 6) and smelter (0x37, 0xA), each time the
// repeating tile event fires. As the DLL's: the first unit on each tile, whatever it is (q03 fed, Hard, tick 46,711:
// a Cargo Truck on the mine's tile, so the group is set up with the truck as its mine and its loaded trucks dump
// their ore), kept from the last call when the tile is empty, and tested by id alone. Not as the DLL's: it isn't set
// up with anything but a smelter as the smelter, as with a vehicle there the game faults once a truck brings ore
// (FindAssociatedSmelter, 0x429F40). The trucks are counted by the game's classification, as the DLL counts them.
void Mining3() {                                                               // 0x11002B0D
  FirstAt(s.keep.mine3, 0x65, 6);                                              // 0x11002B35
  FirstAt(s.keep.smelter3, 0x37, 0xA);                                         // 0x11002B5B
  if (s.keep.mine3 > 0 && s.keep.smelter3 > 0) {
    const Unit mine(s.keep.mine3), smelter(s.keep.smelter3);
    if (smelter.GetType() == M::CommonOreSmelter)
      MiningGroup(s.g.mining3).Setup(mine, smelter, DllRect(0x37, 8, 0x3B, 0xC));   // 0x11002B93
    Targ(s.g.mining3, M::CargoTruck, M::None, 4);
    Reinforce(s.g.factory, s.g.mining3, 1200);
    if (ScGroup(s.g.mining3).UnitCount(UnitClassification::CargoTruck) < 3)    // 0x11002BC1
      MoveUnits(s.g.truckPark, s.g.mining3);
  }
}

// Ply settles (0x1100301D): once Eden's south base is gone, and 2000 ticks after Eden's attacks stop. Ply's Guard
// joins Defence A; the Builders group is rebuilt; Ply gets a mine, a smelter and a Command Center as needed; part 1
// waits for a smelter; Eden plans a new mine at (0x65, 6) while it has fewer than two mines or smelters.
void PlySettles() {                                                            // 0x1100301D
  const int miners = Count(PLY, M::RoboMiner);
  const bool hasCc = Count(PLY, M::CommandCenter) > 0;
  const bool hasSmelter = Count(PLY, M::CommonOreSmelter) > 0;
  Cancel(s.ev.refill);
  s.ev.refill = 0;
  Cancel(s.ev.empty);
  s.ev.empty = 0;
  MoveUnits(s.g.plyGuard, s.g.defenceA);
  FightGroup(s.g.defenceA).DoGuardRect();
  FightGroup(s.g.defenceA).SetRect(DllRect(0x30, 0x51, 0x33, 0x58));
  FightGroup(s.g.defenceA).AddGuardedRect(DllRect(0x33, 0x4B, 0x38, 0x57));
  FightGroup(s.g.defenceA).AddGuardedRect(DllRect(0x1F, 0x43, 0x33, 0x53));
  // Every record of the old Builders goes, not one: the DLL's one UnRecordVehGroup left the other pointing at the
  // destroyed group, which faults the game (findings/CRASH-LEADS.md 13).
  for (int i = 0; i < (std::max)(s.plyBuildersRecords, 1); ++i) Unrecord(s.g.plyFactory, s.g.plyBuilders);
  s.plyBuildersRecords = 0;
  const int nb = NewBuildingGroup(PLY);
  Targ(nb, M::ConVec, M::None, 1);
  Targ(nb, M::Earthworker, M::None, 1);
  BuildingGroup(nb).SetRect(DllRect(0x26, 0x4D, 0x2A, 0x53));
  MoveUnits(s.g.plyBuilders, nb);
  DestroyGroup(s.g.plyBuilders);
  s.g.plyBuilders = nb;
  TakeInRect(s.g.plyBuilders, DllRect(0x20, 0, 0x50, 0x7F), PLY, M::ConVec);
  Unit mine = FirstBuilding(PLY, M::CommonOreMine);
  // A mine with more than 800 damage is destroyed.
  if (mine.IsValid() && mine.GetDamage() > 800) {
    if (mine.IsLive()) mine.DoDeath();
    mine = Unit();
  }
  // No mine and no Robo-Miner: one comes at the west edge and deploys a mine at (0x27, 0x57).
  if (miners == 0 && !mine.IsValid()) {
    Unit m = MakeAt(M::RoboMiner, PLY, P(0x1F, 0x5E), 0);
    SetLights(m, true);
    IUnitBuild(m, 0x27, 0x57, 0, 0);                                            // IUnit::Build(0x27, 0x57)
  }
  // A ConVec with a kit comes for each missing smelter or Command Center; the old kit ConVec leaves first.
  if (!hasSmelter) {
    if (KeptLive(s.keep.smelterConvec)) Take(s.g.exit, s.keep.smelterConvec);  // 0x110032AA
    s.keep.smelterConvec = MakeId(M::ConVec, PLY, P(0x20, 0x5C), 0, M::CommonOreSmelter);  // 0x1101C038, with its kit
    RecordBuildingAt(s.g.plyBuilders, P(0x24, 0x50), M::CommonOreSmelter);
    Take(s.g.plyBuilders, s.keep.smelterConvec);
  }
  if (!hasCc) {
    if (KeptLive(s.keep.ccConvec)) {                     // 0x11003327
      RemoveFrom(s.g.plyBuilders, s.keep.ccConvec);
      Take(s.g.exit, s.keep.ccConvec);
    }
    s.keep.ccConvec = MakeId(M::ConVec, PLY, P(0x20, 0x60), 0, M::CommandCenter);     // 0x1101C034, with its kit
    RecordBuildingAt(s.g.plyBuilders, P(0x24, 0x4D), M::CommandCenter);
  }
  if (!KeptLive(s.keep.ccConvec)) s.keep.ccConvec = MakeId(M::ConVec, PLY, P(0x20, 0x60), 0);   // 0x110033AD
  Take(s.g.plyBuilders, s.keep.ccConvec);
  CountEvent(PLY, M::CommonOreSmelter, 0, 4, F_PLY_PART_1);
  Targ(s.g.minerBuilder, M::RoboMiner, M::None, 1);
  // 0x7FFF: the top priority, so Eden's Factory builds the Robo-Miner first.
  Reinforce(s.g.factory, s.g.minerBuilder, 0x7FFF);
  if (Count(EDEN, M::CommonOreMine) < 2 || Count(EDEN, M::CommonOreSmelter) < 2) {
    RecordBuildingAt(s.g.minerBuilder, P(0x65, 6), M::CommonOreMine);
    RecordBuildingAt(s.g.builders, P(0x37, 10), M::CommonOreSmelter);
    RecordBuildingAt(s.g.builders, P(0x65, 3), M::GuardPost, M::Laser);
    RecordBuildingAt(s.g.builders, P(0x65, 9), M::GuardPost, M::Laser);
    RecordBuildingAt(s.g.builders, P(0x22, 0x1A), M::Tokamak);
    // Repeating: it reruns Mining 3's setup on every pass while something stands there, as the DLL's.
    TileEvent(false, EDEN, 0x65, 6, F_MINING_3);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// Plymouth arrives, and Eden attacks
// ---------------------------------------------------------------------------------------------------------------

// refill (0x11002F76): Ply's Guard is down to half. 1 + arrivals Microwave Lynx and an RPG Lynx at the west edge
// (x 0x1F, one column off the map), and the check is made again.
void Refill() {                                                                // 0x11002F76
  for (int i = 0; i < 1 + s.arrivals; ++i) Take(s.g.plyGuard, MakeId(M::Lynx, PLY, P(0x1F, 0x61), 7, M::Microwave));
  Take(s.g.plyGuard, MakeId(M::Lynx, PLY, P(0x1F, 0x63), 6, M::RPG));
  Cancel(s.ev.refill);
  s.ev.refill = LossEvent(s.g.plyGuard, 3, F_REFILL);
}

// The South raiders take Eden's Laser Lynx in the south.
void RaidersTake() { TakeInRect(s.g.southRaiders, DllRect(0x20, 0x3D, 0x42, 0x59), EDEN, M::Lynx, M::Laser); }   // 0x11003FA7

// arrive (0x11002CFE): Ply's column comes at the west edge, at tick 12,000 and again once Eden has beaten it
// (k: the arrival count). The first time Mining 2 stops; from the second, Eden's Builders group is rebuilt.
void Arrive() {                                                                // 0x11002CFE
  if (s.ev.again) {
    Cancel(s.ev.again);
    s.ev.again = 0;
  }
  s.arrivals += 1;
  const int k = s.arrivals;
  for (int i = 0; i < 4 + 2 * k; ++i) Take(s.g.plyGuard, MakeId(M::Lynx, PLY, P(0x1F, 0x61), 7, M::Microwave));
  for (int i = 0; i < 2; ++i) Take(s.g.plyGuard, MakeId(M::Lynx, PLY, P(0x1F, 0x63), 6, M::RPG));
  s.ev.empty = EmptyAreaEvent(false, EDEN, DllRect(0x1F, 0x47, 0x2E, 100), F_PLY_SETTLES);
  if (k == 1) {
    Unrecord(s.g.factory, s.g.mining2);
    Targ(s.g.mining2, M::CargoTruck, M::None, 0);
    MoveUnits(s.g.mining2, s.g.truckPark);
  }
  s.ev.refill = LossEvent(s.g.plyGuard, 3, F_REFILL);
  Reinforce(s.g.factory, s.g.staging, 8000);
  // One time in three; the draw comes here, in the DLL's order.
  if (Rand(3) == 0) Once(400, 400, F_RAIDERS_TAKE);
  if (k > 1) {
    // A new group takes the Builders' units; the old one is disabled and destroyed.
    ScGroup(s.g.builders).ClearTargCount();
    Unrecord(s.g.factory, s.g.builders);
    const int nb = NewBuildingGroup(EDEN);
    MoveUnits(s.g.builders, nb);
    ScGroup(s.g.builders).Disable();
    DestroyGroup(s.g.builders);
    Targ(nb, M::ConVec, M::None, 2);
    Targ(nb, M::Earthworker, M::None, 1);
    BuildingGroup(nb).SetRect(DllRect(0x25, 0x18, 0x2A, 0x1C));
    s.g.builders = nb;
    RecordTable(s.g.builders, EDEN_BASE);
    BasePart2();
    RecordLine(s.g.builders, 0x2D - 31, 0x26 + 1, 0x21 - 31, 0x24 + 1, true);
    Reinforce(s.g.factory, s.g.builders, 400);
  }
}

// The salvage tick (0x110040E2, every 200 once switched on): while the truck and the GORF live, a truck that hasn't
// moved since the last check and isn't carrying rubble salvages the area south of Eden's base for the GORF.
void SalvageTick() {                                                           // 0x110040E2
  // The DLL's truck > 0 && IsLive(truck) && GORF > 0 && IsLive(GORF), each IsLive clearing its slot.
  if (!(KeptLive(s.keep.salvageTruck) && KeptLive(s.keep.gorf))) return;   // 0x1100402D, 0x11004048
  Unit t(s.keep.salvageTruck);
  if (s.salvageAt[0] == IX(t) && s.salvageAt[1] == IY(t) && t.GetTruckCargo().cargoType != CargoType::CommonRubble) {
    const Unit gorf(s.keep.gorf);
    if (t.IsLive() && gorf.IsValid()) t.DoSalvage(DllRect(0x20, 0x40, 0x36, 0x60), gorf);
  }
  s.salvageAt[0] = IX(t);
  s.salvageAt[1] = IY(t);
}

// salvage (0x11003FE2): with a live GORF, Mining 1's first empty, live truck not on (0x4F, 0x1A) leaves the group
// and stops, and the salvage tick is switched on. Without a truck or GORF it tries again in 500.
void Salvage() {                                                               // 0x11003FE2
  s.keep.gorf = FirstBuilding(EDEN, M::GORF).GetID();
  if (KeptLive(s.keep.gorf)) {                                                // 0x1100411F
    if (!s.keep.salvageTruck) {
      UnitList l;
      GroupUnits(s.g.mining1, l);
      for (Unit v : l) {
        // cargo type 0: empty
        if (v.GetType() == M::CargoTruck && int(v.GetTruckCargo().cargoType) == 0 && v.IsLive() &&
            !(IX(v) == 0x4F && IY(v) == 0x1A)) {
          RemoveFrom(s.g.mining1, v.GetID());
          s.keep.salvageTruck = v.GetID();
          if (v.IsLive()) v.DoStop();
          break;
        }
      }
    }
    if (s.keep.salvageTruck) {
      if (Event* e = s.events.Find(s.ev.salvage)) e->active = 1;
      SalvageTick();
      return;
    }
  }
  Once(500, 500, F_SALVAGE);
}

// Ply has lost its mine. Without Lynx, Staging joins the attack and isn't reinforced any more;
// otherwise Eden's Factory reinforces Staging at 8000.
void PlyMineLost() {                                                           // 0x110043C0
  if (Count(PLY, M::Lynx) < 1) {
    MoveUnits(s.g.staging, s.g.attack);
    Unrecord(s.g.factory, s.g.staging);
    return;
  }
  Reinforce(s.g.factory, s.g.staging, 8000);
}

// Ply has no Lynx left. With no Guard Post either, Staging joins the attack, the Builders rebuild the
// south base and the salvage starts in 500. Ply arrives again in 3000-5000 unless that's already pending.
void PlyLynxGone() {                                                           // 0x11004240
  if (Count(PLY, M::GuardPost) == 0) {
    Unrecord(s.g.factory, s.g.staging);
    MoveUnits(s.g.staging, s.g.attack);
    RecordTable(s.g.builders, EDEN_SOUTH);
    Once(500, 500, F_SALVAGE);
  }
  if (!s.ev.again) s.ev.again = Once(3000, 5000, F_ARRIVE);
}

// A scout raid in (3 - d) * 1000 to twice that.
void RaidLater() {                                                             // 0x11004564
  const int t = (3 - s.d) * 1000;
  Once(t, t * 2, F_SCOUT_RAID);
}

// The Scouts join the patrol. Below Hard, until the human player has tech 3408, again once Staging has 2
// or more. Otherwise the raid counter rises (at most 5); Staging wants min(counter, 3) Laser Lynx, plus counter - 3
// Rail Gun Lynx once the human player has tech 3851 (without it the counter falls back to 3); they join the patrol.
void ScoutRaid() {                                                             // 0x1100440C
  MoveUnits(s.g.staging, s.g.scoutPatrol, M::Scout);
  if (s.d != 2 && !HasTechChecked(HUMAN, 3408)) {
    GroupCountEvent(s.g.staging, 2, 2, F_RAID_LATER);
    return;
  }
  s.raids += 1;
  if (s.raids > 3) {
    // The DLL calls ClearPatrolMode here; the mission does a DoGuardRect in its place.
    FightGroup(s.g.scoutPatrol).DoGuardRect();
    FightGroup(s.g.scoutPatrol).SetAttackType(M::GuardPost);
    FightGroup(s.g.scoutPatrol).SetRect(DllRect(0x6E, 0x28, 0x8C, 0x50));
  }
  if (s.raids > 5) s.raids = 5;
  ScGroup(s.g.staging).ClearTargCount();
  Targ(s.g.staging, M::Lynx, M::RailGun, 0);
  Targ(s.g.staging, M::Lynx, M::Laser, 0);
  int laser = s.raids;
  if (s.raids > 3) {
    if (!HasTechChecked(HUMAN, 3851)) s.raids = 3;
    else Targ(s.g.staging, M::Lynx, M::RailGun, s.raids - 3);
    laser = (std::min)(s.raids, 3);
  }
  Targ(s.g.staging, M::Lynx, M::Laser, laser);
  MoveUnits(s.g.staging, s.g.scoutPatrol);
  GroupCountEvent(s.g.staging, s.raids, 2, F_RAID_LATER);
}

// Eden's attack manager (every 100 from the dispatcher while attacksOn): a wave goes when Staging outnumbers Ply's
// Guard Posts and Lynx, or has grown past the last wave (at least 5). After tick 50,000, or a wave above 9, the attacks
// stop: Ply settles again in 2000, and Staging wants 2 Scouts for the raids.
void AttackManager() {                                                         // 0x11003E3C
  if (!GroupValid(s.g.staging)) return;
  const int n = GroupCount(s.g.staging);
  if (Count(PLY, M::GuardPost) + Count(PLY, M::Lynx) < n) {
    s.waveSize = n;
  } else {
    if (n <= s.waveSize) return;
    s.waveSize += 1;
  }
  if (s.waveSize < 5) s.waveSize = 5;
  s.waves += 1;
  // The first wave only.
  if (s.waves < 2) Once(900, 900, F_RAIDERS_TAKE);
  MoveUnits(s.g.staging, s.g.attack);
  // These one-shot events are added again on every wave, as the DLL's (probably a slip).
  if (FirstBuilding(PLY, M::CommonOreMine).IsValid()) CountEvent(PLY, M::CommonOreMine, 0, 0, F_PLY_MINE_LOST);
  CountEvent(PLY, M::Lynx, 0, 0, F_PLY_LYNX_GONE);
  if (Game::Tick() > 50000 || s.waveSize > 9) {
    s.attacksOn = 0;
    Once(2000, 2000, F_PLY_SETTLES);
    ScGroup(s.g.staging).ClearTargCount();
    Targ(s.g.staging, M::Scout, M::None, 2);
    GroupCountEvent(s.g.staging, 2, 0, F_RAID_LATER);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The defectors
// ---------------------------------------------------------------------------------------------------------------

// Every 50 ticks: the escort patrols round the Evac. The first time a human Lynx comes within about 6 tiles,
// the escorts turn offensive, attack and prefer Lynx.
void EscortFollow() {                                                          // 0x11002929
  const int evac = s.keep.evac;
  if (!AliveAs(evac, M::EvacuationTransport)) return;
  const Unit e(evac);
  const int x = IX(e), y = IY(e);
  if (GroupCount(s.g.escort) == 0) return;
  FightGroup(s.g.escort).ClearGuardedRects();
  FightGroup(s.g.escort).DoPatrolOnly();
  FightGroup(s.g.escort).SetRect(DllRect(x - 2, y - 2, x + 3, y + 3));
  if (!s.engaged) {
    UnitList l;
    UnitsInRect(DllRect(x - 6, y - 6, x + 7, y + 7), l);
    for (Unit v : l) {
      if (v.GetOwner() == 0 && v.GetType() == M::Lynx) {
        UnitList es;
        GroupUnits(s.g.escort, es);
        for (Unit u : es) SetOffensive(u, true);
        FightGroup(s.g.escort).DoAttackEnemy();
        FightGroup(s.g.escort).SetAttackType(M::Lynx);
        s.engaged = 1;
        break;
      }
    }
  }
}

// Up to four Microwave Lynx leave Defence A for the escort, made non-offensive (op2extra's
// SetOffensive(false)); then the 50-tick follow starts.
void EscortStart() {                                                           // 0x11002A51
  int n = 0;
  UnitList l;
  GroupUnits(s.g.defenceA, l);
  for (Unit v : l) {
    if (n >= 4) break;
    if (v.GetWeapon() == M::Microwave) {
      RemoveFrom(s.g.defenceA, v.GetID());
      SetOffensive(v, false);
      Take(s.g.escort, v.GetID());
      ++n;
    }
  }
  EscortFollow();
  Repeating(50, 50, F_ESCORT_FOLLOW);
}

// transfer (every 100 from the dispatcher while escorting): a dead Evac enables the failure trigger. Otherwise the
// first human Residence next to it, if live, not idled and the Evac still carries its "Panther" (the colonists),
// gives the player 5 scientists, 10 workers and 10 kids, ends the escort and enables the escort's victory trigger.
void Transfer() {                                                              // 0x11002867
  // The DLL's IsLive on the Evac (0x1100287C) clears it when it's dead; the Evac without a factory then tests the
  // id alone (0x11002444).
  if (!KeptLive(s.keep.evac)) {
    if (s.vc.lost) { Trigger t(s.vc.lost - 1); if (t.IsValid()) t.Enable(); }
    return;
  }
  const int evac = s.keep.evac;
  Unit e(evac);
  const int x = IX(e), y = IY(e);
  UnitList l;
  UnitsInRect(DllRect(x - 1, y - 1, x + 2, y + 2), l);
  for (Unit v : l) {
    if (v.GetType() == M::Residence && v.GetOwner() == 0) {
      if (v.IsLive() && !v.IsIdled() && e.GetConVecCargo().unitType == M::Panther) {   // 0x110027B8
        Voice("Colonists transferred safely.", 0xB2, v.GetID());
        _Player& p = Player[HUMAN];
        p.SetScientists(p.GetScientists() + 5);
        p.SetWorkers(p.GetWorkers() + 10);
        p.SetKids(p.GetKids() + 10);
        if (e.IsLive()) e.SetCargo(M::None, M::None);
        ClearSpecialTarget(e);
        if (s.vc.target) { DestroyTrigger(s.vc.target); s.vc.target = 0; }
        if (s.vc.failure) { DestroyTrigger(s.vc.failure); s.vc.failure = 0; }
        s.escorting = 0;
        if (s.vc.escorted) { Trigger t(s.vc.escorted - 1); if (t.IsValid()) t.Enable(); }
      }
      return;
    }
  }
}

// defection: a Ply unit reached the meeting point. Once: the Evac goes to the human player; "Wait for Plymouth
// defectors" makes way for "Escort defectors to safety", met (or failed) by two disabled 10-tick time triggers that
// Transfer enables; the escort starts once no human unit is left round Ply's base.
void Defection() {                                                             // 0x110025B8
  if (s.defected) return;
  if (GroupValid(s.g.evac)) {
    Unrecord(s.g.plyFactory, s.g.evac);
    RemoveFrom(s.g.evac, s.keep.evac);
  }
  DoTransfer(Unit(s.keep.evac), HUMAN);
  s.defected = 1;
  // Sound 0xA2 here, 0x7A (the DLL's new-objective sound) next, and none (0) for the hint.
  Say("A group of colonists wants to defect.", 0xA2, s.keep.evac);
  {
    const Unit evac(s.keep.evac);
    // The Vcs hold id + 1, so 0 means none.
    s.vc.target = CreateSpecialTarget(evac, M::Residence, NoTrigger, true, false).GetID() + 1;
  }
  s.escorting = 1;
  DestroyTrigger(s.vc.wait);
  Trigger escorted = CreateTimeTrigger(10, NoTrigger, true, false);
  s.vc.escorted = escorted.GetID() + 1;
  Trigger lost = CreateTimeTrigger(10, NoTrigger, true, false);
  s.vc.lost = lost.GetID() + 1;
  s.vc.failure = Failure(s.obj, lost, "the defectors lost").GetID() + 1;
  VictoryCounted(escorted, "Escort defectors to safety");
  Say("New mission objective: Escort defectors to safety", 0x7A, FirstLab());
  Say("To transfer colonists, put the evac next to a residence.", 0, s.keep.evac);
  EmptyAreaEvent(true, HUMAN, DllRect(0x20, 0x43, 0x3E, 0x5A), F_ESCORT_START);
  Cancel(s.ev.evacGone);
  s.ev.evacGone = 0;
}

// 500 ticks after loading, the Evac's group drives to the meeting point; a Ply unit there sets off the
// defection.
void ToMeeting() {                                                             // 0x1100256D
  if (s.defected) return;
  FightGroup(s.g.evac).SetRect(DllRect(0x38, 0x4B, 0x3B, 0x4E));
  AreaEvent(true, PLY, 0x38, 0x4B, 3, 3, F_DEFECTION);
}

// loading: Ply has exactly one Evac Transport. It becomes the defectors' Evac with a "Panther" aboard (the colonists'
// mark), and drives off in 500. If Ply then has no Evac Transport, DefectorsStart again.
void Loading() {                                                               // 0x110024F3
  if (s.defected) return;
  const Unit evac = GroupFirstOfType(s.g.evac, M::EvacuationTransport);
  if (evac.IsValid()) {
    s.keep.evac = evac.GetID();
    SetKit(evac, M::Panther);
    Once(500, 500, F_TO_MEETING);
    Cancel(s.ev.evacGone);
    s.ev.evacGone = CountEvent(PLY, M::EvacuationTransport, 0, 0, F_DEFECTORS_START);
  }
}

// Ply has no working Vehicle Factory, so an Evac Transport comes at the west edge
// (status (3, 91)).
void EvacWithoutFactory() {                                                    // 0x11002425
  Cancel(s.ev.noFactory);
  s.ev.noFactory = 0;
  if (!s.defected && !s.keep.evac) {
    s.keep.evac = MakeId(M::EvacuationTransport, PLY, P(0x22, 0x5A), 0);
    SetKit(Unit(s.keep.evac), M::Panther);
    Take(s.g.evac, s.keep.evac);
  }
}

// The defectors start: at tick 80,000 or Ply's part 4. Ply's Factory reinforces the Evac group at 200; loading waits
// for one Evac Transport; and, once only, a check for no working Vehicle Factory (fewer than 1).
void DefectorsStart() {                                                        // 0x1100247B
  Cancel(s.ev.evacGone);
  s.ev.evacGone = 0;
  if (s.defected) return;
  Reinforce(s.g.plyFactory, s.g.evac, 200);
  CountEvent(PLY, M::EvacuationTransport, 1, 0, F_LOADING);
  if (!s.ev.noFactory) s.ev.noFactory = WorkingEvent(PLY, M::VehicleFactory, 1, 3, F_EVAC_NO_FACTORY);
}

// ---------------------------------------------------------------------------------------------------------------
// Disasters, the repair AI and the rest
// ---------------------------------------------------------------------------------------------------------------

// quake: an earthquake of magnitude 1 at a random DLL tile in x 0x39-0x92, y 1-100.
void Quake() {                                                                 // 0x11004599: the y draw first
  const int y = Rand(100);
  const int x = Rand(0x5A);
  Game::CreateEarthquake(P(x + 0x39, y + 1), 1);
}

// meteor: a size-1 meteor at a random DLL tile in x 0x60-0x9B, y 0x28-0x77; the y draw first here too.
void Meteor() {                                                                // 0x110045C0
  const int y = Rand(0x50);
  const int x = Rand(0x3C);
  Game::CreateMeteor(P(x + 0x60, y + 0x28), MeteorSize(1));
}

// Every tile RecordLava kept becomes lava-possible.
void LavaSpreads() {                                                           // 0x110046FF
  for (int i = 0; i < s.nLava; ++i) {
    const int x = s.lava[i][0], y = s.lava[i][1];
    SetLavaPossible(RTile(x, y));
  }
}

// volcano: four cone tiles change (tile indices 0x450-0x471), then an eruption at (0x61, 0x5D), spread 0x50. The
// lava's later reach comes in (9 - d) * 2000; a no-op event in 950 stands for the music jump, so the event list keeps
// the DLL's events.
void Volcano() {                                                               // 0x110045E9
  SetTile(P(0x61, 0x5C), 0x450);
  SetTile(P(0x62, 0x5C), 0x45B);
  SetTile(P(0x61, 0x5D), 0x466);
  SetTile(P(0x62, 0x5D), 0x471);
  Game::CreateEruption(P(0x61, 0x5D), 0x50);
  const int t = (9 - s.d) * 2000;
  Once(t, t, F_LAVA_SPREADS);
  Once(950, 950, F_NOOP);                                                      // the music's jump (0x11004590)
}

// The tiles the eruption reaches later, tile indices 0x1C7-0x1D6 (room for 2047). The rest of the DLL's
// scan is the LAVA_POSSIBLE table in OnInit.
void RecordLava() {                                                            // 0x11004673
  for (int y = 1; y <= 0x80; ++y) {
    for (int x = 0x1F; x <= 0x9F; ++x) {
      const int t = GameMap::GetTile(P(x, y));
      if (t > 0x1C6 && t < 0x1D7 && s.nLava < 2047) {
        s.lava[s.nLava][0] = x;
        s.lava[s.nLava][1] = y;
        ++s.nLava;
      }
    }
  }
}

// The Exit group's units in DLL rows 100-102 (the south-west corner) vanish: op2extra's Poof, then the
// game's Unit::DoDeath (0x11003E22, 0x11003E2A). Poof alone frees the unit a tick earlier than the DLL's pair does.
void ExitCheck() {                                                             // 0x11003DD5
  UnitList l;
  GroupUnits(s.g.exit, l);
  for (Unit v : l) {
    if (IY(v) > 99 && IY(v) < 0x67 && v.IsLive()) {
      v.DoPoof();
      v.DoDeath();
    }
  }
}

// dispatcher (every 100): the attack manager while attacksOn, the transfer while escorting. The DLL's third check
// (0x110042E0) is dead code: nothing sets its flag.
void Dispatcher() {                                                            // 0x110055FE
  if (s.attacksOn) AttackManager();
  if (s.escorting) Transfer();
}

// A ConVec on a factory's dock is OnFactoryDock (Renegades.h): the DLL's 0x11006B3B.

// 0x11006BBC: the game's ClosestEnumerator from b's tile, nearest first by its own measure, up to
// the first unit whose distance (about squared pixels) has a bit of 0xFFF80000 set, about 22 tiles. The first unit of
// player p0, live and not busy, that is a ConVec with no kit off a factory's dock, or a Repair Vehicle, is the one.
Unit ClosestRepairer(const Unit& b, int p0) {
  for (const auto& r : ClosestEnumerator(b.GetLocation())) {
    if ((r.second & 0xFFF80000u) != 0) break;
    const Unit& v = r.first;
    if (v.GetOwner() != p0 || !v.IsLive() || Busy(v)) continue;
    if (v.GetType() == M::ConVec) {
      if (!OnFactoryDock(v) && NoKit(v)) return v;
    } else if (v.GetType() == M::RepairVehicle) {
      return v;
    }
  }
  return Unit();
}

// A building with 101 or more damage gets the closest repairer, unless it's being dismantled or developed
// (commands 0x1E, 0x21, 0x22), or its repairer is a live ConVec still repairing (command 0x1C). The repairer table
// (0x110160CC) has a slot per building id * 7 + player.
void RepairOne(const Unit& b, int p0) {
  const int key = b.GetID() * 7 + p0;
  static int none;
  // a key outside the table gets a scratch slot
  int& slot = (key >= 0 && key < MAXU * 7) ? s.repairers[key] : (none = 0, none);
  if (MaxHP(b) - (b.GetMaxHitpoints() - b.GetDamage()) < 101) { slot = 0; return; }   // damage under 101
  const int c = Command(b);
  if (!b.IsLive() || c == 0x1E || c == 0x21 || c == 0x22) return;
  if (slot) {
    const Unit r(slot);
    if (r.IsLive() && Command(r) == 0x1C && r.GetType() == M::ConVec) return;
    slot = 0;
  }
  Unit v = ClosestRepairer(b, p0);
  if (v.IsValid()) {
    if (v.IsLive() && b.IsValid()) v.DoRepair(b);
    slot = v.GetID();
  }
}

// repairs (0x11006DEF, every 500): each computer player's buildings of type ids 0x15-0x3A (the structures) but 0x17
// (Guard Posts), type by type in id order, as the DLL walks them.
void Repairs() {                                                               // 0x11006DEF
  for (int p = 0; p < Game::NumPlayers(); ++p) {
    if (Player[p].IsHuman()) continue;
    // static to keep it off the stack: one list per structure type
    static UnitList byType[0x3A - 0x15 + 1];
    for (auto& l : byType) l.n = 0;
    for (Unit b : PlayerBuildingEnum(p, M::Any)) {
      const int t = int(b.GetType());
      if (t >= 0x15 && t <= 0x3A && t != 0x17) byType[t - 0x15].Add(b);
    }
    for (int t = 0x15; t <= 0x3A; ++t)
      for (Unit b : byType[t - 0x15]) RepairOne(b, p);
  }
}

// added (0x11005670-0x11005823): an objective research adds, and "New mission objective: ..." at the first lab.
void Added(Trigger t, const char* text, const char* what) {
  VictoryCounted(t, text);
  char msg[96];
  std::snprintf(msg, sizeof(msg), "New mission objective%s", what);
  Say(msg, 0x7A, FirstLab());
}
// An operational trigger: the human player has a working building of the type (> 0); not one-shot.
Trigger OperationalT(MapID type) { return CreateOperationalTrigger(type, CompareMode::Greater, 0, HUMAN, NoTrigger, false, true); }
// A count trigger: the human player has n or more units of the type, any weapon.
Trigger CountT(MapID type, int n) {
  return CreateCountTrigger(type, MapID::Any, CompareMode::GreaterEqual, n, NoTrigger, HUMAN, false, true);
}

// ---------------------------------------------------------------------------------------------------------------
// The dispatcher of events' callbacks
// ---------------------------------------------------------------------------------------------------------------

// The events' callbacks, by number. `value` is the event's own, or the unit a tile event found.
void Fire(int fn, int value) {
  switch (fn) {
    case F_NOOP:            break;
    case F_DISPATCHER:      Dispatcher(); break;
    case F_SALVAGE_TICK:    SalvageTick(); break;
    case F_REPAIRS:         Repairs(); break;
    case F_QUAKE:           Quake(); break;
    case F_METEOR:          Meteor(); break;
    case F_VOLCANO:         Volcano(); break;
    case F_LAVA_SPREADS:    LavaSpreads(); break;
    case F_ARRIVE:          Arrive(); break;
    case F_DEFECTORS_START: DefectorsStart(); break;
    case F_EXIT_CHECK:      ExitCheck(); break;
    case F_BASE_PART_2:     BasePart2(); break;
    case F_ADV_LAB_LATER:   Once(2200, 2200, F_ADV_LAB_WORKS); break;
    case F_ADV_LAB_WORKS:   AdvancedLabWorks(); break;
    case F_PLY_PART_1:      PlyPart1(value); break;
    case F_PLY_PART_2:      PlyPart2(); break;
    case F_PLY_PART_3:      PlyPart3(); break;
    case F_PLY_PART_4:      PlyPart4(); break;
    case F_PLY_PART_5:      PlyPart5(); break;
    case F_MINING_3:        Mining3(); break;
    case F_PLY_SETTLES:     PlySettles(); break;
    case F_REFILL:          Refill(); break;
    case F_RAIDERS_TAKE:    RaidersTake(); break;
    case F_SALVAGE:         Salvage(); break;
    case F_PLY_MINE_LOST:   PlyMineLost(); break;
    case F_PLY_LYNX_GONE:   PlyLynxGone(); break;
    case F_RAID_LATER:      RaidLater(); break;
    case F_SCOUT_RAID:      ScoutRaid(); break;
    case F_ESCORT_START:    EscortStart(); break;
    case F_ESCORT_FOLLOW:   EscortFollow(); break;
    case F_DEFECTION:       Defection(); break;
    case F_TO_MEETING:      ToMeeting(); break;
    case F_LOADING:         Loading(); break;
    case F_EVAC_NO_FACTORY: EvacWithoutFactory(); break;
    case F_ADDED_GARAGE:  Added(OperationalT(M::Garage), "Have at least 1 Garage operational", ": Construct a Garage"); break;
    case F_ADDED_MEDICAL: Added(OperationalT(M::MedicalCenter), "Have at least 1 Medical Center operational",
                                ": Construct a Medical Center"); break;
    case F_ADDED_DIRT:    Added(OperationalT(M::DIRT), "Have at least 1 DIRT operational", ": Construct a DIRT"); break;
    case F_ADDED_LYNX:    Added(CountT(M::Lynx, 10), "Have at least 10 Lynx", ": Build 10 Lynx"); break;
    case F_ADDED_SCOUTS:  Added(CountT(M::Scout, 2), "Have at least 2 Scouts", ": Build 2 Scouts"); break;
    default: Log("unknown callback %d", fn);
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The start: the placement, the difficulty's players, the carry-over
// ---------------------------------------------------------------------------------------------------------------

struct SetupStopped {};   // thrown to stop the setup (OnInit) where it is: the rest of it isn't run

// A placed unit: type, player (0-based: 1 is Eden), status-bar tile, direction and weapon.
struct Placed { MapID type; int player; int x, y; int dir; MapID weapon; };

// A placed table entry made on its status-bar tile, exactly there.
void MakeUnitAt(const Placed& u) { Make(u.type, u.player, S(u.x, u.y), u.dir, u.weapon); }

// Eden's start, alike at every difficulty (0x11014D40, 0x11014D80; the beacons of 0x11014458 are made in OnInit).
// The Lynx at (23, 38) and the Rail Gun post at (26, 37) are where the original has them at tick 1.
const Placed EDEN_START[] = {
  { M::CommandCenter, 1, 8, 20, 0, M::None }, { M::CommonOreMine, 1, 49, 27, 0, M::None },
  { M::CommonOreSmelter, 1, 19, 23, 0, M::None }, { M::Tokamak, 1, 4, 4, 0, M::None },
  { M::StructureFactory, 1, 9, 23, 0, M::None }, { M::Residence, 1, 8, 12, 0, M::None },
  { M::Agridome, 1, 11, 12, 0, M::None }, { M::CommonStorage, 1, 21, 18, 0, M::None },
  { M::Tokamak, 1, 9, 4, 0, M::None }, { M::Residence, 1, 21, 15, 0, M::None },
  { M::Agridome, 1, 13, 22, 0, M::None }, { M::Residence, 1, 13, 25, 0, M::None },
  { M::Lynx, 1, 23, 24, 0, M::Laser }, { M::Lynx, 1, 22, 20, 1, M::Laser }, { M::Lynx, 1, 20, 11, 5, M::Laser },
  { M::Lynx, 1, 6, 22, 4, M::Laser },
  { M::GuardPost, 1, 84, 4, 0, M::RailGun }, { M::GuardPost, 1, 84, 12, 0, M::RailGun },
  { M::Lynx, 1, 84, 8, 0, M::Laser },
  { M::GuardPost, 1, 45, 30, 0, M::Laser },
  { M::Lynx, 1, 46, 28, 2, M::Laser }, { M::Lynx, 1, 46, 32, 4, M::Laser }, { M::Lynx, 1, 52, 26, 0, M::Laser },
  { M::Lynx, 1, 49, 42, 2, M::Laser }, { M::Lynx, 1, 53, 40, 0, M::Laser },
  { M::CommandCenter, 1, 5, 78, 0, M::None }, { M::CommonOreSmelter, 1, 5, 81, 0, M::None },
  { M::CommonOreMine, 1, 8, 88, 0, M::None },
  { M::GuardPost, 1, 22, 87, 0, M::RailGun }, { M::GuardPost, 1, 32, 71, 0, M::RailGun },
  { M::GuardPost, 1, 41, 63, 0, M::RailGun }, { M::GuardPost, 1, 47, 45, 0, M::RailGun },
  { M::GuardPost, 1, 26, 37, 0, M::RailGun }, { M::GuardPost, 1, 20, 44, 0, M::RailGun },
  { M::GuardPost, 1, 20, 37, 0, M::RailGun },
  { M::GuardPost, 1, 8, 81, 0, M::Laser }, { M::GuardPost, 1, 8, 77, 0, M::Laser },
  { M::GuardPost, 1, 5, 75, 0, M::Laser }, { M::GuardPost, 1, 21, 68, 0, M::Laser },
  { M::GuardPost, 1, 61, 24, 0, M::Laser }, { M::GuardPost, 1, 54, 20, 0, M::Laser },
  { M::CargoTruck, 1, 5, 84, 2, M::None }, { M::CargoTruck, 1, 5, 87, 1, M::None },
  { M::Lynx, 1, 8, 86, 4, M::Laser }, { M::Lynx, 1, 4, 88, 0, M::Laser },
  { M::Lynx, 1, 23, 38, 2, M::Laser }, { M::Lynx, 1, 21, 40, 0, M::Laser },
  { M::Lynx, 1, 29, 63, 3, M::Laser }, { M::Lynx, 1, 30, 65, 5, M::Laser },
  { M::CargoTruck, 1, 25, 26, 1, M::None }, { M::CargoTruck, 1, 28, 28, 0, M::None },
  { M::CargoTruck, 1, 32, 28, 0, M::None },
  { M::ConVec, 1, 8, 26, 4, M::None }, { M::ConVec, 1, 19, 13, 5, M::None },
};

// The placement, before the setup: the players, then Eden's tubes and walls.
void ApplyPlacement() {
  // Players: colony, human or AI, colour (Yellow 3, Blue 0, Red 1).
  Player[0].GoPlymouth(); Player[0].GoHuman(); Player[0].SetColor(PlayerColor(3));
  Player[1].GoEden();     Player[1].GoAI();    Player[1].SetColor(PlayerColor(0));
  Player[2].GoPlymouth(); Player[2].GoAI();    Player[2].SetColor(PlayerColor(1));
  // No units or beacons here; the tubes (tube 1) and walls (0), each on its status-bar tile (GameMap::At).
  static const struct { bool tube; int x, y; } walls[] = {
    { 1, 8, 12 }, { 1, 8, 13 }, { 1, 8, 14 }, { 1, 8, 15 }, { 1, 8, 16 }, { 1, 8, 17 }, { 1, 8, 18 }, { 1, 8, 19 },
    { 1, 8, 20 }, { 1, 8, 23 }, { 1, 9, 12 }, { 1, 9, 20 }, { 1, 9, 23 }, { 1, 10, 12 }, { 1, 10, 20 }, { 1, 10, 23 },
    { 1, 11, 12 }, { 1, 11, 20 }, { 1, 11, 23 }, { 1, 12, 12 }, { 1, 12, 20 }, { 1, 12, 23 }, { 1, 13, 12 },
    { 1, 13, 20 }, { 1, 13, 23 }, { 1, 14, 12 }, { 1, 14, 20 }, { 1, 14, 23 }, { 1, 15, 12 }, { 1, 15, 20 },
    { 1, 15, 23 }, { 1, 16, 12 }, { 1, 16, 20 }, { 1, 16, 23 }, { 1, 17, 12 }, { 1, 17, 20 }, { 1, 17, 23 },
    { 1, 18, 12 }, { 1, 18, 20 }, { 1, 18, 23 }, { 1, 19, 12 }, { 1, 19, 20 }, { 1, 19, 23 }, { 0, 19, 39 },
    { 1, 20, 12 }, { 1, 20, 20 }, { 1, 20, 23 }, { 0, 20, 39 }, { 1, 21, 12 }, { 1, 21, 13 }, { 1, 21, 14 },
    { 1, 21, 15 }, { 1, 21, 16 }, { 1, 21, 17 }, { 1, 21, 18 }, { 1, 21, 19 }, { 1, 21, 20 }, { 1, 21, 21 },
    { 1, 21, 22 }, { 1, 21, 23 }, { 0, 21, 39 }, { 0, 22, 38 }, { 0, 22, 39 }, { 0, 24, 38 }, { 0, 24, 39 },
    { 0, 25, 39 }, { 0, 85, 6 }, { 0, 85, 10 }, { 0, 86, 1 }, { 0, 86, 2 }, { 0, 86, 3 }, { 0, 86, 4 }, { 0, 86, 5 },
    { 0, 86, 6 }, { 0, 86, 10 }, { 0, 86, 11 }, { 0, 86, 12 }, { 0, 86, 13 }, { 0, 86, 14 }, { 0, 86, 15 },
  };
  for (const auto& w : walls) Game::CreateWall(w.tube ? MapID::Tube : MapID::Wall, GameMap::At(w.x, w.y));
}

// A unit of the human player's start (the difficulty's, or one carried over from q02).
struct Start {
  MapID type; int x, y; int dir; MapID weapon;
  int cargo; int amount;        // cargo -1: none; amount -1: the default 1000
  MapID kit; int topping;       // kit None: none; topping: a weapon was carried with the kit
};

// What the difficulty changes: the human player's colonists and food, its start units (when nothing is carried over)
// and the ore variants of the two difficulty beacons. Eden's Easy-only posts are in MakeEdenAndPly.
struct Diff {
  int workers, scientists, food;
  Start units[8]; int nUnits;
  OreVariant beacon1, beacon2;
};
// Easy, Normal, Hard.
const Diff DIFFS[3] = {
  { 40, 15, 2100,
    { { M::Lynx, 126, 125, 0, M::Microwave, -1, -1, M::None, 0 }, { M::Lynx, 126, 126, 0, M::Microwave, -1, -1, M::None, 0 },
      { M::Lynx, 125, 125, 0, M::Microwave, -1, -1, M::None, 0 }, { M::Lynx, 125, 126, 0, M::Microwave, -1, -1, M::None, 0 },
      { M::RoboMiner, 124, 125, 0, M::None, -1, -1, M::None, 0 }, { M::RoboDozer, 124, 126, 0, M::None, -1, -1, M::None, 0 },
      { M::RoboMiner, 123, 125, 0, M::None, -1, -1, M::None, 0 }, { M::RoboSurveyor, 123, 126, 0, M::None, -1, -1, M::None, 0 } },
    8, OreVariant::High, OreVariant::Mid },
  { 35, 12, 1600,
    { { M::Lynx, 126, 125, 0, M::Microwave, -1, -1, M::None, 0 }, { M::Lynx, 126, 126, 0, M::Microwave, -1, -1, M::None, 0 },
      { M::RoboDozer, 125, 125, 0, M::None, -1, -1, M::None, 0 }, { M::RoboMiner, 125, 126, 0, M::None, -1, -1, M::None, 0 },
      { M::RoboMiner, 124, 125, 0, M::None, -1, -1, M::None, 0 }, { M::RoboSurveyor, 124, 126, 0, M::None, -1, -1, M::None, 0 } },
    6, OreVariant::Low, OreVariant::High },
  { 30, 10, 1300,
    { { M::RoboDozer, 126, 125, 0, M::None, -1, -1, M::None, 0 }, { M::RoboMiner, 126, 126, 0, M::None, -1, -1, M::None, 0 },
      { M::RoboSurveyor, 125, 125, 0, M::None, -1, -1, M::None, 0 } },
    3, OreVariant::Low, OreVariant::High },
};

// A unit of the human player's start, made on its status-bar tile with its cargo or kit.
void MakeStart(int player0, const Start& u) {
  if (u.type == MapID::None) return;      // an unknown type: nothing is made
  Unit made = Make(u.type, player0, S(u.x, u.y), u.dir, u.weapon);
  if (u.cargo >= 0) made.SetCargo(CargoType(u.cargo), u.amount < 0 ? 1000 : u.amount);
  if (u.topping) {
    // A carried ConVec whose kit came with a weapon: the ConVec stays as made, without its kit, and the setup
    // stops here.
    Log("setup: a carried ConVec's kit has a weapon: the rest of the setup doesn't run");
    throw SetupStopped{};
  }
  if (u.kit != MapID::None && made.IsLive()) made.SetCargo(u.kit, MapID::None);
}

// 0x1100472D: the human player's vehicles (player 1 in the carry file) in file order, each kind up to its limit.
int CarriedVehicles(const Json& c, int d, Start* out, int max) {
  static const struct { const char* kind; int limit[3]; } LIMITS[] = {
    { "food_truck", { 2, 2, 1 } }, { "metal_truck", { 4, 3, 2 } }, { "Lynx", { 4, 2, 0 } }, { "RoboMiner", { 2, 2, 1 } },
    { "RoboSurveyor", { 1, 1, 1 } }, { "RoboDozer", { 1, 1, 1 } }, { "Earthworker", { 1, 1, 1 } },
    { "CommandCenter", { 1, 1, 1 } }, { "StructureFactory", { 1, 1, 1 } }, { "CommonOreSmelter", { 1, 1, 1 } },
    { "Tokamak", { 1, 1, 1 } } };
  // A kind's limit at the difficulty; known is false for a kind not listed.
  auto limitOf = [&](const std::string& k, bool& known) -> int {
    for (const auto& l : LIMITS) if (k == l.kind) { known = true; return l.limit[d]; }
    known = false;
    return 0;
  };
  // Set: neither null nor false.
  auto truthy = [](const Json& j) { return !j.IsNull() && !(j.type == Json::Bool && !j.b); };
  auto str = [](const Json& j) -> std::string { return j.type == Json::String ? j.s : std::string(); };
  std::map<std::string, int> taken;
  int n = 0;
  const Json& units = c["units"];
  const int len = units.Len();
  for (int i = 1; i <= len; ++i) {
    const Json& r = units.At(i);
    if (!(r["player"].IsNumber() && r["player"].AsInt() == 1 && truthy(r["vehicle"]))) continue;
    const std::string type = str(r["type"]);
    std::string kind = type;
    if (type == "CargoTruck") {
      const std::string cg = str(r["cargo"]);
      kind = cg == "Food" ? "food_truck" : cg == "CommonMetal" ? "metal_truck" : "none";
    } else if (type == "ConVec") {
      kind = r["kit"].type == Json::String ? r["kit"].s : "none";
      bool known;
      limitOf(kind, known);
      if (!known) kind = "none";
    }
    bool known = false;
    const int lim = (kind == "none") ? 0 : limitOf(kind, known);
    // A kind the list hasn't has no limit; "none" has a limit of 0.
    const bool unlimited = (kind != "none") && !known;
    if (unlimited || taken[kind] < lim) {
      taken[kind] += 1;
      // Counted but not made past `max`.
      if (n >= max) continue;
      Start u = {};
      u.type = MapIdOf(type);
      // The n-th kept goes at (126 - n/2, 125 + n%2), facing East (0x11004971).
      u.x = 126 - n / 2;
      u.y = 125 + n % 2;
      u.dir = 0;
      u.weapon = MapID::None;
      u.cargo = -1;
      u.amount = -1;
      u.kit = MapID::None;
      u.topping = 0;
      if (type == "CargoTruck") {
        const std::string cg = str(r["cargo"]);
        if (r["cargo"].type == Json::String) u.cargo = CargoTypeOf(cg.c_str());
        if (cg == "Food") u.amount = 200;
        else if (r["amount"].IsNumber()) u.amount = r["amount"].AsInt();
      } else if (type == "ConVec") {
        if (r["kit"].type == Json::String) u.kit = MapIdOf(r["kit"].s);
        u.topping = truthy(r["weapon"]) ? 1 : 0;
      } else if (r["weapon"].type == Json::String) {
        u.weapon = WeaponFor(u.type, MapIdOf(r["weapon"].s));
      }
      out[n++] = u;
    }
  }
  return n;
}

// A beacon at a status-bar tile.
void Beacon(int x, int y, MineType type, OreYield yield, OreVariant variant) {
  Game::CreateMine(S(x, y), type, yield, variant);
}

// The mission's setup (InitProc from 0x11005892), in its order. Each time event made here draws its due time
// now, so the order fixes the game's random draws.
void SetupMission(int d) {
  s.d = d;
  RecordLava();
  MakeGroups();
  AreaEvent(false, PLY, 0x20, 100, 0x21, 0x66, F_EXIT_CHECK);                 // 0x11005629
  Repeating(100, 100, F_DISPATCHER);
  s.ev.salvage = TimeEvent(false, false, 200, 200, F_SALVAGE_TICK);
  BasePart1();
  Repeating(500, 500, F_REPAIRS);                                              // 0x11006B19

  // The objectives, each with the one its research adds. Health Maintenance and Emergency Response aren't asked on
  // Easy, though their added objectives are.
  ResearchEvent(5052, HUMAN, F_ADDED_GARAGE);
  VictoryCounted(CreateResearchTrigger(5052, NoTrigger, HUMAN, false, true), "Reconstruct the spider database");
  ResearchEvent(3303, HUMAN, F_ADDED_MEDICAL);
  if (d != 0) VictoryCounted(CreateResearchTrigger(3303, NoTrigger, HUMAN, false, true), "Completely research Health Maintenance");
  ResearchEvent(3301, HUMAN, F_ADDED_DIRT);
  if (d != 0)
    VictoryCounted(CreateResearchTrigger(3301, NoTrigger, HUMAN, false, true), "Completely research Emergency Response Systems");
  ResearchEvent(3851, HUMAN, F_ADDED_LYNX);
  VictoryCounted(CreateResearchTrigger(3851, NoTrigger, HUMAN, false, true), "Completely research Mobile Weapons Platform");
  VictoryCounted(CreateResearchTrigger(3202, NoTrigger, HUMAN, false, true), "Research Vulcanology");
  ResearchEvent(3401, HUMAN, F_ADDED_SCOUTS);
  const Trigger t3401 = CreateResearchTrigger(3401, NoTrigger, HUMAN, false, true);
  const Trigger t3201 = CreateResearchTrigger(3201, NoTrigger, HUMAN, false, true);
  VictoryCounted(SetTrigger(NoTrigger, 2, false, true, t3401, t3201), "Rebuild lost databases");
  // A stand-in the defection replaces with "Escort defectors to safety".
  s.vc.wait = VictoryCounted(KitTrigger(M::Spaceport, 1, EDEN), "Wait for Plymouth defectors").GetID() + 1;
  Failure(s.obj, CreateResourceTrigger(TriggerResource::Colonists, CompareMode::Lower, 10, NoTrigger, HUMAN, false, true),
          "fewer than 10 colonists");
  VictoryCounted(EvacTrigger(HUMAN), "Have enough evacuation transports for your population");

  // The disasters, Ply's arrival and the defectors.
  Repeating(4000, 6000, F_QUAKE);
  Repeating(4000, 8000, F_METEOR);
  static const int VOLCANO[3] = { 21000, 18000, 16000 };
  Once(VOLCANO[d], VOLCANO[d], F_VOLCANO);
  Once(12000, 12000, F_ARRIVE);
  Once(80000, 80000, F_DEFECTORS_START);
}

// Eden and Ply (alike at every difficulty but Eden's Easy-only buildings, which base part 1 counts
// on). Ply gets tech 12898.
void MakeEdenAndPly(int d) {
  Player[EDEN].SetTechLevel(3);
  Player[EDEN].SetCommonOre(10000);
  if (d == 0) {
    static const Placed posts[] = {
      { M::GuardPost, 1, 22, 22, 0, M::Laser }, { M::GuardPost, 1, 15, 24, 0, M::Laser },
      { M::GuardPost, 1, 23, 15, 0, M::Laser }, { M::GuardPost, 1, 7, 14, 0, M::Laser },
      { M::GuardPost, 1, 14, 11, 0, M::Laser }, { M::StandardLab, 1, 17, 12, 0, M::None } };
    for (const Placed& u : posts) MakeUnitAt(u);
  }
  Player[PLY].SetTechLevel(3);
  MarkResearchChecked(PLY, 12898);
}

// The setup: the beacons, Eden's start, the carry-over from q02 (InitMap: its difficulty wins over the menu's), the
// players, the map edits, then SetupMission.
void OnInit() {
  int d = Difficulty();
  static const char* const NAMES[3] = { "Easy", "Normal", "Hard" };
  Log("Difficulty: %s", NAMES[d]);
  // No walls; the difficulty's two beacons.
  Beacon(89, 65, MineType::CommonOre, OreYield::Bar1, DIFFS[d].beacon1);
  Beacon(108, 48, MineType::CommonOre, OreYield::Bar1, DIFFS[d].beacon2);
  // START_BEACONS (0x11014458 from its third entry).
  Beacon(82, 80, MineType::CommonOre, OreYield::Bar2, OreVariant::Low);
  Beacon(89, 107, MineType::CommonOre, OreYield::Bar2, OreVariant::High);
  Beacon(47, 105, MineType::CommonOre, OreYield::Bar2, OreVariant::Low);
  Beacon(48, 27, MineType::CommonOre, OreYield::Bar3, OreVariant::Low);
  Beacon(7, 88, MineType::CommonOre, OreYield::Bar2, OreVariant::High);
  Beacon(70, 7, MineType::CommonOre, OreYield::Bar2, OreVariant::High);
  Beacon(65, 103, MineType::Fumarole, OreYield::Random, OreVariant::Random);
  Beacon(102, 81, MineType::Fumarole, OreYield::Random, OreVariant::Random);
  Beacon(62, 79, MineType::Fumarole, OreYield::Random, OreVariant::Random);
  for (const Placed& u : EDEN_START) MakeUnitAt(u);

  // InitMap (0x1100487D): the difficulty check, then the human player's vehicles from q02.carry.
  // The difficulty's stand-in units, replaced by the carried vehicles when q02.carry is there.
  Start units[64];
  int nUnits = DIFFS[d].nUnits;
  for (int i = 0; i < nUnits; ++i) units[i] = DIFFS[d].units[i];
  Json carried;
  const bool haveCarry = LoadCarry("q02", carried);
  // The carried colony values, morale record and topics, before the setup.
  RestoreColony(haveCarry ? &carried : nullptr);
  if (haveCarry) {
    const Json& cdj = carried["colony"]["difficulty"];
    if (cdj.IsNumber()) {
      const int cd = cdj.AsInt();
      if (cd >= 0 && cd <= 2 && cd != d) {
        static const char* const LOWER[3] = { "easy", "medium", "hard" };
        char text[96];
        std::snprintf(text, sizeof(text), "You're cheating ! Difficulty reset to %s :-)", LOWER[cd]);
        Message(text);
        d = cd;
      }
    }
    nUnits = CarriedVehicles(carried, d, units, 64);
  } else {
    Log("No q02.carry: the stand-in start");
  }
  // The human player.
  {
    const Diff& p = DIFFS[d];
    Player[HUMAN].SetTechLevel(2);
    // Techs 2106 and 3607, as the DLL's InitProc gives them.
    MarkResearchChecked(HUMAN, 2106);
    MarkResearchChecked(HUMAN, 3607);
    Player[HUMAN].SetCommonOre(0);
    Player[HUMAN].SetFoodStored(p.food);
    Player[HUMAN].SetWorkers(p.workers);
    Player[HUMAN].SetScientists(p.scientists);
    Player[HUMAN].SetKids(0);
    for (int i = 0; i < nUnits; ++i) MakeStart(HUMAN, units[i]);
    Player[HUMAN].CenterViewOn(S(125, 125));
  }
  MakeEdenAndPly(d);
  // The setup's own map edits: tile indices 1095-1129 by the volcano (status (66, 93)-(67, 94)); cell type 6
  // (impassable) along the bottom row, from x 128 down to 0, in that order.
  InitialSetTile(S(66, 93), 1095);
  InitialSetTile(S(67, 93), 1107);
  InitialSetTile(S(66, 94), 1118);
  InitialSetTile(S(67, 94), 1129);
  for (int x = 128; x >= 0; --x) SetCellType(S(x, 128), 6);
  // Daylight moves, not everywhere; initial light level 143 (0x8F).
  Game::SetDaylightEverywhere(false);
  Game::SetDaylightMoves(true);
  GameMap::SetInitialLightLevel(143);
  // Easy: ForceMoraleGood (0x11005EF0), which holds morale at the top level, Excellent.
  if (d == 0) Game::ForceMoraleLevel(MoraleLevel::Excellent, AllPlayers);
  else        Game::FreeMoraleLevel(AllPlayers);
  // Where lava may flow from the start (op2dll's LAVA_POSSIBLE), status-bar rectangles.
  static const int LAVA_POSSIBLE[][4] = {
    { 96, 21, 99, 21 }, { 95, 22, 99, 22 }, { 91, 23, 99, 23 }, { 90, 24, 98, 25 }, { 91, 26, 97, 26 },
    { 92, 27, 97, 27 }, { 91, 28, 96, 28 }, { 91, 29, 95, 29 }, { 92, 30, 95, 30 }, { 92, 31, 97, 31 },
    { 89, 32, 97, 32 }, { 88, 33, 95, 34 }, { 87, 35, 95, 35 }, { 87, 36, 94, 37 }, { 88, 38, 95, 38 },
    { 71, 39, 74, 39 }, { 77, 39, 82, 39 }, { 87, 39, 95, 39 }, { 71, 40, 82, 40 }, { 87, 40, 92, 42 },
    { 71, 41, 83, 41 }, { 73, 42, 83, 42 }, { 104, 42, 106, 42 }, { 118, 42, 119, 42 }, { 72, 43, 82, 43 },
    { 84, 43, 92, 43 }, { 103, 43, 110, 43 }, { 117, 43, 120, 44 }, { 72, 44, 79, 44 }, { 84, 44, 91, 44 },
    { 103, 44, 111, 44 }, { 71, 45, 77, 45 }, { 85, 45, 90, 45 }, { 101, 45, 120, 45 }, { 66, 46, 77, 46 },
    { 84, 46, 91, 46 }, { 99, 46, 121, 47 }, { 64, 47, 77, 47 }, { 81, 47, 91, 47 }, { 63, 48, 76, 48 },
    { 78, 48, 90, 48 }, { 99, 48, 122, 48 }, { 62, 49, 71, 49 }, { 74, 49, 75, 49 }, { 78, 49, 91, 49 },
    { 99, 49, 123, 49 }, { 58, 50, 68, 50 }, { 77, 50, 91, 50 }, { 98, 50, 123, 50 }, { 58, 51, 66, 51 },
    { 77, 51, 88, 51 }, { 97, 51, 122, 51 }, { 58, 52, 65, 52 }, { 76, 52, 87, 52 }, { 97, 52, 121, 52 },
    { 55, 53, 64, 53 }, { 76, 53, 83, 53 }, { 100, 53, 117, 53 }, { 53, 54, 62, 55 }, { 76, 54, 82, 54 },
    { 101, 54, 113, 54 }, { 115, 54, 117, 54 }, { 72, 55, 74, 55 }, { 76, 55, 79, 55 }, { 101, 55, 117, 55 },
    { 54, 56, 62, 56 }, { 69, 56, 78, 56 }, { 100, 56, 103, 56 }, { 106, 56, 117, 56 }, { 119, 56, 121, 56 },
    { 53, 57, 78, 57 }, { 100, 57, 102, 57 }, { 109, 57, 121, 57 }, { 53, 58, 59, 59 }, { 62, 58, 78, 58 },
    { 101, 58, 102, 58 }, { 111, 58, 121, 58 }, { 65, 59, 77, 59 }, { 110, 59, 120, 60 }, { 51, 60, 59, 60 },
    { 66, 60, 74, 60 }, { 50, 61, 59, 65 }, { 66, 61, 72, 64 }, { 109, 61, 120, 62 }, { 109, 63, 119, 63 },
    { 108, 64, 120, 64 }, { 68, 65, 72, 65 }, { 108, 65, 121, 66 }, { 49, 66, 58, 68 }, { 69, 66, 73, 67 },
    { 108, 67, 120, 68 }, { 68, 68, 73, 68 }, { 50, 69, 57, 69 }, { 67, 69, 73, 69 }, { 107, 69, 119, 69 },
    { 49, 70, 56, 70 }, { 67, 70, 72, 70 }, { 106, 70, 119, 71 }, { 49, 71, 54, 71 }, { 67, 71, 68, 71 },
    { 48, 72, 53, 72 }, { 107, 72, 118, 72 }, { 47, 73, 52, 73 }, { 85, 73, 88, 73 }, { 108, 73, 118, 73 },
    { 46, 74, 52, 75 }, { 84, 74, 88, 74 }, { 107, 74, 108, 74 }, { 110, 74, 118, 74 }, { 120, 74, 121, 74 },
    { 81, 75, 88, 75 }, { 103, 75, 104, 75 }, { 107, 75, 121, 75 }, { 45, 76, 50, 76 }, { 80, 76, 89, 76 },
    { 102, 76, 122, 77 }, { 45, 77, 47, 77 }, { 79, 77, 89, 78 }, { 45, 78, 49, 78 }, { 103, 78, 121, 78 },
    { 44, 79, 49, 79 }, { 79, 79, 90, 80 }, { 102, 79, 121, 79 }, { 44, 80, 52, 81 }, { 99, 80, 121, 80 },
    { 68, 81, 73, 81 }, { 78, 81, 89, 81 }, { 98, 81, 121, 81 }, { 45, 82, 51, 83 }, { 67, 82, 88, 82 },
    { 98, 82, 122, 82 }, { 66, 83, 87, 83 }, { 99, 83, 122, 83 }, { 47, 84, 51, 85 }, { 63, 84, 86, 85 },
    { 100, 84, 108, 84 }, { 112, 84, 121, 84 }, { 101, 85, 107, 86 }, { 112, 85, 120, 86 }, { 47, 86, 52, 86 },
    { 64, 86, 85, 86 }, { 48, 87, 52, 87 }, { 63, 87, 65, 87 }, { 74, 87, 84, 87 }, { 102, 87, 103, 87 },
    { 113, 87, 120, 87 }, { 50, 88, 54, 88 }, { 62, 88, 64, 88 }, { 74, 88, 83, 88 }, { 113, 88, 118, 89 },
    { 51, 89, 55, 90 }, { 61, 89, 64, 89 }, { 75, 89, 80, 89 }, { 60, 90, 64, 90 }, { 75, 90, 79, 92 },
    { 112, 90, 118, 90 }, { 51, 91, 54, 91 }, { 59, 91, 64, 92 }, { 111, 91, 118, 91 }, { 50, 92, 54, 92 },
    { 110, 92, 115, 92 }, { 117, 92, 117, 92 }, { 50, 93, 55, 93 }, { 61, 93, 64, 93 }, { 75, 93, 76, 93 },
    { 110, 93, 114, 93 }, { 51, 94, 66, 94 }, { 75, 94, 75, 95 }, { 110, 94, 113, 94 }, { 50, 95, 66, 95 },
    { 108, 95, 112, 95 }, { 50, 96, 56, 96 }, { 60, 96, 64, 96 }, { 71, 96, 75, 96 }, { 108, 96, 113, 97 },
    { 50, 97, 55, 99 }, { 61, 97, 75, 97 }, { 61, 98, 74, 98 }, { 87, 98, 92, 99 }, { 108, 98, 112, 98 },
    { 46, 99, 47, 99 }, { 63, 99, 73, 100 }, { 107, 99, 111, 99 }, { 45, 100, 55, 100 }, { 75, 100, 75, 100 },
    { 81, 100, 84, 102 }, { 88, 100, 92, 100 }, { 106, 100, 111, 101 }, { 45, 101, 54, 101 }, { 69, 101, 71, 101 },
    { 73, 101, 77, 101 }, { 87, 101, 92, 101 }, { 45, 102, 51, 102 }, { 69, 102, 78, 102 }, { 87, 102, 88, 102 },
    { 105, 102, 111, 102 }, { 41, 103, 51, 104 }, { 60, 103, 60, 103 }, { 68, 103, 85, 103 }, { 104, 103, 110, 103 },
    { 67, 104, 85, 104 }, { 88, 104, 93, 104 }, { 104, 104, 108, 104 }, { 40, 105, 52, 105 }, { 66, 105, 94, 105 },
    { 104, 105, 107, 105 }, { 40, 106, 54, 106 }, { 66, 106, 92, 108 }, { 94, 106, 94, 107 }, { 105, 106, 106, 107 },
    { 42, 107, 54, 107 }, { 41, 108, 52, 108 }, { 94, 108, 97, 108 }, { 100, 108, 107, 108 }, { 41, 109, 46, 109 },
    { 65, 109, 108, 109 }, { 41, 110, 45, 110 }, { 64, 110, 108, 110 }, { 41, 111, 44, 111 }, { 63, 111, 107, 112 },
    { 63, 113, 106, 113 }, { 67, 114, 67, 114 }, { 70, 114, 90, 114 }, { 94, 114, 104, 114 }, { 75, 115, 89, 115 },
    { 95, 115, 102, 115 }, { 75, 116, 87, 116 }, { 99, 116, 101, 116 }, { 78, 117, 86, 117 }, { 80, 118, 85, 118 },
    { 80, 119, 83, 119 }, { 70, 120, 72, 120 }, { 81, 120, 83, 120 }, { 67, 121, 73, 121 }, { 79, 121, 87, 122 },
    { 66, 122, 74, 122 }, { 66, 123, 86, 124 }, { 64, 125, 86, 126 }, { 64, 127, 84, 127 }, { 63, 128, 85, 128 },
  };
  for (const auto& r : LAVA_POSSIBLE) SetLavaPossible(StatusRect(r[0], r[1], r[2], r[3]));
  SetupMission(d);
}

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The mission's exports
// ---------------------------------------------------------------------------------------------------------------

// InitProc: a clean State, the placement, then the setup. A SetupStopped ends the setup where it was thrown.
MISSION_API ibool InitProc() {
  std::memset(&s, 0, sizeof(s));
  s.attacksOn = 1;                              // Eden's attacks on, a wave size of 5, the rest 0
  s.waveSize = 5;                               // 0x110200FC: 5 from the DLL's static initializer (0x11001EFB), not 0
  gEnded = false;
  LogStart("q03 (C++ Remake) v" REN_VERSION ": Outpost : Renegades - Consequences");
  ApplyPlacement();
  try {
    OnInit();
  } catch (const SetupStopped&) {
    Log("The setup stopped early");
  }
  return 1;
}

// AIProc, every tick: the carry-over watch, the DLL's event runner, the objectives' log, then the game's end.
MISSION_API void AIProc() {
  // The one watch: the carry-over for q04, once every victory condition still standing has been met.
  if (!s.carrySaved && CarryWon()) {
    s.carrySaved = 1;
    SaveCarryOver("q03", s.d, "all the victory conditions met");
  }
  s.events.Run(&FireEvent, &TestEvent);
  s.obj.Poll();
  // End reason 3: won.
  if (!gEnded && EndReason() != 0) {
    gEnded = true;
    Log("The game ended: reason %d", EndReason());
    if (EndReason() == 3) SaveCarryOver("q03", s.d, "the game reports the win");
  }
}

// The whole State is saved and restored with the game.
REN_SAVE_REGIONS(s)

// The carry-over when the game reports a win, unless AIProc has already handled the end.
MISSION_API void OnEndMission(OnEndMissionArgs*) {
  if (!gEnded && EndReason() == 3) {
    gEnded = true;
    SaveCarryOver("q03", s.d, "the game reports the win");
  }
}

// Where this differs from q03.dll, on purpose or for want of an exact match (../../findings/decompile/q03.md):
// - Renegades' voice lines (its extra.vol's savnt228-234, sounds 178-184) play from ren228.wav-ren234.wav beside
//   the mission, not through the game's sound table: OPU 1.4.1 can't load the mod's extra.vol.
// - A unit is taken out of the group that last took it before another takes it, and only removed from that group:
//   the game's TakeUnit leaves it in the old group's list too, and removing it from that list later crashes the game
//   (findings/CRASH-LEADS.md 11). The DLL's own takes can leave a unit in two lists.
// - The human player's vehicles come from q02.carry, which q02 writes when it's won, in place of Q02.mis; without
//   one, from the stand-in carry-over. The "You're cheating!" check is a message, not a message box.
// - q03.carry is written when q03 is won; the DLL writes q03.mis only when it isn't, so q04 can't follow a win.
// - The scout patrol's ClearPatrolMode (after the third raid) is a DoGuardRect.
// - Messages point where the DLL's do: the defection and the transfer hint at the Evac, "Colonists transferred
//   safely." at the Residence, "New mission objective" at the first Standard Lab.
// - The volcano's music jump (0x11004590) is left out.
// - "Closest" (a repairer) is by straight-line tile distance; the game's ClosestEnumerator measures its own way.
// - The defectors' Evac carries a "Panther" as its cargo (map id 6, as the DLL's SetCargo(6)), the DLL's mark for
//   colonists aboard.
// - A rectangle starting one column off the map (x 0x1F) starts at the map's first column here.
// - Plymouth settling takes every Factory record of its Builders off before destroying the group: the DLL records it
//   in parts 3 and 5 and takes off one, so settling again after part 5 crashes the game (findings/CRASH-LEADS.md 13).
// - Kept as in the DLL: the repeating tile event on (0x65, 6) reruns Mining 3's setup every cycle once something
//   stands there (the duplicate Factory records weight Eden's choice of what to build).
// - Mining 3 is set up only when a Common Ore Mine stands on (0x65, 6) and a Common Ore Smelter on (0x37, 0xA); the
//   DLL takes the first unit of any kind there (findings/CRASH-LEADS.md 14).
// - Kept as in the DLL though probably a slip: Eden's waves add their one-shot events again on every wave.
// - No "GAME LOAD SUCCESSFUL" message is shown on a resumed save (no load hook here).
