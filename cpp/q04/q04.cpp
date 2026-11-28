// q04.cpp  -  Outpost : Renegades - Raid (C++ Remake)
//
// The mission: the campaign's last. Player 1 (the human, Plymouth) raids Plymouth's base (player 2, the AI) for its
// data, each taken by a unit reaching the building that holds it: the RPG data, the Rare Ore technologies, the
// Panther plans and the security codes (Scouts), and the scientists (the Evacuation Transport). The Spider prototype
// must survive. Destroying the Vehicle Factory or a Garage turns up the unit parts and a wrecked Panther hidden
// there, each with its own bring-it-to-the-entry objective. Eden (player 3) raids the same base in waves, its
// Scouts on fixed waypoints, and allies with player 1 partway. Player 4 only owns the wrecked Panther.
//
// A remake of the original q04.dll on TethysAPI. The DLL addresses each part comes from are in
// ../../findings/decompile/q04.md.
//
// Layout, in the order a game runs it:
// - InitProc: the placement (ApplyPlacement: player colours and races, the tubes), then OnInit (the players,
//   the beacons, player 2's base, player 1's start with the Lynx from q03.carry), then SetupMission (the hiding-place
//   draws, the groups, the objectives, the first events).
// - AIProc: the DLL's own event runner (Ren::Events), then the objectives' play log. The runner's callbacks and
//   tests are numbers (Fn, Kind), dispatched by Fire and Test. The scheduler (Ren::Scheduler) isn't needed: the only
//   watches outside the runner are the play log's, which Objectives::Poll does.
// - Everything kept between ticks is in the State struct `s`, saved raw by the game through GetSaveRegions.
//
// Tiles: P(x, y) is the DLL's own tile (the game's internal one; x + 32 on this 64-wide map), S(x, y) a status-bar
// tile (the DLL's x - 31, y + 1). LR(...) is the DLL's MAP_RECT, raw.

#include "Renegades.h"
#include "Carry.h"

using namespace Ren;

// Campaign mission 4, as the original q04.dll is: 4 players, map Q04.map, tech tree Q03.tek, max tech level 5, and
// a unit mission (player 1 starts with vehicles only).
EXPORT_OP2_MISSION_SCRIPT("Outpost : Renegades - Raid (C++ Remake)", MissionType::Campaign4, 4, "Q04.map", "Q03.tek", 5, true);

