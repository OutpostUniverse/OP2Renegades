// q02.cpp  -  Outpost : Renegades - Onslaught (C++ Remake)
//
// The mission: Plymouth's colony from q01 must evacuate east across the map to the evacuation point (0x10D, 0x36)
// while Eden holds the middle with bases, patrols and raids. Player 1 researches and builds what the difficulty asks,
// gathers a convoy (ConVecs with four kits, trucks of food and metal, a RoboMiner and a RoboSurveyor), and drives it
// there. Player 3, Plymouth's pickup team, arrives to meet it. Meteors, earthquakes and an eruption hit the map.
//
// Built on TethysAPI from q02.dll's behaviour; the DLL addresses (0x1100xxxx) are in ../../findings/decompile/q02.md.
// The calls that make units, groups and events or draw from the game's random generator keep a fixed order (noted
// where it matters), since unit ids, the event list and every later random draw follow it.
//
// Layout, in the order the game runs it:
// - the placement (InitProc): the players' colony, human or AI, and colour;
// - OnInit: the made list with the carry-over from q01.carry (or the stand-in start) at its point, the
//   difficulty's players, the setup's map edits, then InitProc's part after the carry-over (SetupMission): Eden's
//   groups, bases and mines, the objectives, and the DLL's events;
// - each AIProc: the scheduler's one watch (the carry-over for q03 once every objective is met), then the DLL's
//   event runner (Events::Run), which tests the condition events and fires the callbacks through Dispatch.
//
// Tiles. The DLL's numbers are kept as it has them, so each line can be checked against its address:
// - P: the DLL's internal tile (x + 32 on this 256-wide map). LP(x, y) is a DLL tile taken to status-bar coordinates
//   (x - 31, y + 1) and back through S: the same internal tile. LR(...) is the DLL's rectangle given to the game as
//   it is, not clamped and not wrapped onto the map. IX / IY read a unit's P tile.
// - S: the status-bar tile (map file tile + 1). S(x, y) / StatusRect(...) are a status-bar tile / rectangle from
//   the placement or the carry-over file. SX / SY read a unit's S tile.

#include "Renegades.h"
#include "Carry.h"

#include <algorithm>

using namespace Ren;

// Campaign mission 2, as the original q02.dll is.
EXPORT_OP2_MISSION_SCRIPT("Outpost : Renegades - Onslaught (C++ Remake)", MissionType::Campaign2, 3, "Q02.map", "Q02.tek", 3, false);

namespace {

constexpr int HUMAN = 0, EDEN = 1, PICKUP = 2;      // players 1, 2 and 3
constexpr int EVAC_X = 0x10D, EVAC_Y = 0x36;        // the evacuation point (0x110015DB)

// ---------------------------------------------------------------------------------------------------------------
// Tiles, and a few unit and group helpers
// ---------------------------------------------------------------------------------------------------------------

/// A status-bar tile as a one-tile rectangle (for CreateTube, CreateWall), through GameMap::At.
MapRect STile(int x, int y) { const Location p = GameMap::At(x, y); return MapRect(p.x, p.y, p.x, p.y); }
/// A DLL tile as the status-bar tile (x - 31, y + 1), read back through S (no wrap): the same internal tile.
Location LP(int x, int y) { return S(x - 31, y + 1); }
/// LR (Renegades.h), not StatusRect, for a DLL rectangle: wrapping its corners onto the map turned the south
/// raid's area (0x11003B2B, rows 0x1E-0x5C of this 64-row map) into rows 28-30, and the area event never fired.

/// A unit's truck cargo by name: CargoName for cargo types 0-10, "" past them. Only a truck's cargo means anything.
const char* TruckCargoName(Unit u) {
  const int c = int(u.GetTruckCargo().cargoType);
  return (c >= 0 && c <= 10) ? CargoName(CargoType(c)) : "";
}
/// Max hit points less damage, live or not (Renegades.h's HP gives 0 for a dead unit).
int RawHP(const Unit& u) { return u.GetMaxHitpoints() - u.GetDamage(); }

// Group helpers: a group id < 0 is no group, and the call does nothing.
// GroupTake (Renegades.h) adds a unit. A unit is in one group at a time: the callers remove it from the old group.
// Remove: the game faults on a unit that isn't in the group, so callers only remove members.
void Remove(int g, Unit u) { if (g >= 0 && u.IsValid()) ScGroup(g).RemoveUnit(u); }
// TargCount: how many of the unit the group wants; its factories make up the rest.
void TargCount(int g, MapID type, MapID weapon, int n) {
  if (g >= 0) ScGroup(g).SetTargCount(type, WeaponFor(type, weapon), n);
}
/// Setup: a mining group's mine, smelter and area; nothing (and a warning) when either unit is missing.
void Setup(int mg, Unit mine, Unit smelter, const MapRect& r) {
  if (!mine.IsValid() || !smelter.IsValid()) { Log("setup: no mine or smelter"); return; }
  MiningGroup(mg).Setup(mine, smelter, r);
}
// TakeAll: every unit of `from` moves to `g`.
void TakeAll(int g, int from) { if (g >= 0 && from >= 0) { ScGroup src(from); ScGroup(g).TakeAllUnits(&src); } }
/// A new fight group with its lights set, guarding `r` when there is one. Returns its id.
int Fight(int player, const MapRect* r, bool lights) {
  const int g = NewFightGroup(player);
  if (r) FightGroup(g).SetRect(*r);
  ScGroup(g).SetLights(lights);
  return g;
}
/// One unit on the DLL tile (x, y) exactly, lights on. Directions: 0 East, 1 SouthEast, 2 South, 3 SouthWest,
/// 4 West, 5 NorthWest, 6 North, 7 NorthEast.
Unit MakeL(MapID type, int player, int x, int y, int dir = 0, MapID weapon = MapID::None) {
  return Make(type, player, LP(x, y), dir, weapon);
}

// ---------------------------------------------------------------------------------------------------------------
// State
// ---------------------------------------------------------------------------------------------------------------

// The event callbacks (time and condition events alike): the number an event keeps, run by Dispatch. Saved games
// hold these numbers, so new ones go at the end.
enum Fn {
  // Repairs and disasters; F_NOTHING is the DLL's do-nothing event (NoResponseToTrigger), made only for its draw.
  // Then Plymouth's reinforcements, Eden's east production, the objectives, and the pickup check.
  F_NOTHING = 1, F_REPAIRS, F_METEOR, F_QUAKE_MIDDLE, F_QUAKE_ANYWHERE, F_REINFORCEMENTS, F_EAST_PRODUCTION,
  F_RESEARCH_OBJECTIVES, F_VEHICLE_FACTORY_WORKS, F_REMOVE_NURSERY, F_REMOVE_UNIVERSITY, F_PICKUP_CHECK,
  // Eden's mining and bases, Plymouth's checks and convoy, the eruption, Eden's raids and strikes. F_SOUTH_MINING,
  // F_SOUTH_BASE and F_SOUTH_FACTORY get the unit their tile event found.
  F_START_WEST_MINING, F_REINFORCEMENT_CHECK, F_CONVOY, F_ERUPTION, F_RAID_SOUTH, F_RAID_NORTH, F_STRIKE_SOUTH,
  F_STRIKE_NORTH, F_SOUTH_MINING, F_SOUTH_BASE, F_SOUTH_FACTORY, F_EAST_CYCLE, F_EAST_MINING_RETRY,
  // East mining's move, then the pickup team (groups A-D) and the scorched-earth team. F_ALL_VEHICLES is the
  // evacuation's check every 100.
  F_EAST_MINING_MOVES, F_SCORCHED_ATTACK, F_CONVOY_CHECK, F_TOP_UP_A, F_TOP_UP_D, F_C_ATTACKS, F_B_REACHES_WEST,
  F_B_ATTACKS, F_B_MOVES_ON, F_MOVE_OUT, F_PICKUP_TEAM, F_ALL_VEHICLES,
};
// The condition events' kinds (Event::kind; a time event's is Events::Time), with the DLL's makers: a unit count
// (0x11007840), a working structure of a type (0x11007420), any unit of the player on a tile (0x11007A00), a working
// structure of the player on a tile (0x11007104), any unit of the player in a rectangle (0x11007B70), and a group
// down to a share of its count (0x110075B0).
enum Kind { K_COUNT = 1, K_OPERATIONAL, K_TILE, K_STRUCTURE, K_AREA, K_LOSS };
// The victory conditions the DLL removes later (State::vc): "Build a Standard Lab", the three research
// topics, and the three buildings the research leads to.
enum Vc { VC_LAB, VC_3305, VC_3304, VC_3401, VC_VEHICLE_FACTORY, VC_NURSERY, VC_UNIVERSITY, VC_COUNT };
// The convoy's types, in the order Convoy makes them in.
enum Short { SH_CONVEC, SH_TRUCK, SH_SURVEYOR, SH_MINER, SH_COUNT };

// Everything the mission keeps between ticks, saved with the game (GetSaveRegions): plain ints, no pointers.
struct State {
  int d;                            // 0x1101C0F4: 0 Easy, 1 Normal, 2 Hard
  int food, metal;                  // 0x1101C100, 0x1101C104: trucks of food and of metal to evacuate
  int shortBy[SH_COUNT];            // 0x1101C108-0x1101C114: what the convoy brings (-1 once it has come)
  int ccX, ccY;                     // player 1's first Command Center (0x1101C0CC), a P tile
  // 0x1101C118 (3401), 0x1101C11A (3304), 0x1101C119 (3305): 1 while the topic isn't done (each Done* acts once).
  int research3401, research3304, research3305;   // not done yet
  // 0x1101C11C: PickupCheck's calls; 0x1101C122: the convoy was seen east of x 0x96;
  // 0x1101C0EC: the Lynx east production wants before it goes to staging.
  int pickupCalls, convoySeen, eastWant;
  int team[6], nTeam;               // the latest scorched-earth team (0x1101C144), unit ids
  int allVehicles;                  // the evacuation's time trigger, -1 for none

  // The groups, -1 for none. Addresses: mining 0x1101C0C0/C4/C8; building groups 0x1101C0A8-BC;
  // staging 0x1101C074, east production 0x1101C070, attack 0x1101C078, raid sources 0x1101C07C/80, raiders
  // 0x1101C084/88, strikes 0x1101C08C/90; guards 0x1101C060-6C; patrols 0x1101C054-5C.
  int westMining, eastMining, southMining, westRebuild, southBase, newBase, westFactory, eastFactory, southFactory;
  int staging, eastProduction, attack, raidSourceSouth, raidSourceNorth, raidersSouth, raidersNorth, strikeSouth,
      strikeNorth, westGuard, tableGuard, eastGuard, southGuard, northPatrol, middlePatrol, eastPatrol;
  // The pickup team's groups A-D (0x1101C094-0x1101C0A0) and the scorched-earth team's exit group (0x1101C0A4).
  int ga, gb, gc, gd, leaving;

  // The units the DLL keeps, unit ids, 0 for none: Eden's Vehicle Factories, its builders
  // (ConVecs 0x1101C010 / 0x1101C018, Earthworker 0x1101C014), Structure Factories (0x1101C02C, 0x1101C030),
  // mines (0x1101C034, 0x1101C03C) and smelters (0x1101C038, 0x1101C040).
  int westVf, eastVf, southVf, convecW, convecSw, earthworker, westSf, newSf, westMine, eastMine, westSmelter,
      eastSmelter;

  int vc[VC_COUNT];                 // victory condition ids, -1 for none

  // A structure's assigned repairer (unit id), keyed by structure id * 7 + player; nReps entries in use.
  struct Rep { int key, unit; } reps[1024];   // the repairers (0x110162AC), by structure id * 7 + player
  int nReps;