namespace {

// The players, 0-based as the game counts them: the human, Plymouth's base, Eden's raiders, the Panther's owner.
constexpr int HUMAN = 0, PLY = 1, EDEN = 2, WRECK = 3;   // players 1-4
// The entry point (DLL tile), where the escort objectives end: a 12x12 escape rect around it, and a circle marker.
constexpr int ENTRY_X = 0x46, ENTRY_Y = 0x78;            // 0x11011840
// Unit ids the per-unit tables below (holder, repairers) cover; a higher id isn't recorded.
constexpr int MAX_IDS = 4096;                            // unit ids kept in the tables below

// min and max for ints (no <algorithm> needed).
inline int Mn(int a, int b) { return a < b ? a : b; }
inline int Mx(int a, int b) { return a > b ? a : b; }

// LR (Renegades.h), the DLL's MAP_RECT raw: its own tiles, not clamped or wrapped. A Scout's leg at the north
// edge (0x56, 0) gives its escort the rows -2..2; wrapped, row -2 went to the bottom and the rect became rows
// 2-126, so the escort's Lynx counted as inside it and kept attacking where the original's were sent back
// (Normal, tick 8,835).
// The one-tile rect of a status-bar tile (through GameMap::At).
MapRect TileRect(int sx, int sy) { const Location a = GameMap::At(sx, sy); return MapRect(a.x, a.y, a.x, a.y); }

// Unit calls Renegades.h hasn't: each calls the game's own Unit method at its address in Outpost2.exe, and does
// nothing for a dead unit.
void SetDamage(Unit u, int n) {                          // Unit::SetDamage, 0x476200
  if (!u.IsLive()) return;
  using Fn = void(__thiscall*)(Unit*, int);
  reinterpret_cast<Fn>(0x476200)(&u, n);
}
void SetOppFiredUpon(Unit u, bool on) {                  // Unit::SetOppFiredUpon, 0x475F60
  if (!u.IsLive()) return;
  using Fn = void(__thiscall*)(Unit*, int);
  reinterpret_cast<Fn>(0x475F60)(&u, on ? 1 : 0);
}
// The entry point's escape trigger: the game's CreateEscapeTrigger (0x4796E0) for player 1, its 12x12 rect from
// ENTRY - 6 (raw DLL tiles). It fires when `count` of player 1's `type` (with that cargo and amount; -1 for any) are
// in the 12x12 rect around the entry point. Enabled, repeating, no trigger function.
Trigger EntryEscape(MapID type, int count, int cargo, int amount) {
  using Fn = Trigger FASTCALL(ibool, ibool, int, int, int, int, int, int, MapID, int, int, const char*);
  return OP2Thunk<0x4796E0, Fn>(true, false, HUMAN, ENTRY_X - 6, ENTRY_Y - 6, 12, 12, count, type, cargo, amount,
                                NoTrigger);
}
// A count trigger, compare ==, for the player's `type` with `cargo` (MapID::Any for any cargo). For the objectives'
// "exactly n" and "none left" conditions (enabled, not one-shot).
Trigger CountEq(MapID type, int count, int player0, MapID cargo = MapID::Any) {
  return CreateCountTrigger(type, cargo, CompareMode::Equal, count, NoTrigger, player0, false, true);
}

// ---------------------------------------------------------------------------------------------------------------
// The state, saved with the game
// ---------------------------------------------------------------------------------------------------------------

// What a condition event of the runner tests (Event::kind), read by Test; time events are Events::Time. Each
// event's own numbers are in Event::a:
// - K_COUNT, a count event (0x11006060): a[0] player, a[1] type, a[2] With, a[3] n, a[4] the Compare mode.
// - K_TILE, a tile event (0x11005C30): a unit of player a[0] on the DLL tile (a[1], a[2]); a[3] the scout's k, a[4]
//   its unit id. Passes the unit's id as the value.
// - K_LOSS, a loss event (0x11005D80): group a[0] down to a[1] units or fewer.
// - K_CARRY: every victory condition still standing has fired. K_LIGHTS (0x11001112): any of player 1's
//   vehicles has its lights on.
enum Kind { K_COUNT = 1, K_TILE, K_LOSS, K_CARRY, K_LIGHTS };
// The runner's callbacks (Event::fn), run by Fire. In groups:
// - time events: F_DOZE_STEP (every 400), F_REPAIRS (every 500), F_ASSAULT, F_REINFORCEMENTS, F_REBUILD, F_ESCORTS,
//   and F_LEG (a scout's next leg, 50 after it reached its waypoint; a[5] holds the scout's k, 1 or 2);
// - F_LEG_TILE, the K_TILE event: an Eden unit on a scout's waypoint; if it's the Scout, F_LEG is scheduled;
// - count and loss events: F_START_DOZING, F_GARAGE_LOST, F_PARTS_LOADED, F_PANTHER_TAKEN, F_ESCORTS_AGAIN (Eden
//   has no Scouts: the escorts again in 2200, 0x11002765), F_ASSAULT_BEATEN;
// - player 2's building-loss checks (0x11003B6B-0x11003C58), F_RARE_LOST to F_VF_LOST: lose when the building
//   held loot not yet taken; F_SCOUT_LOST: player 1's last Scout gone before the four data are taken (0x11003D6A);
// - F_SAVE_WIN, the K_CARRY event (write the win marker); F_ATTACK, the K_LIGHTS event (the attack group attacks,
//   0x11003241).
enum Fn {
  F_DOZE_STEP = 1, F_REPAIRS, F_ASSAULT, F_REINFORCEMENTS, F_REBUILD, F_ESCORTS, F_LEG, F_LEG_TILE, F_START_DOZING,
  F_GARAGE_LOST, F_PARTS_LOADED, F_PANTHER_TAKEN, F_ESCORTS_AGAIN, F_ASSAULT_BEATEN, F_RARE_LOST, F_ROBOT_LOST,
  F_CC_LOST, F_STD_LOST, F_UNI_LOST, F_ADV_LOST, F_VF_LOST, F_SCOUT_LOST, F_SAVE_WIN, F_ATTACK,
};
// What a count also checks (Count's `with`): nothing, the Microwave weapon, or Wreckage cargo
// (the unit parts in a truck).
enum With { W_NONE = 0, W_MICROWAVE, W_WRECKAGE };

// Everything the mission keeps between ticks, saved with the game (GetSaveRegions): plain ints, no pointers.
// Units, groups and events are kept by id; 0 stands for none.
struct State {
  int d;                                                 // 0x11017004: the difficulty, 0 Easy, 1 Normal, 2 Hard
  // The loot taken: RPG data, Rare Ore tech, Panther plans, security codes, scientists.
  int gotRpg, gotRare, gotPanther, gotCodes, gotSci;    // 0x110178CC-0x110178D0
  // partsMade 0x110178D1, pantherMade 0x110178D2: each made once. allied 0x110178D4: Eden allied with player 1.
  // beaten 0x110178D5: the current assault is beaten. waves 0x110170C4: assaults beaten. rearms 0x110170C8: escort
  // re-arms made. doze 0x110170B8: the dozing step (the rect being dozed is Doze(doze + 1)).
  int partsMade, pantherMade, allied, beaten, waves, rearms, doze;
  int wp[3];                                             // [1], [2]: the Eden scouts' waypoint indexes
  // The kept units (ids, 0 for none): player 2's starting ConVec 0x11017044, Structure Factory 0x11017040, first
  // Vehicle Factory 0x11017038, Robo-Dozer 0x11017048, Garages 0x1101700C and 0x11017010, player 1's Evacuation
  // Transport 0x11017014, the RPG data's Advanced Lab 0x1101701C, the codes' building 0x11017018 and its type (for
  // the id-reuse check), Eden's Scouts [1] 0x1101704C and [2] 0x11017050.
  int convec, sf, vf, dozer, garage1, garage2, evac, rpgLab, codes, codesType, scouts[3];
  // The hiding-place draws: partsPlace 0x110170A0 and pantherPlace 0x110170A4 (0 Vehicle Factory, 1 first Garage,
  // 2 second Garage), rpg 0x110170AC (1: the first Advanced Lab), sci 0x110170B4 (1: Standard Lab, 0: University),
  // codesPlace 0x110170B0 (0 Robot Command, 1 and 2 the Command Centers). The parts' DLL tile 0x11017094 and the
  // tile index there before the wreck 0x1101709C.
  int partsPlace, pantherPlace, rpg, sci, codesPlace, partsX, partsY, partsTile;
  // The groups (ids): player 2's mining north 0x11017058, south 0x1101705C, rare 0x11017060, base builders
  // 0x11017064, rebuilders 0x11017068, defence 0x11017074, attack 0x11017078, factory 0x1101706C; Eden's assault
  // 0x1101707C, escorts 0x11017080 and 0x11017084; player 2's late guard 0x11017088.
  int miningN, miningS, miningRare, builders, rebuilders, defence, attack, factory, assault, escortA, escortB,
      lateGuard;
  // The kept events (ids, 0 for none): the dozing 0x110178D8, the escort timer 0x110178E4, the scouts' legs [1]
  // 0x110178DC and [2] 0x110178E0. Kept to cancel them.
  int evDozing, evEscortTimer, evLeg[3];
  int holder[MAX_IDS];                                   // the group (id + 1) each unit was last given to
  // The repair AI's table (0x11011934): the vehicle sent to each building, by building id and 1-based player.
  int repairers[MAX_IDS * 7];                            // repairers[b.id * 7 + p - 1]: unit id + 1
  // winSaved: not used. ev: the DLL's event list (Ren::Events). obj: the victory and failure conditions, for the
  // play log and the win marker.
  int winSaved;
  Events     ev;
  Objectives obj;
};

// The one State.
State s;

// A Unit from a kept id.
Unit U(int id) { return Unit(id); }

// KeptLive (Renegades.h) on the Scouts: a DLL's kept Unit clears itself the first time it's checked after the
// unit dies. Normal: Scout A (86) died at 11,656, its leg-tile callback checked it at 12,867 (0x11002134) and
// cleared the slot, and at 16,015 the escort made a new Scout A; kept, the id had gone to a player-1 Cargo Truck
// and counted as the Scout.

// One unit on the DLL tile itself, lights on unless
// `lights` is false. Directions are the game's 0-7 from East clockwise (2 South, 6 North).
Unit MakeU(MapID type, int player0, Location at, int dir = 0, MapID weapon = MapID::None, bool lights = true) {
  return Make(type, player0, at, dir, weapon, lights);
}

// Whether the unit is among the group's units now.
bool IsMember(int g, Unit u) {
  UnitList list;
  GroupUnits(g, list);
  for (Unit v : list) if (v == u) return true;
  return false;
}
// Gives the unit to the group. q04.dll takes every unit with the game's TakeUnit alone and never removes one (10
// TakeUnit calls, no RemoveUnit), so a unit can stay on its old group's list, which still counts and orders it, as in
// q03 (findings/decompile/q03.md, "How the DLL works its groups"). The holder is kept as a record only. `isNil`: no
// unit, so nothing happens.
void Take(int group, Unit u, bool isNil = false) {
  if (isNil || !GroupValid(group)) return;
  const int id = u.GetID();
  if (u.IsValid()) ScGroup(group).TakeUnit(u);
  if (id >= 0 && id < MAX_IDS) s.holder[id] = group + 1;
}
// Take for a kept id: id 0 is no unit.
void TakeId(int group, int id) { Take(group, Unit(id), id == 0); }

// The DLL's count compare modes: 0 ==, 1 <=, 2 >=, 3 <, 4 >; `a` the count, `b` the reference.
bool Compare(int mode, int a, int b) {
  switch (mode) {
    case 0: return a == b;
    case 1: return a <= b;
    case 2: return a >= b;
    case 3: return a < b;
    default: return a > b;
  }
}

// The player's units of the type (0x11005DF0, 0x11005F10); with `with`, only those whose weapon or truck cargo has
// that name (NameOf, CargoName), either one matching.
int Count(int player0, MapID type, int with) {
  if (with == W_NONE) return UnitCount(player0, type);
  const char* name = (with == W_MICROWAVE) ? "Microwave" : "Wreckage";
  UnitList list;
  Units(player0, type, list);
  int n = 0;
  for (Unit v : list) {
    if (std::strcmp(NameOf(v.GetWeapon()), name) == 0 || std::strcmp(CargoName(v.GetTruckCargo().cargoType), name) == 0)
      ++n;
  }
  return n;
}

// ---------------------------------------------------------------------------------------------------------------
// The DLL's events (Ren::Events): count, tile, loss and time events
// ---------------------------------------------------------------------------------------------------------------
//
// Each pass of the runner runs from the newest event to the oldest. A new event is skipped by the first pass that
// visits it, so one made during a pass first runs two passes later, one made in the setup on the second pass. A time
// event's wait is drawn (GetRand) when it's made, so making events moves the random numbers: keep the order they are
// made in here. Each maker returns the event's id, 0 when the list is full.

// A one-shot time event, due min + GetRand(max - min) ticks from now. `arg` goes in a[5].
int Once(int min, int max, int fn, int arg = 0) {
  Event* e = s.ev.AddTime(true, min, max, fn);
  if (!e) return 0;
  e->a[5] = arg;
  return e->id;
}
// A time event due again after each run (the next wait drawn after the callback).
int Repeating(int min, int max, int fn) {
  Event* e = s.ev.AddTime(false, min, max, fn);
  return e ? e->id : 0;
}
// A count event: fires once when Compare(compare, Count(...), n) holds.
int CountEvent(int player0, MapID type, int with, int n, int compare, int fn) {   // 0x11006060, one-shot
  Event* e = s.ev.Add(K_COUNT, fn, true);
  if (!e) return 0;
  e->a[0] = player0; e->a[1] = int(type); e->a[2] = with; e->a[3] = n; e->a[4] = compare;
  return e->id;
}
// A loss event: fires once when the group is down to a share of what it has now: mode 2 three
// quarters, 3 half, else none. An empty group fires at once (0 <= 0).
int LossEvent(int group, int mode, int fn) {                                       // 0x11005D80
  const int n = GroupCount(group);
  const int left = (mode == 2) ? (n * 3) / 4 : (mode == 3) ? n / 2 : 0;
  Event* e = s.ev.Add(K_LOSS, fn, true);
  if (!e) return 0;
  e->a[0] = group; e->a[1] = left;
  return e->id;
}

// ---------------------------------------------------------------------------------------------------------------
// Losing, and the loot
// ---------------------------------------------------------------------------------------------------------------

// The mission is lost 10 ticks later (a failure condition on a 10-tick time trigger).
void Lose() {                                            // 0x11003477
  Failure(s.obj, CreateTimeTrigger(10, NoTrigger, true, true), "something the raid needed was lost");
}
// Whether the four Scout data are taken (the scientists aren't counted).
bool AllData() { return s.gotRpg && s.gotRare && s.gotPanther && s.gotCodes; }
// A new objective's message, with sound 0x7A, the DLL's "new objective" sound.
void NewObjective(const char* text) { Message(text, 0x7A); }   // 0x11003250

// Renegades' own voice lines. Its extra.vol replaced the game's sounds 178-184 (savnt228-234);
// the release ships them as ren228.wav-ren234.wav beside the mission, so the message goes silent and the line plays
// from ren<id + 50>.wav. Any other id is a stock sound, played with the message. A missing WAV
// plays nothing.
void Voice(const char* text, int id) {
  if (id >= 178 && id <= 184) {
    MessageSilent(text);
    char file[32];
    std::snprintf(file, sizeof(file), "ren%d.wav", id + 50);
    PlayWav(file);
  } else {
    Message(text, id);
  }
}

// Writes q04.carry holding only the win, for the Renegades loader. A game started by op2launcher
// never tells the script it ended, so the loader takes a q04.carry written since the launch as the win.
void SaveWin(const char* why) {
  const bool ok = SaveCarry("q04", "{\"mission\":\"q04\",\"won\":true}");
  Log("Win marker q04.carry (%s): %s", why, ok ? "saved" : "not saved");
}

// A truck has the parts. The parts' tile is put back; from now on, losing every truck with
// Wreckage cargo (cargo 9) loses the mission.
void PartsLoaded() {                                     // 0x11004027
  SetTile(P(s.partsX, s.partsY), s.partsTile);
  Failure(s.obj, CountEq(MapID::CargoTruck, 0, HUMAN, MapID(9)), "no truck with the unit parts");
}

// The unit parts appear, once, when the building hiding them falls. A wreck (tech 0, visible) on the
// drawn tile, with tile 0x66F and cell type 4 there; then the objective to bring a truck carrying them (cargo 9,
// Wreckage, amount 1) to the entry, the watch for them being loaded, and a failure if player 1 has no truck left.
void MakeParts() {                                       // 0x11003E72
  if (s.partsMade) return;
  const Location at = P(s.partsX, s.partsY);
  // The wreck with tech 0, as the DLL makes it (CreateWreck, 0x11003EA9). TethysAPI's Game::CreateWreckage makes
  // none outside 8000-12095, which would leave no parts to pick up.
  CreateWreckRaw(at, 0, true);
  SetTile(at, 0x66F);
  SetCellType(at, 4);
  Victory(s.obj, EntryEscape(MapID::CargoTruck, 1, 9, 1), "Bring unit parts to entry point");
  CountEvent(HUMAN, MapID::CargoTruck, W_WRECKAGE, 1, 0, F_PARTS_LOADED);
  Failure(s.obj, CountEq(MapID::CargoTruck, 0, HUMAN), "no Cargo Truck");
  NewObjective("New objective");
  s.partsMade = 1;
}

// Player 1 has the Microwave Panther (taken over from player 4). The objective to bring it to the
// entry, and a failure once player 1 has no Microwave Panther.
void PantherTaken() {                                    // 0x11003D79
  Victory(s.obj, EntryEscape(MapID::Panther, 1, -1, -1), "Escort Panther to entry point");
  Failure(s.obj, CountEq(MapID::Panther, 0, HUMAN, MapID::Microwave), "the Panther lost");
  NewObjective("New objective");
}

// The wrecked Panther appears, once, on the DLL tile: player 4's Microwave Panther facing East,
// damaged 250, EMPed for good and not offensive (op2extra's SetEMPticks(-1) and SetOffensive(false)). A watch for
// player 1 having more than 0 Microwave Panthers (compare 4, >) then runs PantherTaken.
void MakePanther(int x, int y) {                         // 0x11003FB2
  if (s.pantherMade) return;
  Unit p = MakeU(MapID::Panther, WRECK, P(x, y), 0, MapID::Microwave);
  SetDamage(p, 250);
  SetEMP(p, -1);
  SetOffensive(p, false);
  CountEvent(HUMAN, MapID::Panther, W_MICROWAVE, 0, 4, F_PANTHER_TAKEN);
  s.pantherMade = 1;
}

// Player 2 has no Vehicle Factory. Lost if the Panther plans weren't taken (they were in it); else the
// parts and the Panther hidden there appear. pantherPlace 3 (the hard-only second factory) is never drawn here.
void VfLost() {                                          // 0x110040A2
  if (!s.gotPanther) Lose();
  if (s.partsPlace == 0) MakeParts();
  if (s.pantherPlace == 0) MakePanther(0x40, 0x2E);
  else if (s.pantherPlace == 3) MakePanther(0x3A, 0x1A);
}

// Player 2 lost a Garage (watched only after gotPanther). What each dead Garage hid appears. Each
// Garage is checked as the DLL checks it, with the game's IsLive, which clears its slot (KeptLive), not by type.
void GarageLost() {                                      // 0x1100415C
  if (!KeptLive(s.garage1)) {                            // 0x11004168
    if (s.partsPlace == 1) MakeParts();
    if (s.pantherPlace == 1) MakePanther(0x42, 0x24);
  }
  if (!KeptLive(s.garage2)) {                            // 0x11004195
    if (s.partsPlace == 2) MakeParts();
    if (s.pantherPlace == 2) MakePanther(0x42, 0x27);
  }
}

// The special targets' trigger functions (exported below under the names Target passes). The decoys' gotNothing,
// then the loot: each sets its flag and says so (0xB2-0xB8 are Renegades' voice lines, 0x59 and 0xA0 stock sounds).
// gotRPG 0x11003279, gotRareOre 0x11003298, gotCodes 0x11003458.
void GotNothing() { Message("Nothing found.", 0x59); }
void GotRPG()     { s.gotRpg = 1;  Voice("Retrieved RPG data.", 0xB6); }
void GotRareOre() { s.gotRare = 1; Voice("Retrieved Rare Ore technologies", 0xB4); }
void GotCodes()   { s.gotCodes = 1; Message("Retrieved security codes.", 0xA0); }
// gotPanther (0x110032B7): also the new objectives to destroy player 2's Garages and Vehicle Factories, and a watch
// for each Garage lost (fewer than 2, then fewer than 1) that turns up what it hid.
void GotPanther() {
  s.gotPanther = 1;
  Voice("Retrieved Panther design plans", 0xB6);
  Victory(s.obj, CountEq(MapID::Garage, 0, PLY), "Destroy garages");
  CountEvent(PLY, MapID::Garage, W_NONE, 2, 3, F_GARAGE_LOST);
  CountEvent(PLY, MapID::Garage, W_NONE, 1, 3, F_GARAGE_LOST);
  Victory(s.obj, CountEq(MapID::VehicleFactory, 0, PLY), "Destroy vehicle factories");
  NewObjective("Destroy all vehicle factories and garages");
}
// gotScientists (0x110033C1): the Evacuation Transport carries them (cargo 5); the new objective is to bring it to
// the entry.
void GotScientists() {
  s.gotSci = 1;
  Voice("Scientists captured", 0xB2);
  SetKit(U(s.evac), MapID::Lynx);                        // the DLL's SetCargo(5, 0)
  Victory(s.obj, EntryEscape(MapID::EvacuationTransport, 1, 5, 0), "Escort scientists to entry point");
  NewObjective("New objective");
}

// ---------------------------------------------------------------------------------------------------------------
// Player 2: groups, mining, dozing, reinforcements, rebuild
// ---------------------------------------------------------------------------------------------------------------

// The Robo-Dozer's rects (0x11011790), cleared one after another, each twice: steps i1 1-6.
MapRect Doze(int i1) {
  switch (i1) {
    case 1: case 2: return LR(0x48, 0x53, 0x49, 0x5B);
    case 3: case 4: return LR(0x2E, 0x2B, 0x2F, 0x2E);
    default:        return LR(0x59, 0x24, 0x5C, 0x26);
  }
}

// When the dozer is idle, it starts on the next rect; the event cancels itself after the last.
// The DLL keeps ordering whatever unit now has the dozer's id, and an order to doze given to another unit crashed
// the game (findings/CRASH-LEADS.md 12). So the dozing stops once the id isn't player 2's Robo-Dozer.
void DozingStep() {                                      // 0x11002080, every 400
  const Unit dz(s.dozer);
  if (!(AliveAs(s.dozer) && dz.GetType() == MapID::RoboDozer && dz.GetOwner() == PLY)) {
    s.ev.Cancel(s.evDozing);
    s.evDozing = 0;
    return;
  }
  // Command 1 is Doze: still at it.
  if (Command(dz) == 1) return;
  // Doze(doze + 1) is the next rect; when doze + 2 is past step 6, this was the last.
  s.doze += 1;
  if (s.doze + 1 <= 6) { Unit d = dz; if (d.IsLive()) d.DoDoze(Doze(s.doze + 1)); }
  if (!(s.doze + 2 <= 6)) {
    s.ev.Cancel(s.evDozing);
    s.evDozing = 0;
  }
}

// Player 2 has a Robo-Dozer (count == 1). It dozes the first rect; the steps follow every 400.
void StartDozing() {                                     // 0x11001FFE
  UnitList list;
  Units(PLY, MapID::RoboDozer, list);
  s.dozer = list.First().GetID();
  if (list.n == 0) return;
  Unit d(s.dozer);
  if (d.IsLive()) d.DoDoze(Doze(1));
  s.evDozing = Repeating(400, 400, F_DOZE_STEP);
  s.doze = 0;
}

// A tube line recorded as 0x110014B0 records it, in status-bar tiles. A line that isn't straight goes along x, then
// along y from the corner, so the corner is recorded twice, as the DLL does.
void RecordLine(int group, int x1, int y1, int x2, int y2) {
  if (x1 != x2 && y1 != y2) {
    RecordLine(group, x1, y1, x2, y1);
    RecordLine(group, x2, y1, x2, y2);
    return;
  }
  const int dx = (x2 > x1) ? 1 : (x2 < x1) ? -1 : 0;
  const int dy = (y2 > y1) ? 1 : (y2 < y1) ? -1 : 0;
  int x = x1, y = y1;
  BuildingGroup(group).RecordTube(S(x, y));
  while (x != x2 || y != y2) {
    x += dx;
    y += dy;
    BuildingGroup(group).RecordTube(S(x, y));
  }
}

// A layout's entries: a building on a tile, a tube line from (x1, y1) to (x2, y2), a Guard Post with its weapon.
struct Placed { int x, y; MapID type; };
struct Line { int x1, y1, x2, y2; };
struct Post { int x, y; MapID weapon; };

// Player 2's layouts (0x11010598, 0x110105D8), status-bar tiles: what the base builders keep standing (0x110016A0).
// Both are recorded at every difficulty, so player 2's ConVecs go on to build the hard layout's tubes and RPG
// Guard Posts too.
const Placed LAYOUT_STRUCTURES[] = {
  { 30, 31, MapID::CommandCenter }, { 35, 31, MapID::StructureFactory }, { 22, 22, MapID::Tokamak },
  { 50, 43, MapID::Tokamak }, { 50, 36, MapID::Tokamak }, { 41, 94, MapID::CommonOreMine },
  { 58, 41, MapID::CommonOreMine }, { 20, 47, MapID::RareOreSmelter }, { 60, 31, MapID::CommandCenter },
  { 60, 34, MapID::CommonOreSmelter }, { 11, 42, MapID::CommonOreMine }, { 33, 47, MapID::VehicleFactory },
  { 24, 53, MapID::Residence }, { 30, 28, MapID::RobotCommand }, { 40, 81, MapID::CommonOreSmelter },
  { 28, 37, MapID::Agridome }, { 26, 31, MapID::StandardLab }, { 40, 34, MapID::AdvancedLab },
  { 27, 34, MapID::Residence }, { 32, 36, MapID::Nursery }, { 42, 39, MapID::University },
  { 24, 57, MapID::Residence }, { 27, 45, MapID::Agridome }, { 27, 52, MapID::AdvancedLab },
};
const Line LAYOUT_TUBES[] = { { 30, 31, 40, 41 }, { 30, 41, 40, 41 }, { 23, 47, 30, 31 }, { 34, 65, 25, 47 },
                              { 41, 81, 34, 65 } };
const Post LAYOUT_POSTS[] = { { 41, 90, MapID::Microwave }, { 29, 33, MapID::Microwave }, { 24, 45, MapID::Microwave },
                              { 40, 30, MapID::Microwave }, { 20, 50, MapID::Microwave }, { 13, 44, MapID::Microwave } };
const Line HARD_TUBES[] = { { 41, 90, 40, 83 }, { 44, 94, 41, 90 }, { 35, 97, 41, 94 }, { 42, 81, 42, 78 },
                            { 14, 44, 24, 47 }, { 23, 67, 25, 65 } };
const Post HARD_POSTS[] = { { 45, 94, MapID::RPG }, { 41, 41, MapID::RPG }, { 42, 77, MapID::RPG },
                            { 32, 28, MapID::RPG }, { 22, 67, MapID::RPG }, { 35, 97, MapID::RPG } };

// Player 2's AI groups and Eden's (empty until used). The Structure Factory gets a Vehicle Factory
// kit in bay 0. The base builders take it and the new ConVec and record both layouts; the factory reinforces the
// groups, each with its priority; the defence guards the base. The groups are made in the DLL's order.
void MakeGroups() {                                      // 0x11002B0D
  s.convec = MakeU(MapID::ConVec, PLY, P(0x42, 0x2E), 0).GetID();
  s.sf = FirstBuilding(PLY, MapID::StructureFactory).GetID();
  s.vf = FirstBuilding(PLY, MapID::VehicleFactory).GetID();
  if (s.sf) SetFactoryCargo(U(s.sf), 0, MapID::VehicleFactory);
  s.miningN = NewMiningGroup(PLY);
  s.miningS = NewMiningGroup(PLY);
  s.miningRare = NewMiningGroup(PLY);
  s.builders = NewBuildingGroup(PLY);
  ScGroup(s.builders).SetTargCount(MapID::ConVec, MapID::None, 2);
  ScGroup(s.builders).SetTargCount(MapID::Earthworker, MapID::None, 1);
  ScGroup(s.builders).SetTargCount(MapID::RoboDozer, MapID::None, 1);
  BuildingGroup(s.builders).SetRect(LR(0x3E, 0x20, 0x44, 0x21));
  TakeId(s.builders, s.sf);
  TakeId(s.builders, s.convec);
  for (const Placed& p : LAYOUT_STRUCTURES) BuildingGroup(s.builders).RecordBuilding(S(p.x, p.y), p.type, MapID::None);
  for (const Line& l : LAYOUT_TUBES) RecordLine(s.builders, l.x1, l.y1, l.x2, l.y2);
  for (const Post& gp : LAYOUT_POSTS)
    BuildingGroup(s.builders).RecordBuilding(S(gp.x, gp.y), MapID::GuardPost, WeaponFor(MapID::GuardPost, gp.weapon));
  for (const Line& l : HARD_TUBES) RecordLine(s.builders, l.x1, l.y1, l.x2, l.y2);
  for (const Post& gp : HARD_POSTS)
    BuildingGroup(s.builders).RecordBuilding(S(gp.x, gp.y), MapID::GuardPost, WeaponFor(MapID::GuardPost, gp.weapon));
  s.rebuilders = NewBuildingGroup(PLY);
  BuildingGroup(s.rebuilders).SetRect(LR(0x3E, 0x20, 0x44, 0x21));
  ScGroup(s.rebuilders).SetLights(true);
  s.defence = NewFightGroup(PLY);
  ScGroup(s.defence).SetTargCount(MapID::Lynx, MapID::Microwave, 4);
  ScGroup(s.defence).SetTargCount(MapID::Lynx, MapID::RPG, 2);
  ScGroup(s.defence).SetTargCount(MapID::Panther, MapID::Microwave, 3);
  ScGroup(s.defence).SetTargCount(MapID::Panther, MapID::RPG, 1);
  FightGroup(s.defence).DoGuardRect();
  FightGroup(s.defence).SetRect(LR(0x37, 0x19, 0x4C, 0x29));
  FightGroup(s.defence).AddGuardedRect(LR(0x2E, 0x2A, 0x42, 0x31));
  FightGroup(s.defence).AddGuardedRect(LR(0x36, 0x31, 0x3C, 0x3A));
  FightGroup(s.defence).SetAttackType(MapID::Lynx);
  s.attack = NewFightGroup(PLY);
  ScGroup(s.attack).SetTargCount(MapID::Lynx, MapID::Microwave, 4);
  ScGroup(s.attack).SetTargCount(MapID::Lynx, MapID::RPG, 1);
  s.factory = NewBuildingGroup(PLY);
  TakeId(s.factory, s.vf);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.defence), 2000);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.miningN), 1000);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.miningS), 1000);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.miningRare), 500);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.builders), 4000);
  BuildingGroup(s.factory).RecordVehReinforceGroup(ScGroup(s.attack), 8000);
  s.assault = NewFightGroup(EDEN);
  FightGroup(s.assault).SetRect(LR(0x52, 0xB, 0x59, 0xE));
  s.escortA = NewFightGroup(EDEN);
  FightGroup(s.escortA).SetRect(LR(0x4A, 0x16, 0x4F, 0x19));
  ScGroup(s.escortA).SetLights(false);
  s.escortB = NewFightGroup(EDEN);
  FightGroup(s.escortB).SetRect(LR(0x4A, 0x16, 0x4F, 0x19));
  ScGroup(s.escortB).SetLights(false);
  s.lateGuard = NewFightGroup(PLY);
  // The dozing starts once the factory has made player 2 a Robo-Dozer.
  CountEvent(PLY, MapID::RoboDozer, W_NONE, 1, 0, F_START_DOZING);
}

// The first two of player 2's buildings of a type, sorted north (smaller y) then south.
void Pair(MapID type, Unit& a, Unit& b) {
  UnitList list;
  Buildings(PLY, type, list);
  a = (list.n > 0) ? list[0] : Unit();
  b = (list.n > 1) ? list[1] : Unit();
  if (list.n > 1 && SY(b) < SY(a)) { const Unit t = a; a = b; b = t; }
}

// Player 2's mining (0x11001D50). The north and south common pairs and the rare pair get their mining
// groups (each waits by the other pair's smelter, as the DLL has it). The trucks by where they stand: y 0x51 and
// south to the south group, else x 0x51 and east to the north group, else the rare group.
void Mining() {
  Unit mineN, mineS, smelterN, smelterS;
  Pair(MapID::CommonOreMine, mineN, mineS);
  Pair(MapID::CommonOreSmelter, smelterN, smelterS);
  const Unit rareMine = FirstBuilding(PLY, MapID::RareOreMine);
  const Unit rareSmelter = FirstBuilding(PLY, MapID::RareOreSmelter);
  if (mineN.IsValid() && smelterN.IsValid()) MiningGroup(s.miningN).Setup(mineN, smelterN, LR(0x47, 0x50, 0x4A, 0x53));
  ScGroup(s.miningN).SetTargCount(MapID::CargoTruck, MapID::None, 2);
  if (mineS.IsValid() && smelterS.IsValid()) MiningGroup(s.miningS).Setup(mineS, smelterS, LR(0x5B, 0x21, 0x5E, 0x24));
  ScGroup(s.miningS).SetTargCount(MapID::CargoTruck, MapID::None, 3);
  if (rareMine.IsValid() && rareSmelter.IsValid())
    MiningGroup(s.miningRare).Setup(rareMine, rareSmelter, LR(0x30, 0x2E, 0x32, 0x31));
  ScGroup(s.miningRare).SetTargCount(MapID::CargoTruck, MapID::None, 2);
  UnitList trucks;
  Units(PLY, MapID::CargoTruck, trucks);
  for (Unit t : trucks) {
    if (IY(t) < 0x51) Take(IX(t) < 0x51 ? s.miningRare : s.miningN, t);
    else              Take(s.miningS, t);
  }
}