  int carryWatch;                   // the carry-over watch is on (SetupMission sets it)
  // The DLL's event list, and the victory and failure conditions (for the play log and the carry-over watch).
  Events     ev;
  Objectives obj;
};

State s;

// ---------------------------------------------------------------------------------------------------------------
// The DLL's events
// ---------------------------------------------------------------------------------------------------------------

// Once / Repeating: a time event (0x11007700), due min + GetRand(max - min) ticks from
// now (exactly min when they're equal). The draw happens here, so the order these are made in is the order of the
// game's random draws, and must stay the DLL's. Like every event, the first pass that visits it only clears its "new"
// mark, so it can fire one pass later at the earliest (an event made during a pass, two passes later).
void Once(int min, int max, int fn)      { s.ev.AddTime(true, min, max, fn); }
void Repeating(int min, int max, int fn) { s.ev.AddTime(false, min, max, fn); }

// Cond: a new condition event of `kind`, one-shot (all of q02's are), or nullptr when the list is full.
Event* Cond(int kind, int fn) { return s.ev.Add(kind, fn, true); }

// CountEvent: fires when the player's count of `type` compares to n. compare: 0 ==, 1 <=, 2 >=, 3 <, 4 >.
void CountEvent(int player, MapID type, int n, int compare, int fn) {    // 0x11007840
  if (Event* e = Cond(K_COUNT, fn)) { e->a[0] = player; e->a[1] = int(type); e->a[2] = n; e->a[3] = compare; }
}
// OperationalEvent: fires once the player has a working structure of `type`.
void OperationalEvent(int player, MapID type, int fn) {                  // 0x11007420
  if (Event* e = Cond(K_OPERATIONAL, fn)) { e->a[0] = player; e->a[1] = int(type); }
}
// TileEvent on the DLL tile (x, y), for any unit (K_TILE) or a structure (K_STRUCTURE): fires with the unit found.
void TileEvent(int kind, int player, int x, int y, int fn) {             // 0x11007A00, 0x11007104
  if (Event* e = Cond(kind, fn)) { e->a[0] = player; e->a[1] = x; e->a[2] = y; }
}
// AreaEvent: fires when any unit of the player is in the DLL rectangle x, y to x + w, y + h (taken now, as LR: raw,
// as the DLL passes it to the game's MAP_RECT and InRectEnumerator).
void AreaEvent(int player, int x, int y, int w, int h, int fn) {         // 0x11007B70
  const MapRect r = LR(x, y, x + w, y + h);
  if (Event* e = Cond(K_AREA, fn)) { e->a[0] = player; e->a[1] = r.x1; e->a[2] = r.y1; e->a[3] = r.x2; e->a[4] = r.y2; }
}
// LossEvent: fires when the group is down to a share of its count now. Mode 1: none left, 2: three quarters left,
// 3: half left.
void LossEvent(int group, int mode, int fn) {                            // 0x110075B0
  const int n = GroupCount(group);
  const int left = (mode == 2) ? (n * 3) / 4 : (mode == 3) ? n / 2 : 0;
  if (Event* e = Cond(K_LOSS, fn)) { e->a[0] = group; e->a[1] = left; }
}

// Operational (Renegades.h) is the DLL's 0x11007210.

// The player's unit on a DLL tile (0x11007910), or with `structure` a structure there that isn't busy with Dismantle
// (0x1E), Develop (0x21) or UnDevelop (0x22) (0x11007035). The scan rectangle is the status-bar tile (x - 31, y + 1).
Unit UnitOnTile(int player, int x, int y, bool structure) {
  const Location at = LP(x, y);
  for (Unit v : InRectEnumerator(StatusRect(x - 31, y + 1, x - 31, y + 1))) {
    if (v.GetOwner() == player && v.GetLocation().x == at.x && v.GetLocation().y == at.y) {
      const int c = Command(v);
      if (!structure || (v.IsBuilding() && c != 0x1E && c != 0x21 && c != 0x22)) return v;
    }
  }
  return Unit();
}

// The event runner's test for a condition event: true to fire. A tile event puts the unit it found in *value, for
// the callback.
bool TestEvent(Event& e, int* value) {
  switch (e.kind) {
    case K_COUNT: {
      // a[3] is the comparison: 0 ==, 1 <=, 2 >=, 3 <, anything else >.
      const int c = UnitCount(e.a[0], MapID(e.a[1])), n = e.a[2];
      switch (e.a[3]) {
        case 0:  return c == n;
        case 1:  return c <= n;
        case 2:  return c >= n;
        case 3:  return c < n;
        default: return c > n;
      }
    }
    case K_OPERATIONAL: return Operational(e.a[0], MapID(e.a[1])) > 0;
    case K_TILE:
    case K_STRUCTURE: {
      const Unit u = UnitOnTile(e.a[0], e.a[1], e.a[2], e.kind == K_STRUCTURE);
      if (!u.IsValid()) return false;
      *value = u.GetID();
      return true;
    }
    case K_AREA: return PlayerInRect(e.a[0], MapRect(e.a[1], e.a[2], e.a[3], e.a[4]));
    case K_LOSS: return GroupCount(e.a[0]) <= e.a[1];
    default:     return false;
  }
}

void Dispatch(int fn, int value);
// The event runner's fire: the runner has already dropped a one-shot event; this runs its callback.
void FireEvent(Event& e, int value) { Dispatch(e.fn, value); }

// ---------------------------------------------------------------------------------------------------------------
// The carry-over from q01 (InitMap, 0x11004A36)
// ---------------------------------------------------------------------------------------------------------------

// The carry-over: q01.carry's data, whether there is one (rebuilt in place of the stand-in start), and the
// difficulty q01 was played at. Used in OnInit only, so not in the saved State.
Json gCarry;
bool gHaveCarry = false;
int  gCarryDifficulty = -1;    // -1: none
// Player 1's Structure Factory came from q01.carry with its own bays.
bool gFactoryCarried = false;

// The closest structure not owned by Eden (a Common Ore Smelter with `smelter`), by 2 x tiles² (0x11004B5E).
// InitMap's distance is the enumerator's squared pixels shifted right by 9, which is 2 x tiles². Ties keep the first.
Unit ClosestStructure(int x, int y, bool smelter, int* bestD) {
  Unit best;
  bool have = false;
  for (int id = 0; id < Game::NumPlayers(); ++id) {
    if (id == EDEN) continue;
    for (Unit b : PlayerBuildingEnum(id, smelter ? MapID::CommonOreSmelter : MapID::Any)) {
      const int dx = SX(b) - x, dy = SY(b) - y;
      const int dd = 2 * (dx * dx + dy * dy);
      if (!have || dd < *bestD) { best = b; *bestD = dd; have = true; }
    }
  }
  return best;
}

// Rebuilds q01's carry-over as InitMap does. Returns the difficulty q01 was played at, or -1. The file holds
// status-bar tiles and 1-based players.
int BuildCarryOver(const Json& c) {
  // 1. The map cells (0x11006737): dozed (cell type 0x15) and rubble (0x16) with their tile, a normal wall (0x17) as
  // a Wall, a tube cell (0x1A) as a Tube. Other kinds (microbe and lava walls) are skipped.
  const Json& cells = c["cells"];
  for (int i = 1; i <= cells.Len(); ++i) {
    const Json& r = cells.At(i);
    const int x = r.At(1).AsInt(), y = r.At(2).AsInt(), t = r.At(3).AsInt();
    if (t == 0x15 || t == 0x16) {
      SetCellType(S(x, y), t);
      if (!r.At(4).IsNull()) SetTile(S(x, y), r.At(4).AsInt());
    } else if (t == 0x17) {
      Game::CreateWall(MapID::Wall, STile(x, y));
    } else if (t == 0x1A) {
      Game::CreateTube(STile(x, y));
    }
  }
  // 2. Player 1's structures, then Eden's (0x110064F3), each on its saved tile; factories get their bays back (bay
  // 1-6 in the file, 0-5 here). The camera goes to player 1's Command Center.
  const Json& units = c["units"];
  for (int id : { HUMAN, EDEN }) {
    for (int i = 1; i <= units.Len(); ++i) {
      const Json& r = units.At(i);
      if (r["player"].AsInt(-99) != id + 1 || r["vehicle"].AsBool(false)) continue;
      const char* typeName = r["type"].AsStr("");
      const MapID type = MapIdOf(typeName);
      Unit made;
      if (type != MapID::None) {
        const char* w = r["weapon"].AsStr();
        made = Make(type, id, S(r["x"].AsInt(), r["y"].AsInt()), 0, w ? MapIdOf(w) : MapID::None);
      }
      if (made.IsValid() && !r["bays"].IsNull()) {
        const Json& bays = r["bays"];
        for (int bay = 1; bay <= bays.Len(); ++bay) {
          const Json& b = bays.At(bay);
          const char* kit = b.At(1).AsStr("");
          if (std::strcmp(kit, "None") == 0) continue;
          const char* extra = b.At(2).AsStr();
          const MapID k = MapIdOf(kit);
          if (made.IsLive()) made.SetFactoryCargo(bay - 1, k, extra ? WeaponFor(k, MapIdOf(extra)) : MapID::None);
        }
      }
      if (id == HUMAN && std::strcmp(typeName, "CommandCenter") == 0)
        Player[HUMAN].CenterViewOn(S(r["x"].AsInt(), r["y"].AsInt()));
    }
  }
  // 3. Player 1's vehicles; Eden's are never made (0x1100690B).
  static int list[2048];
  int n = 0;
  for (int i = 1; i <= units.Len(); ++i) {
    const Json& r = units.At(i);
    if (r["player"].AsInt(-99) == HUMAN + 1 && r["vehicle"].AsBool(false) && n < 2048) list[n++] = i;
  }
  // 5-6. From the list's end: a vehicle far from the base is brought to it (0x11004B5E-0x11004C93), then made
  // (0x110069DD): trucks empty, ConVecs with their kit, the rest with their weapon. A truck more than 0x19 from the
  // closest smelter (any structure without one) goes to it; another vehicle more than 0x50 from the closest
  // structure goes to a tile within 5 of it, drawn x first, then y (two statements, so the draws keep the DLL's
  // order). A moved vehicle is made near that tile, not on it.
  const bool hasSmelter = FirstBuilding(HUMAN, MapID::CommonOreSmelter).IsValid();
  for (int k = n - 1; k >= 0; --k) {
    const Json& r = units.At(list[k]);
    const int rx = r["x"].AsInt(), ry = r["y"].AsInt();
    int ax = rx, ay = ry;
    bool exact = true;
    const char* typeName = r["type"].AsStr("");
    const bool truck = std::strcmp(typeName, "CargoTruck") == 0;
    const bool convec = std::strcmp(typeName, "ConVec") == 0;
    int sd = 0;
    const Unit st = ClosestStructure(rx, ry, truck && hasSmelter, &sd);
    if (st.IsValid()) {
      if (truck && sd > 0x19) {
        ax = SX(st); ay = SY(st); exact = false;
      } else if (sd > 0x50) {
        const int x = SX(st) - 5 + Game::GetRand(11);
        ax = x; ay = SY(st) - 5 + Game::GetRand(11); exact = false;
      }
    }
    const MapID type = MapIdOf(typeName);
    if (type == MapID::None) continue;
    const char* w = r["weapon"].AsStr();
    const MapID weapon = (!convec && !truck && w) ? MapIdOf(w) : MapID::None;
    const Unit made = exact ? Make(type, HUMAN, S(ax, ay), 0, weapon) : MakeNear(type, HUMAN, S(ax, ay), 0, weapon);
    const char* kit = r["kit"].AsStr();
    if (convec && kit) SetKit(made, MapIdOf(kit), w ? MapIdOf(w) : MapID::None);
  }
  // The colony's difficulty, for OnInit's "You're cheating" check.
  const Json& colony = c["colony"];
  return colony["difficulty"].IsNumber() ? colony["difficulty"].AsInt() : -1;
}

// ---------------------------------------------------------------------------------------------------------------
// The setup
// ---------------------------------------------------------------------------------------------------------------

// InitMap's last steps (0x1100491A, 0x11004CAF): the Command Center the convoy heads
// for, what the convoy brings (the difficulty's targets less what came from q01, a RoboMiner less for each Common
// Ore Mine), and Eden's Vehicle Factories (the last one on each side of x 0xC9).
void AfterCarryOver() {
  const Unit cc = FirstBuilding(HUMAN, MapID::CommandCenter);
  if (cc.IsValid()) { s.ccX = IX(cc); s.ccY = IY(cc); }
  s.shortBy[SH_CONVEC]   = (s.d == 2) ? 1 : 2;
  s.shortBy[SH_TRUCK]    = (s.d == 2) ? 3 : 4;
  s.shortBy[SH_MINER]    = 3 - s.d;
  s.shortBy[SH_SURVEYOR] = 1;
  UnitList list;
  Units(HUMAN, MapID::Any, list);
  for (Unit v : list) {
    if (!v.IsVehicle()) continue;
    switch (v.GetType()) {
      case MapID::ConVec:       --s.shortBy[SH_CONVEC];   break;
      case MapID::CargoTruck:   --s.shortBy[SH_TRUCK];    break;
      case MapID::RoboMiner:    --s.shortBy[SH_MINER];    break;
      case MapID::RoboSurveyor: --s.shortBy[SH_SURVEYOR]; break;
      default: break;
    }
  }
  s.shortBy[SH_MINER] -= UnitCount(HUMAN, MapID::CommonOreMine);
  for (Unit f : PlayerBuildingEnum(EDEN, MapID::VehicleFactory)) {
    if (IX(f) < 0xC9) s.westVf = f.GetID(); else s.eastVf = f.GetID();
  }
}

// Eden's groups (0x11004DAC): two mining groups, the building groups that build and rebuild
// its bases, staging and east production, the attack on player 1's Command Center, the raids and strikes, and four
// guards. Guards want 2d + 2 Laser Lynx (the south guard 2), the raid sources 2d + 1. Made in the DLL's order.
void MakeGroups() {
  const int d2 = s.d * 2;
  const int cx = s.ccX, cy = s.ccY;
  s.westMining = NewMiningGroup(EDEN);   ScGroup(s.westMining).SetLights(true);
  s.eastMining = NewMiningGroup(EDEN);   ScGroup(s.eastMining).SetLights(true);
  s.westRebuild = NewBuildingGroup(EDEN);
  BuildingGroup(s.westRebuild).SetRect(LR(0x94, 6, 0x9A, 8));
  ScGroup(s.westRebuild).SetLights(true);
  s.southBase = NewBuildingGroup(EDEN);
  BuildingGroup(s.southBase).SetRect(LR(0xA8, 0x2F, 0xAC, 0x31));
  ScGroup(s.southBase).SetLights(true);
  s.newBase = NewBuildingGroup(EDEN);
  ScGroup(s.newBase).SetLights(true);
  s.westFactory = NewBuildingGroup(EDEN);
  BuildingGroup(s.westFactory).SetRect(LR(0xA4, 2, 0xB5, 8));
  ScGroup(s.westFactory).SetLights(true);
  s.eastFactory = NewBuildingGroup(EDEN);
  BuildingGroup(s.eastFactory).SetRect(LR(0x10E, 4, 0x11A, 0xC));
  ScGroup(s.eastFactory).SetLights(true);
  s.southFactory = NewBuildingGroup(EDEN);
  ScGroup(s.southFactory).SetLights(true);
  { const MapRect r = LR(0x89, 0xD, 0x8F, 0x11);    s.staging = Fight(EDEN, &r, true); }
  { const MapRect r = LR(0x10E, 4, 0x11A, 0xC);     s.eastProduction = Fight(EDEN, &r, true); }
  s.attack = NewFightGroup(EDEN);
  FightGroup(s.attack).SetRect(LR(cx - 6, cy - 10, cx + 10, cy + 4));
  FightGroup(s.attack).DoAttackEnemy();
  ScGroup(s.attack).SetLights(true);
  s.raidSourceSouth = NewFightGroup(EDEN);
  FightGroup(s.raidSourceSouth).SetRect(LR(0x8A, 0x25, 0x8E, 0x2A));
  TargCount(s.raidSourceSouth, MapID::Lynx, MapID::Laser, d2 + 1);
  ScGroup(s.raidSourceSouth).SetLights(true);
  s.raidSourceNorth = NewFightGroup(EDEN);
  FightGroup(s.raidSourceNorth).SetRect(LR(0x81, 6, 0x85, 10));
  TargCount(s.raidSourceNorth, MapID::Lynx, MapID::Laser, d2 + 1);
  ScGroup(s.raidSourceNorth).SetLights(true);
  // The raiders get their rectangle from the raid checks; the strikes guard player 1's Command Center.
  s.raidersSouth = Fight(EDEN, nullptr, false);
  s.raidersNorth = Fight(EDEN, nullptr, false);
  { const MapRect r = LR(cx - 3, cy - 3, cx + 2, cy + 2); s.strikeSouth = Fight(EDEN, &r, false); }
  { const MapRect r = LR(cx - 3, cy - 3, cx + 2, cy + 2); s.strikeNorth = Fight(EDEN, &r, false); }
  struct { int* g; MapRect r; int n; } guards[] = {
    { &s.westGuard,  LR(0x8B, 2, 0x95, 8),        d2 + 2 },
    { &s.tableGuard, LR(0xA4, 2, 0xB1, 9),        d2 + 2 },
    { &s.eastGuard,  LR(0x110, 3, 0x11D, 0xE),    d2 + 2 },
    { &s.southGuard, LR(0xA2, 0x2D, 0xAA, 0x32),  2 },
  };
  for (auto& gd : guards) {
    const int g = NewFightGroup(EDEN);
    FightGroup(g).SetRect(gd.r);
    TargCount(g, MapID::Lynx, MapID::Laser, gd.n);
    ScGroup(g).SetLights(true);
    *gd.g = g;
  }
}

// Eden's three patrols (0x1100378F), each with its Laser Lynx; each wants 2d + 2.
void MakePatrols() {
  // A Lynx the patrol starts with: its DLL tile and direction.
  struct Lynx { int x, y, dir; };
  // A patrol: its group's slot, its rectangle, its route (np waypoints) and its Lynx (nl of them).
  struct Patrol { int* g; int r[4]; int np; int pts[6][2]; int nl; Lynx l[3]; };
  const Patrol patrols[] = {
    { &s.northPatrol, { 0x8B, 4, 0x98, 0x16 }, 3, { { 0x8B, 2 }, { 0x8D, 0x21 }, { 0x95, 7 } },
      3, { { 0x8D, 0x10, 3 }, { 0x90, 0x19, 2 }, { 0x8D, 8, 1 } } },
    { &s.middlePatrol, { 0xB3, 0x14, 0xBB, 0x3C }, 2, { { 0xB8, 0x3C }, { 0xB5, 0x14 } },
      3, { { 0xB5, 0x16, 3 }, { 0xB7, 0x28, 2 }, { 0xB8, 0x39, 1 } } },
    { &s.eastPatrol, { 0xC0, 0xA, 0xD7, 0x37 }, 6,
      { { 0xC8, 0x37 }, { 0xC0, 0x1D }, { 0xC8, 0xA }, { 0xD7, 0x11 }, { 0xC9, 0x28 }, { 0xD4, 0x31 } },
      2, { { 0xAF, 8, 3 }, { 0xB1, 2, 2 } } },
  };
  for (const Patrol& p : patrols) {
    const int g = NewFightGroup(EDEN);
    FightGroup(g).SetRect(LR(p.r[0], p.r[1], p.r[2], p.r[3]));
    Location route[8];
    for (int i = 0; i < p.np; ++i) route[i] = LP(p.pts[i][0], p.pts[i][1]);
    SetPatrol(g, route, p.np);
    ScGroup(g).SetLights(true);
    for (int i = 0; i < p.nl; ++i) GroupTake(g, MakeL(MapID::Lynx, EDEN, p.l[i].x, p.l[i].y, p.l[i].dir, MapID::Laser));
    TargCount(g, MapID::Lynx, MapID::Laser, s.d * 2 + 2);
    *p.g = g;
  }
}

// 0x11001448: the west rebuild group records a line of tubes (or walls) from one end to the
// other, or, when both ends differ, an L: along x, then along y from the corner (which is recorded twice).
void RecordLine(int g, int x1, int y1, int x2, int y2, bool wall = false) {
  if (x1 != x2 && y1 != y2) {
    RecordLine(g, x1, y1, x2, y1, wall);
    RecordLine(g, x2, y1, x2, y2, wall);
    return;
  }
  const int dx = (x2 > x1) ? 1 : (x2 < x1) ? -1 : 0;
  const int dy = (y2 > y1) ? 1 : (y2 < y1) ? -1 : 0;
  int x = x1, y = y1;
  auto rec = [&]() {
    if (wall) BuildingGroup(g).RecordWall(LP(x, y), MapID::Wall);
    else      BuildingGroup(g).RecordTube(LP(x, y));
  };
  rec();
  while (x != x2 || y != y2) {
    x += dx;
    y += dy;
    rec();
  }
}

// The west factory and whom it feeds (0x110029FB): the west Vehicle Factory makes units for
// west mining, the west rebuild, two guards and both raid sources, by priority.
void WestFactory() {
  if (s.westVf) GroupTake(s.westFactory, Unit(s.westVf));
  Reinforce(s.westFactory, s.westMining, 400);
  Reinforce(s.westFactory, s.westRebuild, 800);
  Reinforce(s.westFactory, s.westGuard, 250);
  Reinforce(s.westFactory, s.tableGuard, 200);
  Reinforce(s.westFactory, s.raidSourceSouth, 100);
  Reinforce(s.westFactory, s.raidSourceNorth, 400);
}

// Eden's builders and what they keep standing (0x11002ECD): the new base by the east Structure
// Factory, and the west rebuild group's long list (the west base, the south base's start, tubes and walls).
void SetupBases() {
  s.convecW = MakeL(MapID::ConVec, EDEN, 0x98, 6, 4).GetID();
  s.convecSw = MakeL(MapID::ConVec, EDEN, 0xA6, 5, 3).GetID();
  s.earthworker = MakeL(MapID::Earthworker, EDEN, 0x8D, 7, 0).GetID();
  // Eden's first Structure Factory is the west one, its second the new base's; without a second, one is made.
  {
    UnitList sfs;
    Buildings(EDEN, MapID::StructureFactory, sfs);
    s.westSf = (sfs.n >= 1) ? sfs[0].GetID() : 0;
    s.newSf = (sfs.n >= 2) ? sfs[1].GetID() : 0;
  }
  if (!s.newSf) {
    s.newSf = MakeL(MapID::StructureFactory, EDEN, 0x110, 4, 0).GetID();
    // A tube on the DLL tile (0x114, 3): the one-tile rectangle at its status-bar tile, through GameMap::At.
    Game::CreateTube(StatusRect(0x114 - 31, 3 + 1, 0x114 - 31, 3 + 1));
  }
  // Bays 5 and 4 (0-based), as in the DLL.
  SetFactoryCargo(Unit(s.newSf), 5, MapID::CommandCenter);
  SetFactoryCargo(Unit(s.newSf), 4, MapID::CommonOreSmelter);
  // The new base: the rectangle around its Structure Factory, and what it builds once the eruption sends it a ConVec.
  const Unit nsf(s.newSf);
  const int x = IX(nsf), y = IY(nsf);
  const int nb = s.newBase;
  BuildingGroup(nb).SetRect(LR(x - 3, y - 3, x + 2, y + 2));
  GroupTake(nb, nsf);
  TargCount(nb, MapID::ConVec, MapID::None, 1);
  TargCount(nb, MapID::RoboMiner, MapID::None, 1);
  RecordBuildingAt(nb, LP(0xCB, 0xE), MapID::CommandCenter);
  RecordBuildingAt(nb, LP(0xCA, 0xA), MapID::CommonOreSmelter);
  RecordBuildingAt(nb, LP(0xD1, 3), MapID::Tokamak);
  RecordBuildingAt(nb, LP(0xC4, 6), MapID::CommonOreMine);
  for (auto at : { std::pair<int, int>{ 0xCB, 0x10 }, { 0xCD, 9 }, { 0xC6, 0xA } })
    RecordBuildingAt(nb, LP(at.first, at.second), MapID::GuardPost, MapID::Laser);

  // The west rebuild group, in the DLL's order.
  const int w = s.westRebuild;
  RecordBuildingAt(w, LP(0x91, 0x1D), MapID::CommonOreMine);
  RecordBuildingAt(w, LP(0x8F, 4), MapID::CommonOreSmelter);
  RecordBuildingAt(w, LP(0x89, 6), MapID::GuardPost, MapID::Laser);
  RecordBuildingAt(w, LP(0x8E, 0x10), MapID::GuardPost, MapID::Laser);
  // 0x11002A76: the south base's Command Center and Structure Factory, their kits, and what follows from them.
  RecordBuildingAt(w, LP(0xA4, 0x2F), MapID::CommandCenter);
  RecordBuildingAt(w, LP(0xA9, 0x2F), MapID::StructureFactory);
  // Bays 1 and 2 (0-based), as in the DLL.
  if (s.westSf) {
    SetFactoryCargo(Unit(s.westSf), 1, MapID::CommandCenter);
    SetFactoryCargo(Unit(s.westSf), 2, MapID::StructureFactory);
  }
  // South mining starts when an Eden unit stands on the south smelter's tile; the south base when its Structure
  // Factory stands finished.
  TileEvent(K_TILE, EDEN, 0xA0, 0x31, F_SOUTH_MINING);
  TileEvent(K_STRUCTURE, EDEN, 0xA9, 0x2F, F_SOUTH_BASE);
  RecordBuildingAt(w, LP(0x8A, 2), MapID::Tokamak);
  RecordBuildingAt(w, LP(0x9B, 5), MapID::CommonStorage);
  for (auto at : { std::pair<int, int>{ 0x8E, 0x22 }, { 0x8F, 0x19 }, { 0x8A, 0x10 }, { 0x93, 6 }, { 0x9D, 5 } })
    RecordBuildingAt(w, LP(at.first, at.second), MapID::GuardPost, MapID::Laser);
  RecordBuildingAt(w, LP(0xA6, 3), MapID::Agridome);
  RecordBuildingAt(w, LP(0xA9, 3), MapID::Residence);
  RecordBuildingAt(w, LP(0xA9, 6), MapID::CommandCenter);
  RecordBuildingAt(w, LP(0xAF, 2), MapID::StandardLab);
  RecordBuildingAt(w, LP(0xB3, 3), MapID::Agridome);
  RecordBuildingAt(w, LP(0xA9, 8), MapID::GuardPost, MapID::Laser);
  RecordBuildingAt(w, LP(0xAC, 3), MapID::GuardPost, MapID::Laser);
  RecordBuildingAt(w, LP(0x9C, 2), MapID::Residence);
  RecordBuildingAt(w, LP(0xA4, 5), MapID::GuardPost, MapID::Laser);
  // 0x11003320-0x11003453: the tubes, then two walls at x 0xA2.
  RecordLine(w, 0x91, 4, 0xA8, 4);
  RecordLine(w, 0x8F, 7, 0x89, 7);
  RecordLine(w, 0xAB, 3, 0xAE, 3);
  RecordLine(w, 0x8D, 8, 0x8D, 0x10);
  RecordLine(w, 0x8C, 0x10, 0x8B, 0x18);
  RecordLine(w, 0x8C, 0x18, 0x8F, 0x18);
  RecordLine(w, 0x8E, 0x19, 0x8E, 0x21);
  RecordLine(w, 0x8F, 7, 0x93, 6);
  RecordLine(w, 0xA2, 0, 0xA2, 3, true);
  RecordLine(w, 0xA2, 5, 0xA2, 9, true);
  // Its members (both ConVecs, the Earthworker, the west Structure Factory) and what it wants kept.
  GroupTake(w, Unit(s.convecW));
  GroupTake(w, Unit(s.convecSw));
  GroupTake(w, Unit(s.earthworker));
  if (s.westSf) GroupTake(w, Unit(s.westSf));
  TargCount(w, MapID::ConVec, MapID::None, 2);
  TargCount(w, MapID::RoboMiner, MapID::None, 1);
  TargCount(w, MapID::Earthworker, MapID::None, 1);
  WestFactory();
}

// Eden's south base. Mining starts once one of its units stands on the smelter's tile (0x11002B0B): the mine at
// (0x98, 0x25), or the last one listed, with that unit as the smelter.
void StartSouthMining(Unit unit) {
  UnitList mines;
  Buildings(EDEN, MapID::CommonOreMine, mines);
  Unit mine = (mines.n > 0) ? mines[mines.n - 1] : Unit();
  for (Unit m : mines) if (IX(m) == 0x98 && IY(m) == 0x25) { mine = m; break; }
  s.southMining = NewMiningGroup(EDEN);
  if (mine.IsValid()) Setup(s.southMining, mine, unit, LR(0x9C, 0x2F, 0xA3, 0x34));
  TargCount(s.southMining, MapID::CargoTruck, MapID::None, 4);
  Reinforce(s.westFactory, s.southMining, 5000);
}

// The south Vehicle Factory stands: it takes over feeding the south base, south mining and
// the south guard from the west factory, and the south guard grows to 2d + 4 over a larger rectangle.
void SouthFactory(Unit vf) {                                                    // 0x11002E06
  s.southVf = vf.GetID();
  Unrecord(s.westFactory, s.southBase);
  if (s.southMining >= 0) Unrecord(s.westFactory, s.southMining);
  Unrecord(s.westFactory, s.southGuard);
  GroupTake(s.southFactory, vf);
  Reinforce(s.southFactory, s.southBase, 500);
  if (s.southMining >= 0) Reinforce(s.southFactory, s.southMining, 5000);
  Reinforce(s.southFactory, s.southGuard, 200);
  TargCount(s.southGuard, MapID::Lynx, MapID::Laser, s.d * 2 + 4);
  FightGroup(s.southGuard).ClearGuardedRects();
  FightGroup(s.southGuard).SetRect(LR(0x98, 0x26, 0xAB, 0x35));
}

// The south Structure Factory is up (0x11002C1C): the ConVec closest to it, whoever owns
// it (as the DLL has it), builds the south base. The south base then records its buildings.
void StartSouthBase(Unit sf) {
  Unit best;
  int bestD = 0;
  bool have = false;
  // Straight-line tile distance over the whole map; the first of equals wins.
  for (Unit v : InRectEnumerator(StatusRect(1, 1, 256, 64))) {
    if (v.GetType() != MapID::ConVec) continue;
    const int dx = SX(v) - SX(sf), dy = SY(v) - SY(sf);
    const int dist = dx * dx + dy * dy;
    if (!have || dist < bestD) { best = v; bestD = dist; have = true; }
  }
  if (have) {
    // The DLL removes it from the west rebuild group unchecked; the game's ScGroup::RemoveUnit faults on a unit that
    // isn't in the group (q03 crashed so, at 0x0042BDDB), so only a member is removed.
    UnitList members;
    GroupUnits(s.westRebuild, members);
    for (Unit v : members) if (v == best) { Remove(s.westRebuild, best); break; }
    GroupTake(s.southBase, best);
  }
  GroupTake(s.southBase, sf);
  RecordBuildingAt(s.westRebuild, LP(0x98, 0x25), MapID::CommonOreMine);
  const int sb = s.southBase;
  RecordBuildingAt(sb, LP(0xA1, 0x2E), MapID::Residence);
  RecordBuildingAt(sb, LP(0xA0, 0x31), MapID::CommonOreSmelter);
  RecordBuildingAt(sb, LP(0xA4, 0x32), MapID::Nursery);
  RecordBuildingAt(sb, LP(0xA0, 0x25), MapID::Tokamak);
  RecordBuildingAt(sb, LP(0x9F, 0x35), MapID::VehicleFactory);
  for (auto at : { std::pair<int, int>{ 0xAC, 0x2F }, { 0x9F, 0x2A }, { 0x9C, 0x30 }, { 0xA6, 0x32 } })
    RecordBuildingAt(sb, LP(at.first, at.second), MapID::GuardPost, MapID::Laser);
  TargCount(sb, MapID::ConVec, MapID::None, 1);
  Reinforce(s.westFactory, s.southBase, 500);
  Reinforce(s.westFactory, s.southGuard, 800);
  TileEvent(K_STRUCTURE, EDEN, 0x9F, 0x35, F_SOUTH_FACTORY);
}

// The first of Eden's `type` at x <= 0x93, or the last one (0x110027C5, for StartWestMining).
Unit WestOf(MapID type) {
  Unit pick;
  for (Unit b : PlayerBuildingEnum(EDEN, type)) {
    pick = b;
    if (IX(b) <= 0x93) break;
  }
  return pick;
}

// West mining, once Eden has its second smelter (0x110027C5): the west smelter and mine,
// and d + 3 trucks.
void StartWestMining() {
  s.westSmelter = WestOf(MapID::CommonOreSmelter).GetID();
  s.westMine = WestOf(MapID::CommonOreMine).GetID();
  Setup(s.westMining, Unit(s.westMine), Unit(s.westSmelter), LR(0x8D, 5, 0x93, 9));
  TargCount(s.westMining, MapID::CargoTruck, MapID::None, s.d + 3);
}

// Eden's mines and smelters (0x110025AF). With only one smelter, it serves the east, the west
// Structure Factory gets a smelter kit, and west mining waits (disabled) for a second smelter. Eden's trucks join
// the mining group on their side of x 0xC9.
void SetupMines() {
  s.westMine = FirstBuilding(EDEN, MapID::CommonOreMine).GetID();
  if (!s.westMine) s.westMine = MakeL(MapID::CommonOreMine, EDEN, 0x91, 0x1D, 0).GetID();
  s.eastMine = MakeL(MapID::CommonOreMine, EDEN, 0x111, 0x19, 0).GetID();
  {
    UnitList smelters;
    Buildings(EDEN, MapID::CommonOreSmelter, smelters);
    s.westSmelter = (smelters.n >= 1) ? smelters[0].GetID() : 0;
    s.eastSmelter = (smelters.n >= 2) ? smelters[1].GetID() : 0;
  }
  const bool two = s.eastSmelter != 0;
  if (two) {
    Setup(s.westMining, Unit(s.westMine), Unit(s.westSmelter), LR(0x8D, 5, 0x93, 9));
    TargCount(s.westMining, MapID::CargoTruck, MapID::None, s.d + 3);
  } else {
    s.eastSmelter = s.westSmelter;
    if (s.westSf) SetFactoryCargo(Unit(s.westSf), 5, MapID::CommonOreSmelter);
    ScGroup(s.westMining).Disable();
    CountEvent(EDEN, MapID::CommonOreSmelter, 2, 0, F_START_WEST_MINING);
  }
  if (s.eastSmelter) Setup(s.eastMining, Unit(s.eastMine), Unit(s.eastSmelter), LR(0x117, 9, 0x11C, 0xE));
  TargCount(s.eastMining, MapID::CargoTruck, MapID::None, 4);
  Reinforce(s.eastFactory, s.eastMining, 400);
  UnitList trucks;
  Units(EDEN, MapID::CargoTruck, trucks);
  for (Unit t : trucks) {
    if (IX(t) < 0xC9) {
      GroupTake(s.westMining, t);
      if (!two) Move(t, LP(0x92, 7));
    } else {
      GroupTake(s.eastMining, t);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The objectives
// ---------------------------------------------------------------------------------------------------------------

// Player 1's escape trigger on the 12 x 12 area around the evacuation point: the game's CreateEscapeTrigger at
// 0x4796E0, enabled, not one-shot. The rectangle is raw: DLL tiles, not converted.
// `count` units of `type` must reach it; `cargo` is a ConVec's kit (a MapID) or a truck's cargo type, -1 for none.
Trigger Escape(MapID type, int count, int cargo, int amount) {
  using EscapeFn = Trigger FASTCALL(ibool, ibool, int, int, int, int, int, int, MapID, int, int, const char*);
  return OP2Thunk<0x4796E0, EscapeFn>(true, false, HUMAN, EVAC_X - 6, EVAC_Y - 6, 12, 12, count, type, cargo, amount,
                                      NoTrigger);
}

// "New mission objective..." (0x11001ADE), with sound 0x7A (Savant30, "New mission
// objective"). The DLL points it at the player's first Standard Lab; here it goes to the message list.
void NewObjectives(const char* what) {
  char text[128];
  std::snprintf(text, sizeof(text), "New mission objective%s", what);
  Message(text, 0x7A);
}

// A victory condition "Build a ..." met while player 1 has a working structure of `type` (repeating).
Trigger OperationalVictory(MapID type, const char* text) {
  return Victory(s.obj, CreateOperationalTrigger(type, CompareMode::Greater, 0, HUMAN, NoTrigger, false, true), text);
}

// A victory condition the DLL takes away (its objective goes from the list), once.
void RemoveVc(int key) {
  if (s.vc[key] >= 0) {
    Trigger t(s.vc[key]);
    if (t.IsValid()) t.Destroy();
    s.obj.Forget(s.vc[key]);
    s.vc[key] = -1;
  }
}

// The research objectives (0x11001B31): after the Standard Lab (Easy), from the start
// (Normal), never (Hard, where the topics count as done). Each topic's trigger calls its Research*Done export.
void ResearchObjectives() {
  RemoveVc(VC_LAB);
  s.vc[VC_3305] = Victory(s.obj, CreateResearchTrigger(3305, "Research3305Done", HUMAN, false, true),
                          "Complete Research Training Programs").GetID();
  s.vc[VC_3304] = Victory(s.obj, CreateResearchTrigger(3304, "Research3304Done", HUMAN, false, true),
                          "Complete Offspring Enhancement").GetID();
  s.vc[VC_3401] = Victory(s.obj, CreateResearchTrigger(3401, "Research3401Done", HUMAN, false, true),
                          "Complete Cybernetic Teleoperation").GetID();
  if (s.d == 0) NewObjectives("s");
}

// The Vehicle Factory works (0x11002435): now the convoy's trucks and ConVecs. Both
// count events call PickupCheck, which counts its calls and acts from the second.
void VehicleFactoryWorks() {
  RemoveVc(VC_VEHICLE_FACTORY);
  const int trucks = s.food + s.metal;
  // compare 2: >=.
  CountEvent(HUMAN, MapID::CargoTruck, trucks, 2, F_PICKUP_CHECK);
  Victory(s.obj, CreateCountTrigger(MapID::CargoTruck, MapID::Any, CompareMode::GreaterEqual, trucks, NoTrigger, HUMAN,
                                    false, true),
          KeepText("Have at least %d cargo trucks", trucks));
  CountEvent(HUMAN, MapID::ConVec, 4, 2, F_PICKUP_CHECK);
  Victory(s.obj, CreateCountTrigger(MapID::ConVec, MapID::Any, CompareMode::GreaterEqual, 4, NoTrigger, HUMAN, false, true),
          "Have at least 4 convecs");
  NewObjectives("s");
}

// A research topic done (0x11001C7F, 0x11001D41, 0x11001DEE), once: its objective gives
// way to a building's, and `works` runs when that building works. False when the topic was already done.
bool ResearchDone(int& notDone, int vcTech, MapID type, int works, int vcType, const char* what) {
  if (!notDone) return false;
  RemoveVc(vcTech);
  OperationalEvent(HUMAN, type, works);
  s.vc[vcType] = OperationalVictory(type, KeepText("Build a %s", what)).GetID();
  if (s.d != 2) {
    char text[64];
    std::snprintf(text, sizeof(text), ": build a %s", what);
    NewObjectives(text);
  }
  notDone = 0;
  return true;
}

// Research3401Done: Cybernetic Teleoperation leads to "Build a Vehicle Factory"; the east factory starts feeding
// Eden's east guard.
void Done3401() {
  if (ResearchDone(s.research3401, VC_3401, MapID::VehicleFactory, F_VEHICLE_FACTORY_WORKS, VC_VEHICLE_FACTORY,
                   "Vehicle Factory"))
    Reinforce(s.eastFactory, s.eastGuard, 200);
}
// Research3304Done: Offspring Enhancement leads to "Build a Nursery", removed once it works (0x11002577).
void Done3304() { ResearchDone(s.research3304, VC_3304, MapID::Nursery, F_REMOVE_NURSERY, VC_NURSERY, "Nursery"); }
// Research3305Done: Research Training Programs lead to "Build a University", removed once it works (0x11002593).
void Done3305() {
  ResearchDone(s.research3305, VC_3305, MapID::University, F_REMOVE_UNIVERSITY, VC_UNIVERSITY, "University");
}

// ---------------------------------------------------------------------------------------------------------------
// Plymouth's help for player 1
// ---------------------------------------------------------------------------------------------------------------

// Reinforcements (0x11004032): Microwave Lynx from the south-west corner (0x21, 0x3C),
// four on Easy, two otherwise, each sent to its own tile east of the Command Center. Sound 0xA2 (Savnt205,
// "Reinforcements ready").
void Reinforcements() {
  int x = s.ccX + 6;
  const int n = (s.d == 0) ? 4 : 2;
  for (int i = 0; i < n; ++i) {
    const Unit l = MakeL(MapID::Lynx, HUMAN, 0x21, 0x3C, 7, MapID::Microwave);
    Move(l, LP(x, s.ccY));
    SetLights(l, true);
    ++x;
  }
  Message("Reinforcements have arrived", 0xA2);
}

// 0x110040B2 (every 2500, 4000 on Hard): reinforcements when player 1 has fewer than
// 9 Lynx (7 on Hard).
void ReinforcementCheck() {
  if (UnitCount(HUMAN, MapID::Lynx) < ((s.d == 2) ? 7 : 9)) Reinforcements();
}

// The convoy (0x1100289E, once at 2500): what the start lacks, from the south-west corner to a row
// of tiles below the Command Center, one tile apart across the whole convoy. Sound 0xA2 when any came.
void Convoy() {
  int x = s.ccX, y = s.ccY + 2;
  bool any = false;
  const MapID types[SH_COUNT] = { MapID::ConVec, MapID::CargoTruck, MapID::RoboSurveyor, MapID::RoboMiner };
  for (int k = 0; k < SH_COUNT; ++k) {
    for (int i = 1; i <= s.shortBy[k]; ++i) {
      const Unit v = MakeL(types[k], HUMAN, 0x21, 0x3C, 0);
      Move(v, LP(x, y));
      SetLights(v, true);
      ++x;
      any = true;
    }
    // The count is spent (a negative one made nothing above).
    s.shortBy[k] = -1;
  }
  if (any) Message("A new convoy has arrived", 0xA2);
}

// ---------------------------------------------------------------------------------------------------------------
// The pickup team (player 3)
// ---------------------------------------------------------------------------------------------------------------

// 0x11004684: player 1's vehicles east of internal x `line` carry the food and metal, a
// ConVec with each of the four kits (Tokamak, Command Center, Structure Factory, smelter), a RoboMiner and a
// RoboSurveyor.
bool ConvoyReady(int line) {
  int food = 0, metal = 0;
  bool tok = false, cc = false, sf = false, smelter = false, miner = false, surveyor = false;
  UnitList list;
  Units(HUMAN, MapID::Any, list);
  for (Unit v : list) {
    if (!(v.IsVehicle() && IX(v) > line)) continue;
    const MapID t = v.GetType();
    if (t == MapID::CargoTruck) {
      const char* c = TruckCargoName(v);
      if (std::strcmp(c, "Food") == 0) food += v.GetTruckCargo().amount;
      else if (std::strcmp(c, "CommonMetal") == 0) metal += v.GetTruckCargo().amount;
    } else if (t == MapID::ConVec) {
      const MapID k = v.GetConVecCargo().unitType;
      if (k == MapID::Tokamak) tok = true;
      else if (k == MapID::CommandCenter) cc = true;
      else if (k == MapID::StructureFactory) sf = true;
      else if (k == MapID::CommonOreSmelter) smelter = true;
    } else if (t == MapID::RoboMiner) {
      miner = true;
    } else if (t == MapID::RoboSurveyor) {
      surveyor = true;
    }
  }
  if (food < s.food * 1000 || metal < s.metal * 1000) return false;
  return tok && cc && sf && smelter && miner && surveyor;
}

// 0x1100443A: the scorched-earth team attacks the first of player 1's buildings it finds, or leaves.
void ScorchedAttack() {
  static const MapID TARGETS[] = { MapID::StandardLab, MapID::University, MapID::VehicleFactory, MapID::CommandCenter,
                                   MapID::StructureFactory, MapID::Residence, MapID::Agridome };
  Unit target;
  for (MapID t : TARGETS) {
    target = FirstBuilding(HUMAN, t);
    if (target.IsValid()) break;
  }
  for (int i = 0; i < s.nTeam; ++i) {
    const Unit l(s.team[i]);
    // A dead Lynx's id can be reused by another unit (CRASH-LEADS 12): only a live Lynx is the team's.
    if (l.IsLive() && l.GetType() == MapID::Lynx) {
      if (target.IsValid()) Attack(l, target); else GroupTake(s.leaving, l);
    }
  }
}

// 0x1100451E: six RPG Lynx of player 3 from the south-west corner, every time the convoy
// check finds the convoy far enough east. They attack player 1's base every 100, then leave by the map's west edge.
// Each call starts a new team, exit group and repeating event (the DLL doesn't cap them).
void ScorchedEarth() {
  s.nTeam = 0;
  for (int i = 0; i <= 5; ++i) {
    const Unit l = MakeL(MapID::Lynx, PICKUP, 0x20 + i / 2, 0x3C + i % 2, 7, MapID::RPG);
    SetLights(l, true);
    s.team[s.nTeam++] = l.GetID();
  }
  s.leaving = NewFightGroup(PICKUP);
  FightGroup(s.leaving).SetRect(LR(0x20, s.ccY - 3, 0x22, s.ccY + 3));
  FightGroup(s.leaving).DoExitMap();
  Repeating(100, 100, F_SCORCHED_ATTACK);
  ScorchedAttack();
}

// The convoy check (0x110047A6, every 2000). The first time the convoy is east of x 0x96,
// Eden's south guard moves to attack; whenever it is east of x 0xB8, a scorched-earth team comes.
void ConvoyCheck() {
  if (!s.convoySeen && ConvoyReady(0x96)) {
    s.convoySeen = 1;
    FightGroup(s.southGuard).ClearGuardedRects();
    FightGroup(s.southGuard).SetRect(LR(0xB2, 0x14, 0xBA, 0x1E));
    FightGroup(s.southGuard).DoAttackEnemy();
  }
  if (ConvoyReady(0xB8)) ScorchedEarth();
}

// 0x110040DD (when C is down to half): C takes A's Lynx, A gets d + 2 new Microwave Lynx, and
// the check is made again on C's count now.
void TopUpA() {
  TakeAll(s.gc, s.ga);
  for (int i = s.d + 1; i >= 0; --i)
    GroupTake(s.ga, MakeL(MapID::Lynx, PICKUP, 0x11D - i / 2, 0x39 - i % 2, 4, MapID::Microwave));
  FightGroup(s.gc).SetCombineFire();
  LossEvent(s.gc, 3, F_TOP_UP_A);
}

// 0x11004170: d + 3 more RPG Lynx for D. First set off by B's losses, then made again on D's.
void TopUpD() {
  for (int i = s.d + 2; i >= 0; --i)
    GroupTake(s.gd, MakeL(MapID::Lynx, PICKUP, 0x21 + i / 2, 0x3D - i % 2, 7, MapID::RPG));
  LossEvent(s.gd, 3, F_TOP_UP_D);
}

// 0x11004410: B is gone, so C stops following it and attacks.
void CAttacks() {
  FightGroup(s.gc).ClearGuardedRects();
  FightGroup(s.gc).SetFollowMode(0);
  FightGroup(s.gc).DoAttackEnemy();
  FightGroup(s.gc).SetCombineFire();
}

// 0x11004389: B has reached Eden's west base: three more RPG Lynx, and B guards player 1's
// Command Center.
void BReachesWest() {
  for (int i = 2; i >= 0; --i) GroupTake(s.gb, MakeL(MapID::Lynx, PICKUP, i + 0x20, 0x3C, 7, MapID::RPG));
  FightGroup(s.gb).ClearGuardedRects();
  FightGroup(s.gb).SetRect(LR(s.ccX - 10, s.ccY - 6, s.ccX + 10, s.ccY + 6));
}

// 0x11004311: B goes for Eden's Guard Posts west of x 0xB0, and Eden's east guard attacks.
// Any player 3 unit in the area 0x8A,10-0x90,0xD then sets off BReachesWest.
void BAttacks() {
  FightGroup(s.gb).SetAttackType(MapID::GuardPost);
  FightGroup(s.gb).DoAttackEnemy();
  FightGroup(s.gb).ClearGuardedRects();
  FightGroup(s.gb).SetRect(LR(0x1F, 2, 0xB0, 0x28));
  FightGroup(s.eastGuard).DoAttackEnemy();
  AreaEvent(PICKUP, 0x8A, 10, 6, 3, F_B_REACHES_WEST);
}

// 4000 after MoveOut: B guards the middle (0xB2,0x14-0xBA,0x1E), and attacks 2500 later.
void BMovesOn() {                                                               // 0x110042C2
  FightGroup(s.gb).ClearGuardedRects();
  FightGroup(s.gb).SetRect(LR(0xB2, 0x14, 0xBA, 0x1E));
  Once(2500, 2500, F_B_ATTACKS);
}

// 0x110041E5 (1000 after the team arrives): B and C move out west, C following B. Eden's east
// guard is set to 2d + 2 again.
void MoveOut() {
  const MapRect r = LR(0xDB, 0x1E, 0xE2, 0x28);
  FightGroup(s.gb).SetRect(r);
  FightGroup(s.gc).SetRect(r);
  FightGroup(s.gb).SetCombineFire();
  FightGroup(s.gc).DoGuardGroup();
  FightGroup(s.gc).SetTargetGroup(ScGroup(s.gb));
  FightGroup(s.gc).SetFollowMode(1);
  ScGroup(s.eastGuard).ClearTargCount();
  TargCount(s.eastGuard, MapID::Lynx, MapID::Laser, s.d * 2 + 2);
  Once(4000, 4000, F_B_MOVES_ON);
}

// The pickup team arrives (0x11001E9B): four groups of player 3's Lynx. A, B and C guard the
// evacuation point; D hunts Eden's Lynx from the south-west corner. Sound 0xA2. Then the team's own events.
void PickupTeam() {
  const int d = s.d;
  const MapRect r = LR(EVAC_X - 6, EVAC_Y - 6, EVAC_X + 6, EVAC_Y + 6);
  s.ga = Fight(PICKUP, &r, true);
  FightGroup(s.ga).SetCombineFire();
  s.gb = Fight(PICKUP, &r, true);
  FightGroup(s.gb).SetCombineFire();
  s.gc = Fight(PICKUP, &r, true);
  s.gd = Fight(PICKUP, nullptr, true);
  FightGroup(s.gd).SetAttackType(MapID::Lynx);
  FightGroup(s.gd).SetCombineFire();
  FightGroup(s.gd).DoAttackEnemy();
  // B and C made in turn, in two columns; then A; then D. The loops count down, as the DLL's do.
  for (int i = d * 2 + 5; i >= 0; --i) {
    GroupTake(s.gb, MakeL(MapID::Lynx, PICKUP, 0x11C - i / 2, 0x3A - i % 2, 5, MapID::RPG));
    GroupTake(s.gc, MakeL(MapID::Lynx, PICKUP, 0x11C - i / 2, 0x3C - i % 2, 6, MapID::Microwave));
  }
  for (int i = d + 1; i >= 0; --i)
    GroupTake(s.ga, MakeL(MapID::Lynx, PICKUP, 0x11D - i % 2, 0x37 - i / 2, 4, MapID::Microwave));
  for (int i = d + 2; i >= 0; --i)
    GroupTake(s.gd, MakeL(MapID::Lynx, PICKUP, 0x21 + i / 2, 0x3D - i % 2, 7, MapID::RPG));
  Message("Your pickup-team has arrived. Get ready to evacuate", 0xA2);
  Once(1000, 1000, F_MOVE_OUT);
  // C at half: top up A. B at half: top up D (as the DLL has it). B gone: C attacks.
  LossEvent(s.gc, 3, F_TOP_UP_A);
  LossEvent(s.gb, 3, F_TOP_UP_D);
  LossEvent(s.gb, 1, F_C_ATTACKS);
  Repeating(2000, 2000, F_CONVOY_CHECK);
}

// 0x11004600, every 100: every vehicle of player 1 within 12 of the evacuation point
// enables the last objective's time trigger, which then fires 10 ticks later.
void AllVehiclesCheck() {
  const int x1 = EVAC_X - 12, y1 = EVAC_Y - 12, x2 = EVAC_X + 12, y2 = EVAC_Y + 12;
  UnitList list;
  Units(HUMAN, MapID::Any, list);
  for (Unit v : list) {
    if (v.IsVehicle() && !(IX(v) >= x1 && IX(v) <= x2 && IY(v) >= y1 && IY(v) <= y2)) return;
  }
  Trigger t(s.allVehicles);
  if (t.IsValid()) t.Enable();
}

// The pickup check (0x110021FA), called by both count events: the first call does nothing;
// then it waits for the food, metal (stored and in trucks) and vehicles the evacuation needs, checking again every
// 500. When all is there: the marker, the messages, the pickup team in 500, and the last objective.
void PickupCheck() {
  s.pickupCalls += 1;
  if (s.pickupCalls < 2) return;
  int food = Player[HUMAN].GetFoodStored(), metal = Player[HUMAN].GetCommonOre();
  int trucks = 0, convecs = 0, miners = 0, surveyors = 0;
  UnitList list;
  Units(HUMAN, MapID::Any, list);
  for (Unit v : list) {
    if (!v.IsVehicle()) continue;
    const MapID t = v.GetType();
    if (t == MapID::CargoTruck) {
      const char* c = TruckCargoName(v);
      if (std::strcmp(c, "Food") == 0) food += v.GetTruckCargo().amount;
      else if (std::strcmp(c, "CommonMetal") == 0) metal += v.GetTruckCargo().amount;
      ++trucks;
    } else if (t == MapID::ConVec) {
      ++convecs;
    } else if (t == MapID::RoboMiner) {
      ++miners;
    } else if (t == MapID::RoboSurveyor) {
      ++surveyors;
    }
  }
  if (food < s.food * 1000 || metal < s.metal * 1000 || trucks < s.food + s.metal || convecs < 4 || miners < 1 ||
      surveyors < 1) {
    Once(500, 500, F_PICKUP_CHECK);
    return;
  }
  // The evacuation point shown in status-bar coordinates (x - 0x1F, y + 1). The DLL shows the second message in a
  // "Message from the Council" box.
  Game::CreateMarker(LP(EVAC_X, EVAC_Y), MarkerType::Circle);
  Message("Get ready to evacuate", 0);
  Message(KeepText("We've sent a team to pick you up. Get ready to evacuate to (%d,%d)!", EVAC_X - 0x1F, EVAC_Y + 1), 0);
  Once(500, 500, F_PICKUP_TEAM);
  Repeating(100, 100, F_ALL_VEHICLES);
  // A time trigger of 10 ticks, made disabled: AllVehiclesCheck enables it.
  const Trigger t = CreateTimeTrigger(10, NoTrigger, true, false);
  s.allVehicles = t.GetID();
  Victory(s.obj, t, KeepText("Evacuate ALL your vehicles to (%d,%d)", EVAC_X - 0x1F, EVAC_Y + 1));
  ReinforcementCheck();
}

// ---------------------------------------------------------------------------------------------------------------
// Eden
// ---------------------------------------------------------------------------------------------------------------

// 0x11003F9D (every (6 - d) x 1000): staging's Lynx west of x 0x90 join the attack; a full
// east production goes to staging.
void EastCycle() {
  UnitList list;
  GroupUnits(s.staging, list);
  for (Unit v : list) {
    // One group per unit: it leaves staging before the attack takes it (here and in the raids and strikes).
    if (IX(v) < 0x90) {
      Remove(s.staging, v);
      GroupTake(s.attack, v);
    }
  }
  if (GroupCount(s.eastProduction) == s.eastWant) TakeAll(s.staging, s.eastProduction);
}

// East production starts (0x11003F33): the east Vehicle Factory makes 2d + 2 Laser Lynx
// at a time, which EastCycle sends west. At 2500 on Easy, from the start otherwise.
void EastProduction() {
  s.eastWant = s.d * 2 + 2;
  if (s.eastVf) GroupTake(s.eastFactory, Unit(s.eastVf));
  Reinforce(s.eastFactory, s.eastProduction, 80);
  TargCount(s.eastProduction, MapID::Lynx, MapID::Laser, s.eastWant);
  const int t = (6 - s.d) * 1000;
  Repeating(t, t, F_EAST_CYCLE);
}

// The first of the player's `type` at internal x, or an invalid unit.
Unit FirstAt(int player, MapID type, int x) {
  for (Unit b : PlayerBuildingEnum(player, type)) if (IX(b) == x) return b;
  return Unit();
}

// 0x1100369E: east mining waits for the new base's mine (x 0xC4) and smelter (x 0xCA),
// checking every 500.
void EastMiningRetry() {
  const Unit mine = FirstAt(EDEN, MapID::CommonOreMine, 0xC4), smelter = FirstAt(EDEN, MapID::CommonOreSmelter, 0xCA);
  if (mine.IsValid() && smelter.IsValid()) Setup(s.eastMining, mine, smelter, LR(0xC6, 8, 0xCC, 0xC));
  else Once(500, 500, F_EAST_MINING_RETRY);
}

// East mining moves to the new base (0x110034B1, 7000 after the eruption), once none of
// its trucks carries anything. Until then its trucks unload at the old east smelter, checked every 500. Either way
// it wants 3 trucks now, and the east factory stops feeding east production once it moves.
void EastMiningMoves() {
  int loaded = 0;
  UnitList list;
  GroupUnits(s.eastMining, list);
  for (Unit t : list) if (std::strcmp(TruckCargoName(t), "Empty") != 0) ++loaded;
  TargCount(s.eastMining, MapID::CargoTruck, MapID::None, 3);
  const Unit mine = FirstAt(EDEN, MapID::CommonOreMine, 0xC4), smelter = FirstAt(EDEN, MapID::CommonOreSmelter, 0xCA);
  if (loaded > 0) {
    Setup(s.eastMining, mine.IsValid() ? mine : Unit(s.westMine), Unit(s.eastSmelter), LR(0x8D, 5, 0x93, 9));
    Once(500, 500, F_EAST_MINING_MOVES);
    return;
  }
  if (mine.IsValid() && smelter.IsValid()) Setup(s.eastMining, mine, smelter, LR(0xC6, 8, 0xCC, 0xC));
  else Once(500, 500, F_EAST_MINING_RETRY);
  Unrecord(s.eastFactory, s.eastProduction);
}

// The eruption (0x11004893, at 12500): new tiles for the 2 x 2 vent at (0xFD, 9), then an
// eruption at (0xFD, 0xA), spread speed 0x3C. The west factory then feeds the new base, and east mining moves there.
void Eruption() {
  SetTile(LP(0xFD, 9), 0x450);
  SetTile(LP(0xFE, 9), 0x45B);
  SetTile(LP(0xFD, 0xA), 0x466);
  SetTile(LP(0xFE, 0xA), 0x471);
  Game::CreateEruption(LP(0xFD, 0xA), 0x3C, false);
  Reinforce(s.westFactory, s.newBase, 5000);
  Once(7000, 7000, F_EAST_MINING_MOVES);
}

// A raid check (0x11003BD0 south every 4000, 0x11003DD3 north every 3200), only between ticks
// 6500 and 13000 of every 16500: the raid source's Lynx past its line become raiders. Until tick 20000 they go for
// the first of player 1's mines or structures above Guard Post in the scan rectangle; otherwise see Strike.
void RaidCheck(bool south) {
  const int t = Game::Tick() % 16500;
  if (!(t > 6500 && t < 13000)) return;
  const int source = south ? s.raidSourceSouth : s.raidSourceNorth;
  const int raiders = south ? s.raidersSouth : s.raidersNorth;
  UnitList list;
  GroupUnits(source, list);
  for (Unit v : list) {
    if (south ? (IY(v) > 0x22) : (IX(v) < 0x87)) {
      Remove(source, v);
      GroupTake(raiders, v);
    }
  }
  if (Game::Tick() < 20001) {
    const MapRect scan = south ? LR(0x20, 0x20, 0x96, 0x3E) : LR(0x20, 0, 0x96, 0xD);
    for (Unit v : InRectEnumerator(scan)) {
      const int tid = int(v.GetType());
      // 0x15 Common Ore Mine; 0x18 (Light Tower) and up are the structures past Guard Post (0x17).
      if (v.GetOwner() == 0 && (tid >= 0x18 || tid == 0x15)) {
        const int x = IX(v), y = IY(v);
        FightGroup(raiders).ClearGuardedRects();
        FightGroup(raiders).SetRect(LR(x - 3, y - 3, x + 3, y + 3));
        return;
      }
    }
  }
  // A new area event on each such pass, as the DLL makes one (several can be waiting at once).
  if (GroupCount(raiders) > 0) {
    if (south) AreaEvent(EDEN, 0x40, 0x1E, 5, 0x3E, F_STRIKE_SOUTH);
    else       AreaEvent(EDEN, 0x40, 0, 5, 0x20, F_STRIKE_NORTH);
  }
}

// When Eden reaches the area, the raiders west of x 0x46 strike the Command Center (0x11003B2B, 0x11003B5F; the
// callback of RaidCheck's area event).
void Strike(bool south) {
  const int raiders = south ? s.raidersSouth : s.raidersNorth;
  const int strike = south ? s.strikeSouth : s.strikeNorth;
  UnitList list;
  GroupUnits(raiders, list);
  for (Unit v : list) {
    if (IX(v) < 0x46) {
      Remove(raiders, v);
      GroupTake(strike, v);
    }
  }
}

// The computer players' repairs (0x11006FBB, every 500). Each damaged structure (101 or more) of theirs gets the
// closest idle, empty ConVec not on a Structure Factory's dock, or a Repair Vehicle, within the DLL's reach (below).

// OnFactoryDock (Renegades.h) is the DLL's 0x11006D07. The south base's factory at
// (138,48) covers (139,48), so a ConVec at (140,49) is on its dock.

// The closest repairer for structure b (0x11006D88): the game's ClosestEnumerator from
// b's tile, nearest first by the game's own measure, stopping at the first unit whose distance has a bit of 0xFFF80000
// set (the DLL tests the distance's high word against 0xFFF8). The first unit of player p that is live, not busy, and
// either an empty ConVec not on a Structure Factory's dock or a Repair Vehicle, is the one.
Unit ClosestRepairer(const Unit& b, int p) {
  for (const auto& r : ClosestEnumerator(b.GetLocation())) {
    const Unit& v = r.first;
    if ((r.second & 0xFFF80000u) != 0) break;
    if (v.GetOwner() != p || !v.IsLive() || Busy(v)) continue;
    if (v.GetType() == MapID::ConVec) {
      if (OnFactoryDock(v)) continue;
      if (std::strcmp(NameOf(v.GetConVecCargo().unitType), "None") == 0) return v;
    } else if (v.GetType() == MapID::RepairVehicle) {
      return v;
    }
  }
  return Unit();
}

// The repairers table (State::reps): get (0 for none), erase, set. Erase moves the last entry into the
// gap; the order doesn't matter, as entries are found by key.
int RepGet(int key) { for (int i = 0; i < s.nReps; ++i) if (s.reps[i].key == key) return s.reps[i].unit; return 0; }
void RepErase(int key) {
  for (int i = 0; i < s.nReps; ++i) if (s.reps[i].key == key) { s.reps[i] = s.reps[--s.nReps]; return; }
}
void RepSet(int key, int unit) {
  for (int i = 0; i < s.nReps; ++i) if (s.reps[i].key == key) { s.reps[i].unit = unit; return; }
  if (s.nReps < 1024) s.reps[s.nReps++] = { key, unit };
}

// One structure's repair: below 101 damage its repairer is forgotten. A structure being
// dismantled (0x1E), built (0x21) or taken down (0x22) is left alone.
void RepairOne(const Unit& b, int p) {
  const int key = b.GetID() * 7 + p;
  if (b.GetMaxHitpoints() - RawHP(b) < 101) { RepErase(key); return; }
  const int c = Command(b);
  if (!b.IsLive() || c == 0x1E || c == 0x21 || c == 0x22) return;
  if (const int r = RepGet(key)) {
    const Unit ru(r);
    // The repairer is kept while it's a live ConVec busy with RepairObj (0x1C). The type check also catches a dead
    // repairer whose id another unit now holds.
    if (ru.IsLive() && Command(ru) == 0x1C && ru.GetType() == MapID::ConVec) return;
    RepErase(key);
  }
  Unit v = ClosestRepairer(b, p);
  if (v.IsValid()) {
    if (v.IsLive()) v.DoRepair(b);
    RepSet(key, v.GetID());
  }
}

// The repairs pass: each computer player's structures by type, Common Ore Mine (0x15) to Tokamak
// (0x3A), Guard Posts (0x17) left out, each type's in PlayerBuildingEnum's order. Repairers are handed out in
// that order, so it must stay.
void Repairs() {
  for (int p = 0; p < Game::NumPlayers(); ++p) {
    if (_Player(p).IsHuman()) continue;
    UnitList list;
    Buildings(p, MapID::Any, list);
    for (int t = 0x15; t <= 0x3A; ++t) {
      if (t == 0x17) continue;
      for (Unit b : list) if (int(b.GetType()) == t) RepairOne(b, p);
    }
  }
}

// Disasters (0x1100486A, 0x11004818, 0x11004841): the y draw comes first, so each draw is its own statement.
// A size-1 meteor anywhere on the map.
void Meteor() {
  const int y = Game::GetRand(0x3E);
  const int x = Game::GetRand(0xFF);
  Game::CreateMeteor(LP(x + 0x20, y + 1), MeteorSize(1), false);
}
// A magnitude-1 earthquake in the 30-tile square from (0x40, 8) (Normal and Hard).
void QuakeMiddle() {
  const int y = Game::GetRand(0x1E);
  const int x = Game::GetRand(0x1E);
  Game::CreateEarthquake(LP(x + 0x40, y + 8), 1, false);
}
// A magnitude-1 earthquake anywhere on the map.
void QuakeAnywhere() {
  const int y = Game::GetRand(0x3E);
  const int x = Game::GetRand(0xFF);
  Game::CreateEarthquake(LP(x + 0x20, y + 1), 1, false);
}

// Eden's extra Laser Lynx by difficulty (table 1 at 0x11014BF0 on Normal and Hard, table 2 at 0x11014C10 on Hard),
// lights on (0x110012EE). Each entry: DLL x, y, direction.
void ExtraLynx(int t) {
  static const int L[2][3][3] = { { { 0x8E, 0x1C, 5 }, { 0x91, 0x1B, 4 }, { 0x8F, 0x20, 2 } },
                                  { { 0x8D, 8, 5 }, { 0x91, 3, 2 }, { 0x95, 7, 1 } } };
  for (const auto& l : L[t - 1]) SetLights(MakeL(MapID::Lynx, EDEN, l[0], l[1], l[2], MapID::Laser), true);
}

// ---------------------------------------------------------------------------------------------------------------
// The event dispatcher
// ---------------------------------------------------------------------------------------------------------------

// Runs an event's callback by its number. `value` is the unit id a tile event found (0 for other events).
void Dispatch(int fn, int value) {
  switch (fn) {
    case F_NOTHING:               break;
    case F_REPAIRS:               Repairs();               break;
    case F_METEOR:                Meteor();                break;
    case F_QUAKE_MIDDLE:          QuakeMiddle();           break;
    case F_QUAKE_ANYWHERE:        QuakeAnywhere();         break;
    case F_REINFORCEMENTS:        Reinforcements();        break;
    case F_EAST_PRODUCTION:       EastProduction();        break;
    case F_RESEARCH_OBJECTIVES:   ResearchObjectives();    break;
    case F_VEHICLE_FACTORY_WORKS: VehicleFactoryWorks();   break;
    case F_REMOVE_NURSERY:        RemoveVc(VC_NURSERY);    break;
    case F_REMOVE_UNIVERSITY:     RemoveVc(VC_UNIVERSITY); break;
    case F_PICKUP_CHECK:          PickupCheck();           break;
    case F_START_WEST_MINING:     StartWestMining();       break;
    case F_REINFORCEMENT_CHECK:   ReinforcementCheck();    break;
    case F_CONVOY:                Convoy();                break;
    case F_ERUPTION:              Eruption();              break;
    case F_RAID_SOUTH:            RaidCheck(true);         break;
    case F_RAID_NORTH:            RaidCheck(false);        break;
    case F_STRIKE_SOUTH:          Strike(true);            break;
    case F_STRIKE_NORTH:          Strike(false);           break;
    case F_SOUTH_MINING:          StartSouthMining(Unit(value)); break;
    case F_SOUTH_BASE:            StartSouthBase(Unit(value));   break;
    case F_SOUTH_FACTORY:         SouthFactory(Unit(value));     break;
    case F_EAST_CYCLE:            EastCycle();             break;
    case F_EAST_MINING_RETRY:     EastMiningRetry();       break;
    case F_EAST_MINING_MOVES:     EastMiningMoves();       break;
    case F_SCORCHED_ATTACK:       ScorchedAttack();        break;
    case F_CONVOY_CHECK:          ConvoyCheck();           break;
    case F_TOP_UP_A:              TopUpA();                break;
    case F_TOP_UP_D:              TopUpD();                break;
    case F_C_ATTACKS:             CAttacks();              break;
    case F_B_REACHES_WEST:        BReachesWest();          break;
    case F_B_ATTACKS:             BAttacks();              break;
    case F_B_MOVES_ON:            BMovesOn();              break;
    case F_MOVE_OUT:              MoveOut();               break;
    case F_PICKUP_TEAM:           PickupTeam();            break;
    case F_ALL_VEHICLES:          AllVehiclesCheck();      break;
    default: Log("unknown callback %d", fn);
  }
}

// InitProc's part after the carry-over (0x11005597), in its order. The order matters: each
// time event draws its wait when it's made, and the event list runs newest first.
void SetupMission(int d) {
  s.d = d;
  _Player(HUMAN).AllyWith(PICKUP);
  _Player(PICKUP).AllyWith(HUMAN);
  AfterCarryOver();
  MakeGroups();
  MakePatrols();
  SetupBases();
  Repeating(500, 500, F_REPAIRS);                                               // 0x11006CE5

  // The kits by MapID: 0x36 Common Ore Smelter, 0x2F Structure Factory, 0x1C Command Center, 0x3A Tokamak.
  Victory(s.obj, Escape(MapID::ConVec, 1, 0x36, 0), "Evacuate a Common Ore Smelter kit");
  Victory(s.obj, Escape(MapID::ConVec, 1, 0x2F, 0), "Evacuate a Structure Factory kit");
  Victory(s.obj, Escape(MapID::ConVec, 1, 0x1C, 0), "Evacuate a Command Center kit");
  Victory(s.obj, Escape(MapID::ConVec, 1, 0x3A, 0), "Evacuate a Tokamak kit");
  Victory(s.obj, Escape(MapID::RoboMiner, 1, -1, -1), "Evacuate at least 1 Robo-Miner");
  Victory(s.obj, Escape(MapID::RoboSurveyor, 1, -1, -1), "Evacuate at least 1 Robo-Surveyor");

  // By difficulty: disasters, the do-nothing event (made only for its draw), east production, the evacuation's food
  // and metal, and the research objectives (after the Standard Lab on Easy, from the start on Normal, done on Hard).
  if (d == 0) {
    Repeating(4000, 8000, F_METEOR);
    Once(20000, 30000, F_NOTHING);
    Once(10000, 10000, F_REINFORCEMENTS);
    Once(2500, 2500, F_EAST_PRODUCTION);
    s.food = 2; s.metal = 4;
    OperationalEvent(HUMAN, MapID::StandardLab, F_RESEARCH_OBJECTIVES);
    s.vc[VC_LAB] = OperationalVictory(MapID::StandardLab, "Build a Standard Lab").GetID();
  } else if (d == 1) {
    ExtraLynx(1);
    Repeating(2000, 4000, F_METEOR);
    Repeating(2500, 3500, F_QUAKE_MIDDLE);
    Once(15000, 20000, F_NOTHING);
    EastProduction();
    s.food = 3; s.metal = 5;
    ResearchObjectives();
  } else {
    ExtraLynx(1);
    ExtraLynx(2);
    Repeating(1500, 2500, F_METEOR);
    Repeating(1000, 1500, F_QUAKE_MIDDLE);
    Once(10000, 12000, F_NOTHING);
    EastProduction();
    s.food = 3; s.metal = 6;
    Done3401();
    Done3304();
    Done3305();
  }
  // Trucks of 1000 each: cargo type 1 Food, 4 Common Metal.
  Victory(s.obj, Escape(MapID::CargoTruck, s.food, 1, 1000), KeepText("Evacuate %d units of food", s.food * 1000));
  Victory(s.obj, Escape(MapID::CargoTruck, s.metal, 4, 1000),
          KeepText("Evacuate %d units of Common Metals", s.metal * 1000));
  // Not in the DLL: lost once there's no Command Center and no ConVec left to build one.
  {
    const Trigger noCc = CreateCountTrigger(MapID::CommandCenter, MapID::Any, CompareMode::Equal, 0, NoTrigger, HUMAN,
                                            false, true);
    const Trigger noConVec = CreateCountTrigger(MapID::ConVec, MapID::Any, CompareMode::Equal, 0, NoTrigger, HUMAN,
                                                false, true);
    // A set trigger: both of the two needed.
    Failure(s.obj, SetTrigger(NoTrigger, 2, false, true, noCc, noConVec), "no Command Center and no ConVec");
  }
  SetupMines();
  const int check = (d == 2) ? 4000 : 2500;
  Repeating(check, check, F_REINFORCEMENT_CHECK);
  Once(2500, 2500, F_CONVOY);
  Once(12500, 12500, F_ERUPTION);
  Repeating(2000, 5000, F_QUAKE_ANYWHERE);
  Repeating(4000, 4000, F_RAID_SOUTH);
  Repeating(3200, 3200, F_RAID_NORTH);
  // The carry-over for q03, once every victory condition still standing has been met (checked in
  // AIProc).
  s.carryWatch = 1;
}

// ---------------------------------------------------------------------------------------------------------------
// OnInit: the made list, the difficulty's players, the setup's map edits
// ---------------------------------------------------------------------------------------------------------------

// What an entry of the made list is: a unit, a beacon (by name, or by q02.dll's raw numbers), or the point where the
// carry-over goes (InitMap's part).
enum MadeKind { M_UNIT, M_BEACON, M_BEACON_RAW, M_CARRY };
// An entry of the made list: a unit's type, weapon, direction, 1-based player and status-bar tile, or a beacon's
// tile and kind. An M_BEACON_RAW's yield and variant are the DLL's numbers, not TethysAPI's names.
struct Made {
  MadeKind kind; MapID type, weapon; int dir, player, x, y;
  MineType mine; OreYield yield; OreVariant variant;
};

// The made list (alike at every difficulty): units, beacons, and the carry-over point. Everything after M_CARRY is
// the stand-in carry-over (Q01.mis from the harness: q01 won at tick 2900), made only without a q01.carry.
const Made MADE[] = {
  { M_UNIT, MapID::Agridome, MapID::None, 0, 2, 135, 4 },
  { M_UNIT, MapID::Residence, MapID::None, 0, 2, 138, 4 },
  { M_UNIT, MapID::CommandCenter, MapID::None, 0, 2, 138, 7 },
  { M_UNIT, MapID::VehicleFactory, MapID::None, 0, 2, 143, 7 },
  { M_UNIT, MapID::StructureFactory, MapID::None, 0, 2, 148, 7 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 107, 14 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 108, 9 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 109, 25 },
  { M_UNIT, MapID::Lynx, MapID::Laser, 1, 2, 108, 8 },
  { M_UNIT, MapID::Lynx, MapID::Laser, 4, 2, 114, 11 },
  { M_UNIT, MapID::CommandCenter, MapID::None, 0, 2, 246, 9 },
  { M_UNIT, MapID::VehicleFactory, MapID::None, 0, 2, 241, 9 },
  { M_UNIT, MapID::Residence, MapID::None, 0, 2, 249, 9 },
  { M_UNIT, MapID::Agridome, MapID::None, 0, 2, 249, 6 },
  { M_UNIT, MapID::RobotCommand, MapID::None, 0, 2, 245, 7 },
  { M_UNIT, MapID::CommonOreSmelter, MapID::None, 0, 2, 251, 12 },
  { M_UNIT, MapID::CommonStorage, MapID::None, 0, 2, 251, 10 },
  { M_UNIT, MapID::Tokamak, MapID::None, 0, 2, 245, 14 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 249, 14 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 249, 17 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 2, 2, 249, 20 },
  { M_UNIT, MapID::Lynx, MapID::Laser, 1, 2, 240, 8 },
  { M_UNIT, MapID::Lynx, MapID::Laser, 4, 2, 239, 10 },
  { M_UNIT, MapID::Lynx, MapID::Laser, 2, 2, 249, 13 },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 56, 23, MineType::CommonOre, OreYield::Bar2, OreVariant::Low },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 114, 30, MineType::CommonOre, OreYield::Bar2, OreVariant::Random },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 109, 43, MineType::CommonOre, OreYield::Bar3, OreVariant::Low },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 103, 57, MineType::CommonOre, OreYield::Bar2, OreVariant::Low },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 121, 38, MineType::CommonOre, OreYield::Bar3, OreVariant::Random },
  { M_BEACON_RAW, MapID::None, MapID::None, 0, 0, 17, 10, MineType::CommonOre, OreYield(2), OreVariant(3) },
  { M_BEACON_RAW, MapID::None, MapID::None, 0, 0, 135, 58, MineType::CommonOre, OreYield(0), OreVariant(3) },
  { M_BEACON_RAW, MapID::None, MapID::None, 0, 0, 165, 7, MineType::CommonOre, OreYield(1), OreVariant(3) },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 213, 40, MineType::CommonOre, OreYield::Bar2, OreVariant::High },
  { M_BEACON_RAW, MapID::None, MapID::None, 0, 0, 241, 26, MineType::CommonOre, OreYield(0), OreVariant(3) },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 66, 5, MineType::Fumarole, OreYield::Random, OreVariant::Random },
  { M_BEACON, MapID::None, MapID::None, 0, 0, 195, 22, MineType::Fumarole, OreYield::Random, OreVariant::Random },
  { M_CARRY },
  { M_UNIT, MapID::CommandCenter, MapID::None, 0, 1, 17, 28 },
  { M_UNIT, MapID::Tokamak, MapID::None, 0, 1, 12, 46 },
  { M_UNIT, MapID::StructureFactory, MapID::None, 0, 1, 17, 24 },
  { M_UNIT, MapID::CommonOreSmelter, MapID::None, 0, 1, 22, 24 },
  { M_UNIT, MapID::CommandCenter, MapID::None, 0, 2, 116, 5 },
  { M_UNIT, MapID::Tokamak, MapID::None, 0, 2, 127, 61 },
  { M_UNIT, MapID::StructureFactory, MapID::None, 0, 2, 121, 5 },
  { M_UNIT, MapID::CommonOreSmelter, MapID::None, 0, 2, 112, 5 },
  { M_UNIT, MapID::CommonOreMine, MapID::None, 0, 2, 114, 30 },
  { M_UNIT, MapID::ConVec, MapID::None, 0, 1, 18, 21 },
  { M_UNIT, MapID::ConVec, MapID::None, 0, 1, 16, 21 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 0, 1, 23, 25 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 0, 1, 25, 25 },
  { M_UNIT, MapID::CargoTruck, MapID::None, 0, 1, 22, 21 },
  { M_UNIT, MapID::RoboSurveyor, MapID::None, 0, 1, 23, 27 },
  { M_UNIT, MapID::RoboMiner, MapID::None, 0, 1, 21, 29 },
  { M_UNIT, MapID::RoboMiner, MapID::None, 0, 1, 13, 28 },
  { M_UNIT, MapID::RoboDozer, MapID::None, 0, 1, 17, 31 },
};
// The stand-in carry-over's tubes (status-bar x, y), made only when there's no q01.carry.
const int STANDIN_TUBES[][2] = {
  {11,45}, {11,46}, {12,45}, {12,46}, {15,23}, {15,24}, {15,25}, {16,23}, {16,24}, {16,25}, {16,27}, {16,28},
  {17,23}, {17,24}, {17,25}, {17,26}, {17,27}, {17,28}, {17,29}, {18,23}, {18,24}, {18,25}, {18,27}, {18,28},
  {19,24}, {19,28}, {20,23}, {20,24}, {20,25}, {21,23}, {21,24}, {21,25}, {22,23}, {22,24}, {22,25}, {22,26},
  {23,23}, {23,24}, {23,25}, {24,24}, {110,4}, {110,5}, {110,6}, {111,4}, {111,5}, {111,6}, {112,4}, {112,5},
  {112,6}, {112,7}, {113,4}, {113,5}, {113,6}, {113,30}, {114,5}, {114,30}, {115,4}, {115,5}, {116,4}, {116,5},
  {116,6}, {117,4}, {117,5}, {118,5}, {119,4}, {119,5}, {119,6}, {120,4}, {120,5}, {120,6}, {121,4}, {121,5},
  {121,6}, {121,7}, {122,4}, {122,5}, {122,6}, {123,5}, {126,60}, {126,61}, {127,60}, {127,61},
};
// Where lava may flow (status-bar x1, y1, x2, y2).
const int LAVA_POSSIBLE[][4] = {
  {225,3,226,3}, {220,4,227,4}, {220,5,228,5}, {221,6,228,6}, {220,7,228,7}, {219,8,221,8}, {226,8,229,11},
  {216,9,221,9}, {215,10,221,10}, {215,11,222,11}, {214,12,222,12}, {226,12,228,12}, {214,13,228,13},
  {207,14,210,14}, {214,14,227,14}, {196,15,200,15}, {203,15,229,15}, {195,16,229,16}, {192,17,229,17},
  {191,18,229,18}, {190,19,229,20}, {191,21,230,21}, {198,22,231,22}, {198,23,244,23}, {200,24,245,24},
  {202,25,225,25}, {228,25,232,25}, {237,25,244,25}, {211,26,221,26}, {236,26,244,27}, {211,27,214,27},
  {218,27,222,27}, {220,28,222,28}, {237,28,248,28}, {252,28,253,28}, {236,29,256,29}, {241,30,256,32},
  {231,33,236,33}, {238,33,256,36}, {230,34,235,35}, {231,36,236,36}, {229,37,256,38}, {228,39,229,39},
  {233,39,256,39}, {232,40,256,40}, {232,41,239,41}, {246,41,249,41}, {254,41,256,41}, {230,42,237,42},
  {255,42,256,43}, {230,43,231,43}, {233,43,236,43}, {231,44,234,45}, {232,46,234,46},
};
// The stand-in carry-over's dozed cells (Q01.mis): status-bar x, y, cell type 21 (dozed, 0x15), tile. Made only when
// there's no q01.carry.
const int STANDIN_DOZED[][4] = {
  {109,3,21,409}, {110,3,21,409}, {111,3,21,409}, {112,3,21,409}, {113,3,21,409}, {114,3,21,409}, {115,3,21,409},
  {116,3,21,409}, {117,3,21,409}, {118,3,21,409}, {119,3,21,409}, {120,3,21,409}, {121,3,21,409}, {122,3,21,409},
  {123,3,21,409}, {109,4,21,409}, {114,4,21,409}, {118,4,21,409}, {123,4,21,409}, {109,5,21,409}, {109,6,21,409},
  {114,6,21,409}, {115,6,21,409}, {117,6,21,409}, {118,6,21,409}, {123,6,21,409}, {109,7,21,409}, {110,7,21,409},
  {111,7,21,409}, {113,7,21,409}, {114,7,21,409}, {118,7,21,409}, {119,7,21,409}, {120,7,21,409}, {122,7,21,409},
  {123,7,21,409}, {14,22,21,409}, {15,22,21,409}, {16,22,21,409}, {17,22,21,409}, {18,22,21,409}, {19,22,21,409},
  {20,22,21,409}, {21,22,21,409}, {22,22,21,409}, {23,22,21,409}, {24,22,21,409}, {14,23,21,409}, {19,23,21,409},
  {24,23,21,409}, {14,24,21,409}, {14,25,21,409}, {19,25,21,409}, {24,25,21,409}, {14,26,21,409}, {15,26,21,409},
  {16,26,21,409}, {18,26,21,409}, {19,26,21,409}, {20,26,21,409}, {21,26,21,409}, {23,26,21,409}, {24,26,21,409},
  {15,27,21,409}, {19,27,21,409}, {15,28,21,409}, {15,29,21,409}, {16,29,21,409}, {18,29,21,409}, {19,29,21,409},
  {112,29,21,409}, {113,29,21,409}, {114,29,21,409}, {115,29,21,409}, {112,30,21,409}, {115,30,21,409},
  {112,31,21,409}, {113,31,21,409}, {114,31,21,409}, {115,31,21,409}, {10,44,21,1670}, {11,44,21,1670},
  {12,44,21,1670}, {13,44,21,1670}, {10,45,21,1670}, {13,45,21,1670}, {10,46,21,1670}, {13,46,21,1670},
  {10,47,21,1670}, {11,47,21,1670}, {12,47,21,1670}, {13,47,21,1670}, {125,59,21,409}, {126,59,21,409},
  {127,59,21,409}, {128,59,21,409}, {125,60,21,409}, {128,60,21,409}, {125,61,21,409}, {128,61,21,409},
  {125,62,21,409}, {126,62,21,409}, {127,62,21,409}, {128,62,21,409},
};

// Player 1's Structure Factory kits by difficulty (0-based bays): a Residence and an Agridome on Easy,
// then Microwave Guard Posts in bays 2-5 (Easy, Normal) or 4-5 (Hard). Only the stand-in's factory gets them.
void SetKits(Unit f, int d) {
  if (d == 0) {
    SetFactoryCargo(f, 0, MapID::Residence);
    SetFactoryCargo(f, 1, MapID::Agridome);
  }
  const int first = (d == 2) ? 4 : 2;
  for (int bay = first; bay < 6; ++bay) SetFactoryCargo(f, bay, MapID::GuardPost, MapID::Microwave);
}

// The units and beacons in the order the original makes them, the carry-over at its point.
void MakeInOrder(int d) {
  for (const Made& t : MADE) {
    if (t.kind == M_CARRY) {
      // The carry-over point: q01.carry rebuilt ends the list (the rest is the stand-in's); without it, the
      // stand-in's tubes.
      if (gHaveCarry) {
        gCarryDifficulty = BuildCarryOver(gCarry);
        gFactoryCarried = true;
        return;
      }
      for (const auto& tb : STANDIN_TUBES) Game::CreateTube(STile(tb[0], tb[1]));
    } else if (t.kind == M_BEACON) {
      Game::CreateMine(S(t.x, t.y), t.mine, t.yield, t.variant);
    } else if (t.kind == M_BEACON_RAW) {
      // A beacon from q02.dll's own numbers (its beacon table, 0x11014890). Four of
      // its beacons have variant 3, which has no name and which the game keeps as given, drawing nothing; made as
      // Random each drew Rand(3), and every random number after differed (Eden's factories took other jobs at 44).
      CreateBeaconRaw(S(t.x, t.y), MapID::MiningBeacon, int(t.mine), int(t.yield), int(t.variant));
    } else {
      const Unit u = Make(t.type, t.player - 1, S(t.x, t.y), t.dir, t.weapon);
      if (t.type == MapID::StructureFactory && t.player == 1 && u.IsValid()) SetKits(u, d);
    }
  }
}