// The attack group patrols the route (0x11011898) and starts with two Microwave Lynx.
void Patrol() {                                          // 0x11001F88
  const Location route[] = { P(0x4C, 0x1A), P(0x36, 0xE), P(0x2F, 0x45), P(0x48, 0x67), P(0x5A, 0x4B), P(0x4C, 0x25) };
  SetPatrol(s.attack, route, 6);
  Take(s.attack, MakeU(MapID::Lynx, PLY, P(0x4B, 0x1C), 0, MapID::Microwave));
  Take(s.attack, MakeU(MapID::Lynx, PLY, P(0x38, 0x23), 0, MapID::Microwave));
}

// For the rebuild: a ConVec with a kit of `type` comes in on the west edge at (0x20, y). Mode 1: it joins the base
// builders. Else it joins the rebuilders, which record the building at (ax, ay).
void Kit(MapID type, int y, int mode, int ax, int ay) {  // 0x110027EB
  Unit cv = MakeU(MapID::ConVec, PLY, P(0x20, y), 0);
  SetKit(cv, type);
  if (mode == 1) {
    Take(s.builders, cv);
  } else {
    Take(s.rebuilders, cv);
    BuildingGroup(s.rebuilders).RecordBuilding(P(ax, ay), type, MapID::None);
  }
}

// The rebuild (0x1100294D), 300 ticks after the reinforcements. Robo-Miners for missing mines, then
// ConVecs with kits for a missing west Command Center (at x 0x3D), Structure Factory, Tokamak and Vehicle Factory,
// in that order, then more Vehicle Factory kits up to 3 ConVecs. `convecs` is player 2's ConVecs plus those sent;
// with few of them, the Structure Factory's and Tokamak's kits go to the base builders instead.
void Rebuild() {
  int convecs = Count(PLY, MapID::ConVec, W_NONE);
  bool ccWest = false;
  {
    UnitList ccs;
    Buildings(PLY, MapID::CommandCenter, ccs);
    for (Unit b : ccs) if (IX(b) == 0x3D) { ccWest = true; break; }
  }
  const int sfs = Count(PLY, MapID::StructureFactory, W_NONE), vfs = Count(PLY, MapID::VehicleFactory, W_NONE);
  const int toks = Count(PLY, MapID::Tokamak, W_NONE);
  const int mines = Count(PLY, MapID::CommonOreMine, W_NONE);
  if (mines < 2) MakeU(MapID::RoboMiner, PLY, P(0x21, 0x10), 0);
  if (mines < 1) MakeU(MapID::RoboMiner, PLY, P(0x21, 0xF), 0);
  if (!ccWest) {
    Kit(MapID::CommandCenter, 0xE, 2, 0x3D, 0x1E);
    convecs += 1;
  }
  if (sfs == 0) {
    Kit(MapID::StructureFactory, 0xF, convecs > 0 ? 2 : 1, 0x42, 0x1E);
    convecs += 1;
  }
  if (toks == 0) {
    Kit(MapID::Tokamak, 0x10, convecs > 1 ? 2 : 1, 0x35, 0x15);
    convecs += 1;
  }
  if (vfs == 0) {
    if (convecs < 3) {
      Kit(MapID::VehicleFactory, 0x10, 2, 0x39, 0x1A);
      convecs += 1;
    } else {
      BuildingGroup(s.rebuilders).RecordBuilding(P(0x39, 0x1A), MapID::VehicleFactory, MapID::None);
    }
  }
  while (convecs < 3) {
    Kit(MapID::VehicleFactory, 0x10, 2, 0x39, 0x1A);
    convecs += 1;
  }
}

// Plymouth's late guard (0x1100284D), once at 18000-20000. 2d + 4 rows of a Microwave and an RPG
// Lynx on the west edge (8, 12 or 16 Lynx); they guard the base, attack types Lynx then Panther, combined fire.
// The rebuild follows in 300.
void Reinforcements() {                                  // 0x1100284D
  for (int y = s.d * 2 + 0x15; y >= 0x12; --y) {
    Take(s.lateGuard, MakeU(MapID::Lynx, PLY, P(0x21, y), 0, MapID::Microwave));
    Take(s.lateGuard, MakeU(MapID::Lynx, PLY, P(0x20, y), 0, MapID::RPG));
  }
  FightGroup g(s.lateGuard);
  g.DoGuardRect();
  g.SetRect(LR(0x37, 0x19, 0x4C, 0x29));
  g.AddGuardedRect(LR(0x1F, 0xC, 0x5F, 0x37));
  g.AddGuardedRect(LR(0x2A, 0x37, 0x54, 0x62));
  g.SetAttackType(MapID::Lynx);
  g.SetAttackType(MapID::Panther);
  g.SetCombineFire();
  Once(300, 300, F_REBUILD);
}

// ---------------------------------------------------------------------------------------------------------------
// Eden's raid
// ---------------------------------------------------------------------------------------------------------------

// The Eden scouts' waypoints (0x11011848), DLL tiles: Scout A takes the even ones, B the odd ones. The last two,
// at (0x56, 0) on the north edge, are where each Scout leaves the map.
const int WAYPOINTS[10][2] = { { 0x58, 4 }, { 0x54, 4 }, { 0x39, 0x1C }, { 0x49, 0x21 }, { 0x40, 0x2C }, { 0x3C, 0x33 },
                               { 0x47, 0x26 }, { 0x33, 0x2C }, { 0x56, 0 }, { 0x56, 0 } };

// Eden allies with player 1 (one way), with two messages: sound 0 (Beep8), then the voice line 0xB7.
void Ally() {                                            // 0x110020DD
  Message("We might be able to help each other out!", 0);
  Voice("It seems those Eden units are here for the same reason", 0xB7);
  s.allied = 1;
  Player[EDEN].AllyWith(HUMAN);
}