// Players 1-3: player 1's tech level, research, stores and colonists by difficulty, Eden's tech level
// and stores. Player 3 gets nothing.
void MakePlayers(int d) {
  // Player 1's colonists and stores, by difficulty.
  struct P1 { int workers, scientists, food, ore; };
  static const P1 p1[3] = { { 30, 8, 3000, 5000 }, { 26, 6, 3000, 5000 }, { 24, 5, 2000, 4000 } };
  _Player& h = Player[HUMAN];
  h.SetTechLevel(2);
  for (int tech : { 2114, 3201, 3408 }) MarkResearch(HUMAN, tech);
  h.SetCommonOre(p1[d].ore);
  h.SetFoodStored(p1[d].food);
  h.SetWorkers(p1[d].workers);
  h.SetScientists(p1[d].scientists);
  h.SetKids(0);
  // The kits went in with the stand-in's Structure Factory, or came with q01.carry's.
  h.CenterViewOn(S(17, 28));

  _Player& e = Player[EDEN];
  e.SetTechLevel(12);
  e.SetCommonOre(10000);
  e.SetFoodStored(10000);
}

// OnInit: the difficulty, q01.carry, the made list, the players, the setup's map edits, the difficulty check, then
// the mission's setup.
void OnInit() {
  int d = Difficulty();
  Log("Difficulty: %s", DifficultyName(d));
  gHaveCarry = LoadCarry("q01", gCarry);
  if (!gHaveCarry) Log("No q01.carry: the stand-in start");
  // The carried colony values, morale record and topics, before the setup.
  RestoreColony(gHaveCarry ? &gCarry : nullptr);
  MakeInOrder(d);
  MakePlayers(d);
  // The setup's own map edits, after its units (and the draws it makes for them): the vent's tiles before the
  // eruption, and cell type 6 (Impassible1) along the bottom row, from x 256 down to 0.
  InitialSetTile(S(222, 10), 1095);
  InitialSetTile(S(223, 10), 1107);
  InitialSetTile(S(222, 11), 1118);
  InitialSetTile(S(223, 11), 1129);
  for (int x = 256; x >= 0; --x) SetCellType(S(x, 64), 6);
  if (!gHaveCarry) {
    for (const auto& c : STANDIN_DOZED) {
      SetCellType(S(c[0], c[1]), c[2]);
      SetTile(S(c[0], c[1]), c[3]);
    }
  }
  // The fumarole's tile (0xE2, 0x15 in the DLL) is impassable too (0x11005780).
  SetCellType(S(195, 22), 6);
  Game::SetDaylightEverywhere(false);
  Game::SetDaylightMoves(true);
  Game::FreeMoraleLevel(AllPlayers);
  for (const auto& r : LAVA_POSSIBLE) SetLavaPossible(StatusRect(r[0], r[1], r[2], r[3]));

  // The difficulty check (0x11004A20): q01 played at another difficulty sets the mission's own (not the player's).
  // The DLL says it in a message box; here it's a message.
  if (gCarryDifficulty >= 0 && gCarryDifficulty <= 2 && gCarryDifficulty != d) {
    static const char* const lower[3] = { "easy", "medium", "hard" };
    Message(KeepText("You're cheating ! Difficulty reset to %s :-)", lower[gCarryDifficulty]));
    d = gCarryDifficulty;
  }
  SetupMission(d);
}

// The game's end has been seen and logged (and the carry-over written on a win).
bool gEnded = false;

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The research triggers' functions
// ---------------------------------------------------------------------------------------------------------------

// The game calls these by name when the research triggers fire. Done3401 etc. act once, so a second call is harmless.
MISSION_API void Research3401Done() { Done3401(); }
MISSION_API void Research3304Done() { Done3304(); }
MISSION_API void Research3305Done() { Done3305(); }

// ---------------------------------------------------------------------------------------------------------------
// The mission's exports
// ---------------------------------------------------------------------------------------------------------------

// The mission's start: a fresh state and fresh globals for this game, the placement, then OnInit.
MISSION_API ibool InitProc() {
  // Everything zero, then -1 for the groups, trigger and victory conditions not made yet, and the research flags
  // (not done).
  std::memset(&s, 0, sizeof(s));
  gEnded = false;
  gHaveCarry = false;
  gCarryDifficulty = -1;
  gFactoryCarried = false;
  gCarry = Json();
  s.allVehicles = -1;
  s.southMining = s.ga = s.gb = s.gc = s.gd = s.leaving = -1;
  for (int& v : s.vc) v = -1;
  s.research3401 = s.research3304 = s.research3305 = 1;
  LogStart("q02 (C++ Remake) v" REN_VERSION ": Outpost : Renegades - Onslaught");
  // The placement: players' colony, human or AI, colour.
  Player[0].GoPlymouth(); Player[0].GoHuman(); Player[0].SetColor(PlayerColor::Red);
  Player[1].GoEden();     Player[1].GoAI();    Player[1].SetColor(PlayerColor::Blue);
  Player[2].GoPlymouth(); Player[2].GoAI();    Player[2].SetColor(PlayerColor(6));   // Black
  OnInit();
  return 1;
}