// Scout k's escort group: 1 is A, 2 is B.
int EscortGroup(int k) { return k == 1 ? s.escortA : s.escortB; }

// Scout k's next leg (0x11002244 for A, 0x1100235B for B). Its waypoint index goes up by 2. Below 10, the
// Scout moves there, its escort's rect follows, and a tile event waits for it there. From 10, the Scout vanishes
// and its escort leaves the map (the assault too, once the four data are taken). Past index 3, Eden allies.
// No type check on the Scout here, in F_LEG_TILE or in the escort: the DLL keeps each Scout as a Unit and asks only IsLive (0x11002261, 0x11002134, 0x1100259C), so a Scout's
// id reused by another unit still counts as the Scout (Easy: Scout A's id 80 came to a Lynx, and the DLL made no
// new Scout A at tick 8,407 where a type check did).
void Leg(int k) {
  const int scout = s.scouts[k];
  const int grp = EscortGroup(k);
  s.ev.Cancel(s.evLeg[k]);
  s.evLeg[k] = 0;
  if (!KeptLive(s.scouts[k])) return;                    // 0x11002261
  s.wp[k] += 2;
  if (s.wp[k] < 10) {
    const int wx = WAYPOINTS[s.wp[k]][0], wy = WAYPOINTS[s.wp[k]][1];
    Move(U(scout), P(wx, wy));
    FightGroup(grp).SetRect(LR(wx - 2, wy - 2, wx + 2, wy + 2));
    // Repeating: any Eden unit there fires it; F_LEG_TILE checks that it's this Scout. The Scout's id goes with
    // it (a[4]).
    Event* e = s.ev.Add(K_TILE, F_LEG_TILE, false);      // Eden's units on the waypoint: 0x11002126, 0x110021B5
    if (e) {
      e->a[0] = EDEN; e->a[1] = wx; e->a[2] = wy; e->a[3] = k; e->a[4] = scout;
      s.evLeg[k] = e->id;
    }
  } else {
    Unit u = U(scout);
    if (u.IsLive()) u.DoPoof();
    FightGroup(grp).DoExitMap();
    if (AllData()) FightGroup(s.assault).DoExitMap();
  }
  if (s.wp[k] > 3 && !s.allied) Ally();
}

// Scout k's escort (0x11002531 for A, 0x1100261F for B). With n = d + 1 - the group's units, n + 1 Laser Lynx
// on the north edge, facing South (the group comes to d + 2). When its Scout is gone, a new one (A's at x 0x60, a
// tile past the east edge), which the group guards and follows; it resumes at its waypoint (index - 2, then leg).
void Escort(int k) {
  const int grp = EscortGroup(k);
  const int n = s.d - GroupCount(grp) + 1;
  if (n >= 0) {
    for (int i = 0; i <= n; ++i) {
      const int x = (k == 1) ? (0x5E - 2 * n + 2 * i) : (0x52 + 2 * n - 2 * i);
      Take(grp, MakeU(MapID::Lynx, EDEN, P(x, 1), 2, MapID::Laser));
    }
  }
  if (!KeptLive(s.scouts[k])) {                          // 0x1100259C
    // Lights off: the DLL's TethysGame::CreateUnit leaves a vehicle unlit, and it doesn't light the Scout
    // (0x110025BA); lit, the Scouts drove other paths from tick 4,904 (Easy).
    s.scouts[k] = MakeU(MapID::Scout, EDEN, P(k == 1 ? 0x60 : 0x50, 1), 2, MapID::None, false).GetID();
    FightGroup g(grp);
    g.DoGuardUnit();
    g.SetTargetUnit(U(s.scouts[k]));
    g.SetFollowMode(1);
    g.SetRect(LR(0x4A, 0x16, 0x4F, 0x19));
    g.SetAttackType(MapID::Lynx);
    g.SetAttackType(MapID::GuardPost);
    s.wp[k] -= 2;
    Leg(k);
  }
}

// The escorts (0x1100270A), 400 after an assault, while it isn't beaten. Each escort whose Scout hasn't left yet
// comes. The first time either does, a watch waits for Eden to have no Scouts, to send them again 2200 later.
void Escorts() {
  if (s.beaten) return;
  const bool a = s.wp[1] < 10;
  if (a) Escort(1);
  const bool b = s.wp[2] < 10;
  if (b) Escort(2);
  if (a || b) {
    s.rearms += 1;
    if (s.rearms < 2) CountEvent(EDEN, MapID::Scout, W_NONE, 0, 0, F_ESCORTS_AGAIN);
  }
}

// A quarter of the assault lost. The group guards its rect again; the next assault comes in 2000,
// up to three waves, unless the four data are all taken.
void AssaultBeaten() {                                   // 0x11002783
  FightGroup(s.assault).DoGuardRect();
  FightGroup(s.assault).SetRect(LR(0x52, 0xB, 0x59, 0xE));
  s.waves += 1;
  s.beaten = 1;
  if (s.waves < 3 && !AllData()) Once(2000, 2000, F_ASSAULT);
}

// An Eden assault (0x1100244C). n = waves + 2 + 2d Railgun Lynx on the north edge, fewer when player 2
// has fewer than 4 (2) Guard Posts or no Vehicle Factory; they attack, preferring Guard Posts. The escort timer is
// cancelled and the escorts come in 400. With n <= 0 the loss event fires at once.
void Assault() {                                         // 0x1100244C
  const int posts = Count(PLY, MapID::GuardPost, W_NONE), vfs = Count(PLY, MapID::VehicleFactory, W_NONE);
  int n = s.waves + 2 + s.d * 2;
  if (posts < 4) n -= 1;
  if (posts < 2) n -= 1;
  if (vfs == 0) n -= 2;
  // East to west, as the DLL makes them (the order sets the unit ids).
  for (int i = n - 1; i >= 0; --i) Take(s.assault, MakeU(MapID::Lynx, EDEN, P(0x55 + 2 * i, 1), 2, MapID::RailGun));
  FightGroup(s.assault).DoAttackEnemy();
  FightGroup(s.assault).SetAttackType(MapID::GuardPost);
  FightGroup(s.assault).SetCombineFire();
  // The 2200 escort timer (0x110178E4), if any, goes: these escorts come in 400 instead.
  s.ev.Cancel(s.evEscortTimer);
  s.evEscortTimer = 0;
  Once(400, 400, F_ESCORTS);
  s.beaten = 0;
  LossEvent(s.assault, 2, F_ASSAULT_BEATEN);
}

// ---------------------------------------------------------------------------------------------------------------
// The repair AI (0x110054E9)
// ---------------------------------------------------------------------------------------------------------------
//
// As q02's and q03's: every 500 ticks, each computer player's damaged buildings get the nearest idle ConVec (no
// kit) or Repair Vehicle.

// OnFactoryDock (Renegades.h): the ConVec sits on a Structure Factory's dock, waiting for
// a kit, so it isn't sent to repair.

// The game's ClosestEnumerator from b's tile, nearest first by its own measure, up to the
// first unit whose distance (about squared pixels) has a bit of 0xFFF80000 set, about 22 tiles. The first unit of
// player p0, live and not busy, that is a ConVec with no kit off a factory's dock, or a Repair Vehicle, is the one.
// An invalid Unit if none.
Unit ClosestRepairer(const Unit& b, int p0) {
  for (const auto& r : ClosestEnumerator(b.GetLocation())) {
    if ((r.second & 0xFFF80000u) != 0) break;
    const Unit& v = r.first;
    if (v.GetOwner() != p0 || !v.IsLive() || Busy(v)) continue;
    if (v.GetType() == MapID::ConVec) {
      const MapID kit = v.GetConVecCargo().unitType;
      if (!OnFactoryDock(v) && (kit == MapID::None || std::strcmp(NameOf(kit), "None") == 0)) return v;
    } else if (v.GetType() == MapID::RepairVehicle) {
      return v;
    }
  }
  return Unit();
}

// Building b of 1-based player p, with 101 or more damage, gets a repairer unless it already has
// a ConVec at it. The repairer is noted per building.
void RepairOne(Unit b, int p1) {
  const int key = b.GetID() * 7 + (p1 - 1);
  if (key < 0 || key >= MAX_IDS * 7) return;
  const int maxHp = b.GetMaxHitpoints(), hp = maxHp - b.GetDamage();
  if (maxHp - hp < 101) { s.repairers[key] = 0; return; }
  // Commands 0x1E Dismantle, 0x21 Develop (being built) and 0x22 UnDevelop (being taken down): left alone.
  const int c = Command(b);
  if (!b.IsLive() || c == 0x1E || c == 0x21 || c == 0x22) return;
  if (s.repairers[key]) {
    // Command 0x1C is RepairObj (repairing a structure): the ConVec noted is still at it.
    const Unit r(s.repairers[key] - 1);
    if (r.IsLive() && Command(r) == 0x1C && r.GetType() == MapID::ConVec) return;
    s.repairers[key] = 0;
  }
  Unit v = ClosestRepairer(b, p1 - 1);
  if (v.IsValid()) {
    if (v.IsLive() && b.IsValid()) v.DoRepair(b);
    s.repairers[key] = v.GetID() + 1;
  }
}