// Every game cycle: the carry-over watch, the event runner, the play log, and the end of the game.
MISSION_API void AIProc() {
  // The carry-over watch, then the event runner.
  if (s.carryWatch && s.obj.AllWon()) {
    s.carryWatch = 0;
    SaveCarryOver("q02", s.d, "all the victory conditions met");
  }
  s.ev.Run(&FireEvent, &TestEvent);
  // The play log's lines for objectives met and failures; then the game's end (reason 3 is a win).
  s.obj.Poll();
  if (!gEnded && EndReason() != 0) {
    gEnded = true;
    Log("The game ended: reason %d", EndReason());
    if (EndReason() == 3) SaveCarryOver("q02", s.d, "the game reports the win");
  }
}

// A saved game holds the State as raw bytes.
REN_SAVE_REGIONS(s)

// The game's end: a won game writes the carry-over, unless AIProc has already seen the end.
MISSION_API void OnEndMission(OnEndMissionArgs*) {
  if (!gEnded && EndReason() == 3) {
    gEnded = true;
    SaveCarryOver("q02", s.d, "the game reports the win");
  }
}

// Where this differs from q02.dll, on purpose or for want of an exact match (../../findings/decompile/q02.md):
// - Measured against the DLL in the game: differs from tick 100 (player 1's common ore, two Cargo Trucks a tile
//   apart), from the stand-in carry-over or InitMap; not traced yet.
// - The start is rebuilt from q01.carry (which q01 writes when won) in place of Q01.mis; without one it's the
//   stand-in carry-over (q01 won at tick 2900 in the harness), with InitMap's moves of far-off vehicles already done.
//   The "You're cheating!" check is a message, not a message box. InitMap's distance is taken as 2 x tiles².
// - A failure condition the DLL lacks: lost with no Command Center and no ConVec.
// - Messages go to the message list: the DLL points "New mission objective..." at the first Standard Lab, and shows
//   the Council's "We've sent a team to pick you up" in a message box.
// - "Common Metals" in the metal objective; the DLL says "Commom".
// - "Closest" (the south base's ConVec, a repairer) is by straight-line tile distance, not ClosestEnumerator's.
// - East production's "full" test uses the group's unit count; the DLL calls ScGroup::UnitCount(0).
// - The tile events look for a unit whose tile is that tile; the DLL uses the game's LocationEnumerator.
// - The south base takes the closest ConVec out of the west rebuild group only when it's in it (the game faults on
//   removing a unit that isn't, findings/CRASH-LEADS.md 11).
// - No "GAME LOAD SUCCESSFUL" message after loading a saved game.