// The repair pass, every 500 (0x11005213). Each computer player's buildings by type, 0x15 (Common Ore Mine) to
// 0x3A, skipping 0x17 (Guard Post); within a type, in the game's building order.
void Repairs() {
  for (int p = 1; p <= Game::NumPlayers(); ++p) {
    if (Player[p - 1].IsHuman()) continue;
    UnitList list;
    Buildings(p - 1, MapID::Any, list);
    for (int t = 0x15; t <= 0x3A; ++t) {
      if (t == 0x17) continue;
      for (Unit b : list) if (int(b.GetType()) == t) RepairOne(b, p);
    }
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The objectives (0x110034D5)
// ---------------------------------------------------------------------------------------------------------------

// A one-shot special target. A unit of player 1's `type` reaching the building runs the
// exported trigger function `fn` (gotRPG and the rest, below).
Trigger Target(int unitId, MapID type, const char* fn) {
  return CreateSpecialTarget(Unit(unitId), type, fn, true, true);
}

// The raid's objectives (0x110034D5). Player 2's loot buildings get SetOppFiredUpon(false). Each
// loot gets its special target in the building the draws picked, and the decoys a gotNothing. Then the Garages,
// the building-loss checks, the Spider's objective, the entry marker, player 1's Evacuation Transport, and the
// watch that writes the win marker.
void Objectives_() {
  UnitList adv, ccs;
  Buildings(PLY, MapID::AdvancedLab, adv);
  Buildings(PLY, MapID::CommandCenter, ccs);
  const int adv1 = adv.n > 0 ? adv[0].GetID() : 0, adv2 = adv.n > 1 ? adv[1].GetID() : 0;
  const int cc1 = ccs.n > 0 ? ccs[0].GetID() : 0, cc2 = ccs.n > 1 ? ccs[1].GetID() : 0;
  const int rare = FirstBuilding(PLY, MapID::RareOreSmelter).GetID();
  const int stdLab = FirstBuilding(PLY, MapID::StandardLab).GetID(), uni = FirstBuilding(PLY, MapID::University).GetID();
  const int robot = FirstBuilding(PLY, MapID::RobotCommand).GetID();
  {
    const int quiet[] = { adv1, adv2, stdLab, uni, robot, cc1, cc2, s.vf };
    for (int id : quiet) {                               // up to the first missing one (id 0)
      if (id == 0) break;
      SetOppFiredUpon(U(id), false);
    }
  }
  // The scientists: the University, or the Standard Lab when sci is 1. Their lab carries cargo 5, as the DLL sets.
  int holderLab = uni, decoyLab = stdLab;
  if (s.sci == 1) { holderLab = stdLab; decoyLab = uni; }
  const Trigger t = Target(holderLab, MapID::EvacuationTransport, "gotScientists");
  SetKit(U(holderLab), MapID::Lynx);                     // the DLL's SetCargo(5, 0)
  Victory(s.obj, t, "Capture Plymouth scientists");
  Target(decoyLab, MapID::EvacuationTransport, "gotNothing");
  Failure(s.obj, CountEq(MapID::EvacuationTransport, 0, HUMAN), "no Evacuation Transport");
  // The RPG data: the second Advanced Lab, or the first when rpg is 1.
  int rpgLab = adv2, decoy = adv1;
  if (s.rpg == 1) { rpgLab = adv1; decoy = adv2; }
  s.rpgLab = rpgLab;                                     // 0x1101701C
  Victory(s.obj, Target(rpgLab, MapID::Scout, "gotRPG"), "Transmit RPG data");
  Target(decoy, MapID::Scout, "gotNothing");
  Victory(s.obj, Target(rare, MapID::Scout, "gotRareOre"), "Transmit Rare Ore technologies");
  Victory(s.obj, Target(s.vf, MapID::Scout, "gotPanther"), "Transmit Panther design plans");
  // The security codes: in the Robot Command or one of the Command Centers, by codesPlace. Its type is kept for the
  // CC-lost check, since a destroyed building's id can be reused.
  const int places[3] = { robot, cc1, cc2 };
  s.codes = places[s.codesPlace];                        // 0x11017018
  s.codesType = s.codes ? int(U(s.codes).GetType()) : int(MapID::None);
  Victory(s.obj, Target(s.codes, MapID::Scout, "gotCodes"), "Transmit security codes");
  for (int i = 0; i <= 2; ++i) if (i != s.codesPlace) Target(places[i], MapID::Scout, "gotNothing");
  // Player 2's two Garages, hiding places 1 and 2 for the parts and the Panther.
  s.garage1 = MakeU(MapID::Garage, PLY, P(0x42, 0x24), 0).GetID();   // 0x1101700C
  s.garage2 = MakeU(MapID::Garage, PLY, P(0x42, 0x27), 0).GetID();   // 0x11017010
  SetOppFiredUpon(U(s.garage1), false);
  SetOppFiredUpon(U(s.garage2), false);
  // The building-loss checks, each once player 2 has fewer than 1 (or 2) of the type (compare 3, <). For the two
  // Command Centers and Advanced Labs, one check at each count, since either may hold the loot.
  CountEvent(PLY, MapID::RareOreSmelter, W_NONE, 1, 3, F_RARE_LOST);
  CountEvent(PLY, MapID::RobotCommand, W_NONE, 1, 3, F_ROBOT_LOST);
  CountEvent(PLY, MapID::CommandCenter, W_NONE, 2, 3, F_CC_LOST);
  CountEvent(PLY, MapID::CommandCenter, W_NONE, 1, 3, F_CC_LOST);
  CountEvent(PLY, MapID::StandardLab, W_NONE, 1, 3, F_STD_LOST);   // swapped as in the DLL (0x11004204, 0x1100421C)
  CountEvent(PLY, MapID::University, W_NONE, 1, 3, F_UNI_LOST);
  CountEvent(PLY, MapID::AdvancedLab, W_NONE, 2, 3, F_ADV_LOST);
  CountEvent(PLY, MapID::AdvancedLab, W_NONE, 1, 3, F_ADV_LOST);
  CountEvent(PLY, MapID::VehicleFactory, W_NONE, 1, 3, F_VF_LOST);
  CountEvent(HUMAN, MapID::Scout, W_NONE, 1, 3, F_SCOUT_LOST);     // 0x11003D6A
  Victory(s.obj, CountEq(MapID::Spider, 1, HUMAN), "Spider prototype must survive");
  Failure(s.obj, CountEq(MapID::Spider, 0, HUMAN), "the Spider prototype lost");
  // The entry point's circle marker, and player 1's Evacuation Transport by it, facing North, lights on.
  Game::CreateMarker(P(ENTRY_X, ENTRY_Y), MarkerType::Circle);
  s.evac = MakeU(MapID::EvacuationTransport, HUMAN, P(0x47, 0x7D), 6).GetID();   // 0x11017014
  SetLights(U(s.evac), true);
  // One-shot: q04.carry once every victory condition standing has fired. Made last (the runner visits newest first).
  s.ev.Add(K_CARRY, F_SAVE_WIN, true);
}

// InitProc's part after the carry-over (0x11004475), in its order. The difficulty, the hiding-place
// draws, the setup functions, player 1's lights off, then the first events.
void SetupMission(int d) {
  s.d = d;
  // The hiding places (0x110045FE), drawn in the DLL's order (not the order of the State fields). With the hard
  // flag clear: three places each for the parts and the Panther, and the Panther plans in the first Vehicle Factory.
  s.partsPlace = Rand(3);                                // 0x110170A0
  s.pantherPlace = Rand(3);                              // 0x110170A4
  s.rpg = Rand(2);                                       // 0x110170AC
  s.sci = Rand(2);                                       // 0x110170B4
  s.codesPlace = Rand(3);                                // 0x110170B0
  // The parts' tile, by where they hide: by the Vehicle Factory, or by the first or second Garage. The y draw comes
  // first, as in the DLL.
  int x, y;
  if (s.partsPlace == 0) {
    y = Rand(3); x = Rand(3);
    s.partsX = x + 0x3F; s.partsY = y + 0x2D;
  } else if (s.partsPlace == 1) {
    y = Rand(2); x = Rand(3);
    s.partsX = x + 0x41; s.partsY = y + 0x23;
  } else {
    y = Rand(2); x = Rand(3);
    s.partsX = x + 0x41; s.partsY = y + 0x26;
  }
  // The tile index there, put back when the parts are loaded.
  s.partsTile = GetTile(P(s.partsX, s.partsY));
  MakeGroups();
  Objectives_();
  Mining();
  Patrol();
  {
    UnitList list;
    Units(HUMAN, MapID::Any, list);
    for (Unit u : list) SetLights(u, false);             // 0x110031FD
  }
  // The events, in the DLL's order: the two ranged waits draw GetRand(600), then GetRand(2000).
  Repeating(500, 500, F_REPAIRS);                        // 0x11005213
  Once(4200, 4800, F_ASSAULT);
  Once(18000, 20000, F_REINFORCEMENTS);
  // The attack when player 1 turns any vehicle's lights on (op2extra's GetLights).
  s.ev.Add(K_LIGHTS, F_ATTACK, true);                    // 0x11001112, 0x11003241
}

// ---------------------------------------------------------------------------------------------------------------
// The event runner's dispatchers
// ---------------------------------------------------------------------------------------------------------------

// Runs an event's callback (the runner has already marked a one-shot event dead). The value (the tile event's
// unit) isn't used: F_LEG_TILE rereads the Scout from its slot itself.
void Fire(Event& e, int /*value*/) {
  switch (e.fn) {
    case F_DOZE_STEP:       DozingStep();     break;
    case F_REPAIRS:         Repairs();        break;
    case F_ASSAULT:         Assault();        break;
    case F_REINFORCEMENTS:  Reinforcements(); break;
    case F_REBUILD:         Rebuild();        break;
    case F_ESCORTS:         Escorts();        break;
    case F_LEG:             Leg(e.a[5]);      break;
    case F_LEG_TILE: {
      // The Scout dead: the leg's event goes (a later escort makes a new Scout). On the waypoint: the next leg in
      // 50. Any other Eden unit there does nothing.
      // The Scout as its slot holds it now (the DLL rereads 0x1101704C / 0x11017050), alive by IsLive alone.
      const int k = e.a[3];
      const bool live = KeptLive(s.scouts[k]);           // 0x11002134, 0x110021C3
      const int scout = s.scouts[k];
      if (!live) {
        s.ev.Cancel(s.evLeg[k]);
      } else if (IX(U(scout)) == e.a[1] && IY(U(scout)) == e.a[2]) {
        s.ev.Cancel(s.evLeg[k]);
        s.evLeg[k] = Once(50, 50, F_LEG, k);
      }
      break;
    }
    case F_START_DOZING:    StartDozing();    break;
    case F_GARAGE_LOST:     GarageLost();     break;
    case F_PARTS_LOADED:    PartsLoaded();    break;
    case F_PANTHER_TAKEN:   PantherTaken();   break;
    case F_ESCORTS_AGAIN:   s.evEscortTimer = Once(2200, 2200, F_ESCORTS); break;
    case F_ASSAULT_BEATEN:  AssaultBeaten();  break;
    // The building-loss checks. The lab checks are swapped as the DLL has them: sci 0 (University holds the
    // scientists) loses on the Standard Lab, sci 1 on the University. The Command Center and Advanced Lab checks
    // lose only when the kept holder itself is gone (alive with its type, for id reuse).
    case F_RARE_LOST:       if (!s.gotRare) Lose(); break;
    case F_ROBOT_LOST:      if (!s.gotCodes && s.codesPlace == 0) Lose(); break;
    case F_CC_LOST:         if (!s.gotCodes && !KeptLive(s.codes)) Lose(); break;         // 0x110041F4
    case F_STD_LOST:        if (!s.gotSci && s.sci == 0) Lose(); break;
    case F_UNI_LOST:        if (!s.gotSci && s.sci == 1) Lose(); break;
    case F_ADV_LOST:        if (!s.gotRpg && !KeptLive(s.rpgLab)) Lose(); break;          // 0x11004242
    case F_VF_LOST:         VfLost();         break;
    case F_SCOUT_LOST:      if (!AllData()) Lose(); break;
    case F_SAVE_WIN:        SaveWin("all the victory conditions met"); break;
    case F_ATTACK:          FightGroup(s.attack).DoAttackEnemy(); break;
    default: Log("unknown event callback %d", e.fn);
  }
}

// A condition event's test, by kind: true to fire (and *value set for a tile event: the unit found).
bool Test(Event& e, int* value) {
  switch (e.kind) {
    case K_COUNT: return Compare(e.a[4], Count(e.a[0], MapID(e.a[1]), e.a[2]), e.a[3]);
    case K_TILE: {
      // The DLL's check (0x11005B40): the first of the player's units the game's
      // LocationEnumerator gives on the tile. It doesn't give a moving unit there as soon as the unit's position is
      // the tile (Easy: checking positions fired Scout A's leg at tick 5,399, which the original doesn't).
      for (Unit v : LocationEnumerator(Location(e.a[1], e.a[2]))) {
        if (v.GetOwner() != e.a[0]) continue;
        *value = v.GetID();
        return true;
      }
      return false;
    }
    case K_LOSS:  return GroupCount(e.a[0]) <= e.a[1];
    case K_CARRY: return s.obj.AllWon();
    case K_LIGHTS:
      for (Unit v : PlayerVehicleEnum(HUMAN, MapID::Any)) if (v.IsVehicle() && v.GetLights()) return true;
      return false;
    default: return false;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The placement, player 1's start and the carry-over from q03 (0x11004267)
// ---------------------------------------------------------------------------------------------------------------

// The placement's tubes, status-bar tiles: player 2's tube lines, made before anything else.
const int PLACEMENT_TUBES[][2] = {
  { 23, 47 }, { 24, 47 }, { 25, 47 }, { 25, 48 }, { 25, 49 }, { 25, 50 }, { 25, 51 }, { 25, 52 }, { 25, 53 }, { 25, 54 },
  { 25, 55 }, { 25, 56 }, { 25, 57 }, { 25, 58 }, { 25, 59 }, { 25, 60 }, { 25, 61 }, { 25, 62 }, { 25, 63 }, { 25, 64 },
  { 25, 65 }, { 26, 47 }, { 26, 65 }, { 27, 47 }, { 27, 65 }, { 28, 47 }, { 28, 65 }, { 29, 47 }, { 29, 65 }, { 30, 31 },
  { 30, 32 }, { 30, 33 }, { 30, 34 }, { 30, 35 }, { 30, 36 }, { 30, 37 }, { 30, 38 }, { 30, 39 }, { 30, 40 }, { 30, 41 },
  { 30, 42 }, { 30, 43 }, { 30, 44 }, { 30, 45 }, { 30, 46 }, { 30, 47 }, { 30, 65 }, { 31, 31 }, { 31, 41 }, { 31, 65 },
  { 32, 31 }, { 32, 41 }, { 32, 65 }, { 33, 31 }, { 33, 41 }, { 33, 65 }, { 34, 31 }, { 34, 41 }, { 34, 65 }, { 34, 66 },
  { 34, 67 }, { 34, 68 }, { 34, 69 }, { 34, 70 }, { 34, 71 }, { 34, 72 }, { 34, 73 }, { 34, 74 }, { 34, 75 }, { 34, 76 },
  { 34, 77 }, { 34, 78 }, { 34, 79 }, { 34, 80 }, { 34, 81 }, { 35, 31 }, { 35, 41 }, { 35, 81 }, { 36, 31 }, { 36, 41 },
  { 36, 81 }, { 37, 31 }, { 37, 41 }, { 37, 81 }, { 38, 31 }, { 38, 41 }, { 38, 81 }, { 39, 31 }, { 39, 41 }, { 39, 81 },
  { 40, 31 }, { 40, 32 }, { 40, 33 }, { 40, 34 }, { 40, 35 }, { 40, 36 }, { 40, 37 }, { 40, 38 }, { 40, 39 }, { 40, 40 },
  { 40, 41 }, { 40, 81 }, { 41, 81 },
};

// The placement, alike at every difficulty: each player's race, human or AI, and colour, then
// the tubes (status-bar tiles, through GameMap::At).
void ApplyPlacement() {
  Player[0].GoPlymouth(); Player[0].GoHuman(); Player[0].SetColor(PlayerColor(3));   // Yellow
  Player[1].GoPlymouth(); Player[1].GoAI();    Player[1].SetColor(PlayerColor(1));   // Red
  Player[2].GoEden();     Player[2].GoAI();    Player[2].SetColor(PlayerColor(0));   // Blue
  Player[3].GoPlymouth(); Player[3].GoAI();    Player[3].SetColor(PlayerColor(1));   // Red
  for (const auto& t : PLACEMENT_TUBES) Game::CreateWall(MapID::Tube, GameMap::At(t[0], t[1]));
}

// A starting unit: type, 0-based player, status-bar tile, direction (0 East, 2 South, 3 SouthWest, 5 NorthWest,
// 6 North) and weapon.
struct Start { MapID type; int player; int x, y; int dir; MapID weapon; };
// Player 2's base, made after the beacons and before player 1's start, as the original makes them: 24 buildings,
// 6 Microwave Guard Posts, 6 Cargo Trucks and 4 Microwave Lynx.
const Start PLY_START[] = {                              // 0x11010108, 0x11010598
  { MapID::CommandCenter, PLY, 30, 31, 0, MapID::None }, { MapID::StructureFactory, PLY, 35, 31, 0, MapID::None },
  { MapID::Tokamak, PLY, 22, 22, 0, MapID::None }, { MapID::Tokamak, PLY, 50, 43, 0, MapID::None },
  { MapID::Tokamak, PLY, 50, 36, 0, MapID::None }, { MapID::CommonOreMine, PLY, 41, 94, 0, MapID::None },
  { MapID::CommonOreMine, PLY, 58, 41, 0, MapID::None }, { MapID::RareOreSmelter, PLY, 20, 47, 0, MapID::None },
  { MapID::CommandCenter, PLY, 60, 31, 0, MapID::None }, { MapID::CommonOreSmelter, PLY, 60, 34, 0, MapID::None },
  { MapID::CommonOreMine, PLY, 11, 42, 0, MapID::None }, { MapID::VehicleFactory, PLY, 33, 47, 0, MapID::None },
  { MapID::Residence, PLY, 24, 53, 0, MapID::None }, { MapID::RobotCommand, PLY, 30, 28, 0, MapID::None },
  { MapID::CommonOreSmelter, PLY, 40, 81, 0, MapID::None }, { MapID::Agridome, PLY, 28, 37, 0, MapID::None },
  { MapID::StandardLab, PLY, 26, 31, 0, MapID::None }, { MapID::AdvancedLab, PLY, 40, 34, 0, MapID::None },
  { MapID::Residence, PLY, 27, 34, 0, MapID::None }, { MapID::Nursery, PLY, 32, 36, 0, MapID::None },
  { MapID::University, PLY, 42, 39, 0, MapID::None }, { MapID::Residence, PLY, 24, 57, 0, MapID::None },
  { MapID::Agridome, PLY, 27, 45, 0, MapID::None }, { MapID::AdvancedLab, PLY, 27, 52, 0, MapID::None },
  { MapID::GuardPost, PLY, 41, 90, 0, MapID::Microwave }, { MapID::GuardPost, PLY, 29, 33, 0, MapID::Microwave },
  { MapID::GuardPost, PLY, 24, 45, 0, MapID::Microwave }, { MapID::GuardPost, PLY, 40, 30, 0, MapID::Microwave },
  { MapID::GuardPost, PLY, 20, 50, 0, MapID::Microwave }, { MapID::GuardPost, PLY, 13, 44, 0, MapID::Microwave },
  { MapID::CargoTruck, PLY, 41, 84, 0, MapID::None }, { MapID::CargoTruck, PLY, 40, 89, 0, MapID::None },
  { MapID::CargoTruck, PLY, 40, 91, 0, MapID::None }, { MapID::CargoTruck, PLY, 61, 36, 0, MapID::None },
  { MapID::CargoTruck, PLY, 57, 40, 0, MapID::None }, { MapID::CargoTruck, PLY, 17, 48, 0, MapID::None },
  { MapID::Lynx, PLY, 15, 48, 3, MapID::Microwave }, { MapID::Lynx, PLY, 27, 62, 2, MapID::Microwave },
  { MapID::Lynx, PLY, 56, 38, 5, MapID::Microwave }, { MapID::Lynx, PLY, 62, 28, 0, MapID::Microwave },
};

// Player 1's units that aren't Lynx (0x110105B8), alike at every difficulty: North, lights off.
const Start HUMAN_UNITS[] = {
  { MapID::Scout, HUMAN, 36, 126, 6, MapID::None }, { MapID::Scout, HUMAN, 38, 126, 6, MapID::None },
  { MapID::Spider, HUMAN, 42, 126, 6, MapID::None }, { MapID::CargoTruck, HUMAN, 36, 124, 6, MapID::None },
  { MapID::CargoTruck, HUMAN, 38, 124, 6, MapID::None }, { MapID::CargoTruck, HUMAN, 40, 124, 6, MapID::None },
  { MapID::CargoTruck, HUMAN, 42, 124, 6, MapID::None },
};
// The stand-in's Microwave Lynx, status-bar tiles: Easy the first 10, Normal 16, Hard the first 8. Without a
// q03.carry, this is the start op2dll baked in from q03 at tick 5000 in the harness. Past the eight slots it is the
// carry-over's overflow (the entry point, then the scout waypoints).
const int STAND_IN_LYNX[16][2] = { { 32, 124 }, { 46, 124 }, { 34, 124 }, { 44, 124 }, { 32, 126 }, { 46, 126 },
                                   { 34, 126 }, { 44, 126 }, { 39, 121 }, { 57, 5 }, { 53, 5 }, { 26, 29 },
                                   { 42, 34 }, { 33, 45 }, { 29, 52 }, { 40, 39 } };
constexpr int STAND_IN_COUNT[3] = { 10, 16, 8 };

// The Lynx slots (0x11011800), then the entry point, Eden's scout waypoints and the patrol route: DLL tiles. The
// DLL's split can run past the eight slots into these next tables, so they are copied here in memory order. The
// route's end mark (-1, -1), slot 25, is left out: no Lynx is made there.
const int LYNX_SLOTS[25][2] = {
  { 0x3F, 0x7B }, { 0x4D, 0x7B }, { 0x41, 0x7B }, { 0x4B, 0x7B }, { 0x3F, 0x7D }, { 0x4D, 0x7D }, { 0x41, 0x7D },
  { 0x4B, 0x7D }, { ENTRY_X, ENTRY_Y },
  { 0x58, 4 }, { 0x54, 4 }, { 0x39, 0x1C }, { 0x49, 0x21 }, { 0x40, 0x2C }, { 0x3C, 0x33 }, { 0x47, 0x26 },
  { 0x33, 0x2C }, { 0x56, 0 }, { 0x56, 0 },
  { 0x4C, 0x1A }, { 0x36, 0x0E }, { 0x2F, 0x45 }, { 0x48, 0x67 }, { 0x5A, 0x4B }, { 0x4C, 0x25 },
};

// A JSON value as true or false (only null and false are false), and a string equal to `v`.
bool Truthy(const Json& j) { return !(j.IsNull() || (j.type == Json::Bool && !j.b)); }
bool StrIs(const Json& j, const char* v) { return j.type == Json::String && j.s == v; }

// One of player 1's starting Lynx: its tile and weapon.
struct Lynx { int x, y; MapID weapon; };   // DLL tiles

// The carried Lynx: the count and the split into eight (0x11004fbb, 0x11004348-0x110043e7), faults included. The
// first vehicle record isn't counted. m Microwave and st Stickyfoam Lynx of player 1 become a Microwave and b
// Stickyfoam Lynx, which go on the slots in order, Microwave first; returns how many go in `out`.
int CarriedLynx(const Json& c, Lynx* out) {
  int m = 0, st = 0;
  bool first = true;
  const Json& units = c["units"];
  const int len = units.Len();
  for (int i = 1; i <= len; ++i) {
    const Json& r = units.At(i);
    if (!Truthy(r["vehicle"])) continue;
    if (first) {
      first = false;
    } else if (r["player"].IsNumber() && r["player"].AsInt() == HUMAN + 1 && StrIs(r["type"], "Lynx")) {
      if (StrIs(r["weapon"], "Microwave")) ++m;
      else if (StrIs(r["weapon"], "Stickyfoam")) ++st;
    }
  }
  // The split. With no Lynx at all (t 0) the original's setup fails; this mission makes eight Microwave Lynx. The loops
  // stop only on spare == 0, and spare can go negative, so with few Lynx a runs past 8 (1 Lynx gives 26): that's the
  // overflow onto the next tables. b can end below 0, which makes none.
  int a, b;
  const int t = (m + st) * 5 / 4;
  if (t == 0) {
    Log("No Lynx in q03.carry: the original can't start; eight Microwave Lynx instead");
    a = 8; b = 0;
  } else {
    a = (10 * m + 10) / t; b = (10 * st + 10) / t;
    int spare = m - a;
    while (b > 4 && spare != 0) { a += 1; b -= 1; spare -= 1; }
    while (a + b < 8) { if (spare > 0) { a += 1; spare -= 1; } else { b += 1; } }
    while (a + b > 8) { if (spare > 0) { a -= 1; spare += 1; } else { b -= 1; } }
  }
  Log("q03.carry: %d Microwave and %d Stickyfoam Lynx; %d Microwave, %d Stickyfoam made", m, st, a, Mx(b, 0));
  // Each Lynx takes the next slot; one past the 25 listed (or on a negative tile) is dropped.
  int listed = 0, made = 0;
  auto add = [&](MapID weapon) {
    if (listed < 25 && LYNX_SLOTS[listed][0] >= 0) out[made++] = { LYNX_SLOTS[listed][0], LYNX_SLOTS[listed][1], weapon };
    ++listed;
  };
  for (int i = 1; i <= a; ++i) add(MapID::Microwave);
  for (int i = 1; i <= b; ++i) add(MapID::Stickyfoam);
  return made;
}

// The start. The difficulty, the Lynx (from q03.carry, else the stand-in's), the players' stats, the beacons,
// player 2's base, player 1's units, the view and daylight; then the difficulty check and SetupMission.
void OnInit() {
  int d = Difficulty();
  Log("Difficulty: %s", DifficultyName(d));
  Json carried;
  const bool haveCarry = LoadCarry("q03", carried);
  if (!haveCarry) Log("No q03.carry: the stand-in start");
  // The carried colony values, morale record and topics, before the setup, where the
  // game gives a campaign mission its own carry-over (LoadCampaignState, 0x4899C0).
  RestoreColony(haveCarry ? &carried : nullptr);
  // At most 25 from the carry-over (the slots listed), 16 from the stand-in. The stand-in's status-bar tiles are
  // turned into DLL tiles as S() does.
  static Lynx lynx[64];
  int nLynx = 0;
  if (haveCarry) {
    nLynx = CarriedLynx(carried, lynx);
  } else {
    for (int i = 0; i < STAND_IN_COUNT[d]; ++i)
      lynx[nLynx++] = { STAND_IN_LYNX[i][0] - 1 + GameMap::GetPaddingWidth(), STAND_IN_LYNX[i][1] - 1, MapID::Microwave };
  }
  // The players first (0x11004475): tech levels, ore, a research topic each for player 1 (12898) and Eden (12899),
  // and player 1 allied (one way) with player 4, the wrecked Panther's owner.
  Player[0].SetTechLevel(0);
  MarkResearch(0, 12898);
  Player[0].SetCommonOre(10000);
  Player[0].SetRareOre(10000);
  Player[1].SetTechLevel(12);
  Player[1].SetCommonOre(2000);
  Player[2].SetTechLevel(12);
  MarkResearch(2, 12899);
  Player[0].AllyWith(3);
  // The beacons (0x11010108), Player 2's base, Player 1's start.
  Game::CreateMine(S(41, 94), MineType::CommonOre, OreYield::Bar3, OreVariant::Low);
  Game::CreateMine(S(58, 41), MineType::CommonOre, OreYield::Bar3, OreVariant::Mid);
  Game::CreateMine(S(11, 42), MineType::RareOre, OreYield::Bar3, OreVariant::Low);
  Game::CreateMine(S(20, 110), MineType::Fumarole, OreYield::Random, OreVariant::Random);
  Game::CreateMine(S(33, 90), MineType::Fumarole, OreYield::Random, OreVariant::Random);
  // Player 2's base lights on; player 1's units lights off. The Lynx face North (6).
  for (const Start& u : PLY_START) Make(u.type, u.player, S(u.x, u.y), u.dir, u.weapon, true);
  for (const Start& u : HUMAN_UNITS) Make(u.type, u.player, S(u.x, u.y), u.dir, u.weapon, false);
  for (int i = 0; i < nLynx; ++i) Make(MapID::Lynx, HUMAN, P(lynx[i].x, lynx[i].y), 6, lynx[i].weapon, false);
  Player[0].CenterViewOn(S(39, 121));
  Game::SetDaylightMoves(false);
  Game::SetDaylightEverywhere(false);
  // The difficulty check (0x110042e0): q03 played at another difficulty sets the mission's own (not the player's).
  // Only a whole number 0-2 counts.
  if (haveCarry) {
    const Json& cd = carried["colony"]["difficulty"];
    if (cd.IsNumber() && (cd.type == Json::Int || cd.f == double(cd.AsInt()))) {
      const int v = cd.AsInt();
      if (v >= 0 && v <= 2 && v != d) {
        // The DLL shows this in a message box titled "Renegades"; here it goes to the message list.
        static const char* const names[] = { "easy", "medium", "hard" };
        Message(KeepText("You're cheating ! Difficulty reset to %s :-)", names[v]));
        d = v;
      }
    }
  }
  SetupMission(d);
}

// The game's end has been seen (logged, and the win marker written on a win). Not saved: a loaded game starts clear.
bool gEnded = false;

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The special targets' trigger functions
// ---------------------------------------------------------------------------------------------------------------
//
// Exported under the names Target passes, so the game finds them by name, as it finds the original DLL's.

MISSION_API void gotNothing()    { GotNothing(); }
MISSION_API void gotRPG()        { GotRPG(); }
MISSION_API void gotRareOre()    { GotRareOre(); }
MISSION_API void gotCodes()      { GotCodes(); }
MISSION_API void gotPanther()    { GotPanther(); }
MISSION_API void gotScientists() { GotScientists(); }

// ---------------------------------------------------------------------------------------------------------------
// The mission's exports
// ---------------------------------------------------------------------------------------------------------------

// InitProc: a fresh state (Scout A starts at waypoint 0, B at 1, as the DLL's state constructor 0x11001CFB sets),
// the placement, then OnInit.
MISSION_API ibool InitProc() {
  std::memset(&s, 0, sizeof(s));
  s.wp[1] = 0;
  s.wp[2] = 1;
  gEnded = false;
  LogStart("q04 (C++ Remake) v" REN_VERSION ": Outpost : Renegades - Raid");
  ApplyPlacement();
  OnInit();
  return 1;
}

// AIProc, every tick: one pass of the event runner, the play log, and the end seen (reason 3 is a win: the win
// marker).
MISSION_API void AIProc() {
  s.ev.Run(&Fire, &Test);
  s.obj.Poll();
  if (!gEnded && EndReason() != 0) {
    gEnded = true;
    Log("The game ended: reason %d", EndReason());
    if (EndReason() == 3) SaveWin("the game reports the win");
  }
}

// The whole State is saved and restored with the game.
REN_SAVE_REGIONS(s)

// The game's end, when it reports one: the win marker on a win, unless AIProc already wrote it.
MISSION_API void OnEndMission(OnEndMissionArgs*) {
  if (!gEnded && EndReason() == 3) {
    gEnded = true;
    SaveWin("the game reports the win");
  }
}

// Where this differs from q04.dll (../../findings/decompile/q04.md):
// - Measured against the DLL (OPU 1.3.6, from the same q03 carry-over): identical to 200,000 ticks on Easy and
//   Normal, and on Hard with twelve Microwave Lynx added to that carry-over, without which the original can't start
//   (../test/HARNESS-RUN-136-2026-11-26.md, "Ninth rerun").
// - Renegades' voice lines (sounds 178-184) play from ren228.wav-ren234.wav beside the mission, the message silent.
// - The Lynx come from q03.carry, split as the DLL does, its overflow included; without one, from the stand-in
//   (Easy 10, Normal 16). The "You're cheating!" check is a message; the difficulty flags it sets gate hard-only
//   parts left out (below).
// - Hard starts with eight Microwave Lynx on the eight slots (from that carry-over the original can't start); the
//   original makes the same eight from a q03 carry-over with twelve Microwave Lynx.
// - The three difficulty flags are clear, as in a fresh game of the original, so the hard-only parts (second Vehicle
//   Factory, fourth hiding place) are left out.
// - The Panther's EMP lasts 65,535 ticks, the longest the game's timer holds.
// - "Panther taken" (0x11003D79) makes an empty unit slot non-offensive; that does nothing, so it's left out.
// - The Evacuation Transport's and the scientists' lab's "cargo 5" is set as a kit (map id 5, a "Lynx").
// - The escorts' "combat units" count (ScGroup::UnitCount(0)) is the group's unit count.
// - Each unit is kept in one group. Messages go to the message list.
