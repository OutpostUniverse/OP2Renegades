// q01.cpp  -  Outpost : Renegades - Relocation (C++ Remake)
//
// Campaign mission 1 of the Renegades campaign (the original q01.dll), on TethysAPI: Plymouth packs its base into
// kits and builds up its stores and colonists while Eden scouts, builds a base and sends attack waves. InitProc makes
// the placement (players, units, beacons), then OnInit sets up the players, Eden's groups, the objectives and Eden's
// timetable; AIProc pumps the scheduler (the mission's timers and conditions) once a cycle. The DLL addresses each
// part comes from are in ../../findings/decompile/q01.md.
//
// Tiles: P(x, y) is the DLL's own tile (the game's internal one), S(x, y) a status-bar tile.
//
// Random numbers: every Game::GetRand here is a draw from the game's synchronized generator, so the draws must come
// in the order the mission makes them (the original DLL's order). Don't reorder calls that draw.

#include "Renegades.h"
#include "Carry.h"

using namespace Ren;

// Campaign mission 1, as the original q01.dll is: 2 players, Q01.MAP, Q01.tek, tech level 3, not a unit mission.
EXPORT_OP2_MISSION_SCRIPT("Outpost : Renegades - Relocation (C++ Remake)", MissionType::Campaign1, 2, "Q01.MAP", "Q01.tek", 3, false);

namespace {

constexpr int HUMAN = 0, EDEN = 1;           // player 1 (Plymouth), player 2 (Eden)
constexpr int START_X = 0x30, START_Y = 0x1B;  // the Command Center's tile; reinforcements head for START - (4, -4)

// What each difficulty asks for and gives (InitProc 0x11002D9F). Victory needs food, ore, colonists
// and scientists; fewer than failColonists / failScientists loses. The pairs are a time event's { min, max } ticks.
struct Goals {
  int food, ore, colonists, scientists, failColonists, failScientists;
  int scouts[2], baseAt, firstWave[2], secondWave[2];
};
// Indexed by difficulty: Easy, Normal, Hard.
constexpr Goals GOALS[3] = {
  { 2000, 4000, 15, 2, 12, 2, { 4000, 5000 }, 5000, { 6000, 8000 }, { 10000, 13000 } },
  { 2500, 5000, 16, 2, 16, 2, { 3000, 4000 }, 5000, { 5000, 7000 }, { 9000, 11000 } },
  { 3000, 6000, 18, 3, 18, 3, { 2000, 4000 }, 4000, { 5000, 7000 }, { 8000, 10000 } },
};

// The scheduler's callbacks (fn), dispatched by Run(). Numbers, not function pointers, because they live in the saved
// state. F_REPEAT runs one of State::reps; F_TRUCKS_LATER takes its delay as the argument.
enum Fn {
  F_REPEAT = 1, F_SEND_SCOUTS, F_BUILD_BASE, F_REINFORCE, F_FIRST_WAVE, F_SECOND_WAVE, F_NEXT_WAVE, F_WAVE_BEATEN,
  F_TOKAMAK_GUARD, F_REFILL_GUARDS, F_AIM_RAIDERS, F_REPLACE_LOST, F_REPAIR_TOKAMAK, F_KEEP_TRUCKS, F_MINE_LOST,
  F_START_MINING, F_EXTRA_TRUCKS, F_TRUCKS_LATER, F_METEOR, F_QUAKE_MIDDLE, F_QUAKE_ANYWHERE, F_SAVE_CARRY,
};
// The scheduler's conditions (pred), tested by Test(): what EventWhen waits for, and every victory met (the carry-over).
enum Pred {
  P_LOSSES = 1, P_NEAR_FIRST, P_NEAR_SECOND, P_EDEN_MINE_1, P_EDEN_MINE_0, P_HUMAN_MINE_1, P_HUMAN_TRUCKS_0,
  P_CARRY_WON,
};

// Everything the mission keeps between ticks, saved with the game (GetSaveRegions). Plain data only: ids, not
// pointers, so a saved game loads back whatever the DLL's load address.
struct State {
  int difficulty;        // 0 Easy, 1 Normal, 2 Hard
  int reinforcements;    // 0x11012050: Plymouth reinforcement waves left
  int waveSize;          // 0x11012044: Lynx in Eden's next attack wave
  int baseStarted;       // 0x11012057: Eden's base builders have come in (BuildBase's first call is done)
  int firstWaveSent, secondWaveSent;   // each of Eden's two forces comes once: by its timer or the player's approach

  // Eden's groups, as ScGroup ids. `base` is -1 until BuildBase makes it.
  int patrolNorth, patrolWest, baseGuard, attack, tokamakGuard, raiders, mining, repair, base;

  // The base builders: ConVec, Earthworker, RoboMiner (builders[2] is the RoboMiner).
  int nBuilders;         // how many of builders[] are in use (0 before BuildBase, then 3)
  // Each builder: `type` the MapID to make again when it's lost, `unit` the unit's id.
  struct Builder { int type; int unit; } builders[3];
  int haveRobominer;     // builders[2] holds a RoboMiner
  int edenTokamak;       // Eden's Tokamak (a unit id, 0 for none)
  int tokamakWatch;      // the 500-tick repair watch is running (made once; the DLL makes one per BuildBase call)
  int repairer;          // the ConVec that repairs Eden's Tokamak (a unit id, 0 for none)

  // The repeating events (Repeating): what each one runs, its range, and when it's next due.
  int nReps;             // how many of reps[] are in use
  // Each one: `fn` the callback (Fn) to run; `min`, `max` the delay between runs (min + GetRand(max - min)); `due`
  // the tick it's next due (the next delay counts from there, not from when it ran).
  struct Rep { int fn, min, max, due; } reps[32];

  Scheduler  sch;        // the mission's timers and conditions, pumped from AIProc
  Objectives obj;        // the victory and failure conditions, for the log and the carry-over
};

// The mission's state: zeroed in InitProc, saved and loaded whole by the game.
State s;

// The DLL's events: a time event is due min + GetRand(max - min) ticks after it's made. No draw when max <= min.
int Delay(int min, int max) { return min + ((max > min) ? Game::GetRand(max - min) : 0); }

// fn once, Delay(min, max) ticks from now. The draw comes now, at the call.
void Once(int min, int max, int fn, int arg = 0) { s.sch.At(Game::Tick() + Delay(min, max), fn, arg); }

// fn every Delay(min, max) ticks, a new draw after each run (see F_REPEAT in Run).
// The first delay is drawn now.
void Repeating(int min, int max, int fn) {
  if (s.nReps >= 32) { Log("repeating: no room"); return; }
  const int i = s.nReps++;
  s.reps[i] = { fn, min, max, Game::Tick() + Delay(min, max) };
  s.sch.At(s.reps[i].due, F_REPEAT, i);
}

// fn once the condition holds. Its first check is skipped, as the DLL's runner first visits a new event a pass later.
// (The DLL's runner, 0x11004900, clears an event's "new" flag only when it visits it; the scheduler first checks a new
// condition on the next pump, so skipping one check makes it first test the condition on the DLL's tick.)
void EventWhen(int pred, int predArg, int fn, int fnArg = 0) { s.sch.When_(pred, predArg, fn, fnArg, true); }

// fn (0x11004410) once the group is down to a share of the units it has now. Mode 1 none
// left, 2 three quarters left, 3 half left. The group id and the count are packed into one argument for P_LOSSES.
void OnLosses(int group, int mode, int fn) {
  const int n = GroupCount(group);
  const int left = (mode == 2) ? (n * 3) / 4 : (mode == 3) ? n / 2 : 0;
  EventWhen(P_LOSSES, group * 65536 + left, fn);
}

// The callback dispatcher, defined below; AimRaiders calls it directly.
void Run(int fn, int arg);

// ---------------------------------------------------------------------------------------------------------------
// The mission's events
// ---------------------------------------------------------------------------------------------------------------

// Plymouth reinforcements (0x1100246e): three Microwave Lynx from the south-west corner. The message says it's the
// last wave when fewer than two are left (WaveBeaten counts them down before this runs).
void Reinforce() {
  for (int i = 0; i < 3; ++i) {
    Unit last = MakeAt(MapID::Lynx, HUMAN, P(0x21, 0x3C), 0, MapID::Microwave);
    Move(last, P(START_X - 4, START_Y + 4));
    SetLights(last, true);
  }
  Message(s.reinforcements < 2 ? "No more reinforcements available !" : "Reinforcements have arrived", 0xA2);
}

// Extra Cargo Trucks (0x11001cfd): three on Easy, two otherwise, from the same corner as the reinforcements.
void ExtraTrucks() {
  const int n = (s.difficulty == 0) ? 3 : 2;
  for (int i = 0; i < n; ++i) {
    Unit t = MakeAt(MapID::CargoTruck, HUMAN, P(0x21, 0x3C), 0);
    Move(t, P(START_X - 4, START_Y + 4));
    SetLights(t, true);
  }
  char text[64];
  std::snprintf(text, sizeof(text), "%d extra cargo trucks have arrived", n);
  Message(text, 0xA2);
}

// Eden's scouts (0x11001b5c): three, each patrolling its own route (the DLL's tables at 0x110103f0, 0x11010420,
// 0x110103b0).
const Location ROUTE1[] = { P(0x78, 0x0E), P(0x60, 0x06), P(0x7D, 0x24), P(0x8E, 0x29), P(0x8E, 0x0F) };
const Location ROUTE2[] = { P(0x88, 0x2F), P(0x5B, 0x37), P(0x54, 0x17), P(0x8D, 0x0E) };
const Location ROUTE3[] = { P(0x8A, 0x18), P(0x5A, 0x3A), P(0x22, 0x3C), P(0x31, 0x1A), P(0x32, 0x08), P(0x55, 0x17),
                            P(0x85, 0x0A) };

// Each scout gets a fight group of its own with its route; the group is made and routed before the scout.
void SendScouts() {
  // Per scout: its route, the route's length, its start row on the east edge, and its facing.
  struct { const Location* route; int n; int y; int dir; } starts[] = {
    { ROUTE1, 5, 2, 4 }, { ROUTE2, 4, 4, 3 }, { ROUTE3, 7, 6, 3 } };
  for (auto& st : starts) {
    const int group = NewFightGroup(EDEN);
    SetPatrol(group, st.route, st.n);
    ScGroup(group).TakeUnit(MakeAt(MapID::Scout, EDEN, P(0x9E, st.y), st.dir));
  }
}

// Laser Lynx for the group near the Tokamak (0x110024f0): one, two above Easy.
void TokamakGuard() {
  ScGroup(s.tokamakGuard).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 3), 0, MapID::Laser));
  if (s.difficulty != 0) ScGroup(s.tokamakGuard).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 3), 0, MapID::Laser));
}

// Eden's first force (0x110026c1), at its time or when the player comes near Eden's base, whichever is first:
// difficulty + 2 Lynx for the north patrol, above Easy difficulty + 1 for the base guard, and the Tokamak guards.
void FirstWave() {
  if (s.firstWaveSent) return;
  s.firstWaveSent = 1;
  for (int i = 0; i < s.difficulty + 2; ++i)
    ScGroup(s.patrolNorth).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 2), 3, MapID::Laser));
  if (s.difficulty != 0)
    for (int i = 0; i < s.difficulty + 1; ++i)
      ScGroup(s.baseGuard).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 5), 3, MapID::Laser));
  TokamakGuard();
}

// An attack wave has been beaten (0x110028d5): the next comes, bigger, and Plymouth may send help. The wave grows by
// one up to difficulty * 2 + 5. The next wave's delay is drawn before the reinforcements'.
void WaveBeaten() {
  Once(2000, 4000, F_NEXT_WAVE);
  s.reinforcements -= 1;
  if (s.reinforcements > 0) Once(1000, 2000, F_REINFORCE);
  const int cap = s.difficulty * 2 + 5;
  s.waveSize = (s.waveSize + 1 < cap) ? s.waveSize + 1 : cap;
}

// The next attack wave (0x11002841), facing every which way, sent at the player. Each Lynx's facing is a draw, made
// before the unit. When a quarter of the group is lost, WaveBeaten.
void NextWave() {
  for (int i = 0; i < s.waveSize; ++i)
    ScGroup(s.attack).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9C, 4), Game::GetRand(8), MapID::Laser));
  OnLosses(s.attack, 2, F_WAVE_BEATEN);
}

// Eden's second force (0x11002768): a patrol, and above Easy the first attack. WaveBeaten once the attack group has
// none left (on Easy it's empty, so at the event runner's first check).
void SecondWave() {
  if (s.secondWaveSent) return;
  s.secondWaveSent = 1;
  ScGroup(s.patrolWest).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 2), 3, MapID::Laser));
  ScGroup(s.patrolWest).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 4), 3, MapID::Laser));
  if (s.difficulty != 0) {
    ScGroup(s.attack).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 4), 4, MapID::Laser));
    ScGroup(s.attack).TakeUnit(MakeAt(MapID::Lynx, EDEN, P(0x9E, 6), 4, MapID::Laser));
  }
  OnLosses(s.attack, 1, F_WAVE_BEATEN);
}

// The raiders aimed at the player's Tokamak (0x1100257a, every 3200 ticks): they wait beside it, or attack anything
// when there is none. Between ticks 9500 and 13500 of every 16000, the Tokamak guards south of row 0x22 join them, up
// to four, and new guards come (0x1100255c); on Hard, again once a quarter of the raiders are lost.
void AimRaiders() {
  const Unit tokamak = FirstBuilding(HUMAN, MapID::Tokamak);
  if (tokamak.IsValid()) {
    FightGroup(s.raiders).ClearGuardedRects();
    // Three tiles around the Tokamak, in status-bar tiles: SR wraps each corner, then puts them in order.
    const int x = SX(tokamak), y = SY(tokamak);
    FightGroup(s.raiders).SetRect(SR(x - 3, y - 3, x + 3, y + 3));
  } else {
    FightGroup(s.raiders).DoAttackEnemy();
  }
  const int t = Game::Tick() % 16000;
  if (t > 9500 && t < 13500) {
    UnitList guards;
    GroupUnits(s.tokamakGuard, guards);
    for (Unit u : guards) {
      if (GroupCount(s.raiders) == 4) break;
      // The status-bar row - 1: the unit's row in the DLL's tiles.
      if (SY(u) - 1 > 0x22) {
        ScGroup(s.tokamakGuard).RemoveUnit(u);
        ScGroup(s.raiders).TakeUnit(u);
      }
    }
    if (s.difficulty == 2) OnLosses(s.raiders, 2, F_REFILL_GUARDS);
    Run(F_REFILL_GUARDS, 0);
  }
}

// Eden's base builders (0x11001de7): each one that's gone is made again at Eden's corner and given to the base group.
void ReplaceLostBuilders() {
  for (int i = 0; i < s.nBuilders; ++i) {
    auto& b = s.builders[i];
    if (!Unit(b.unit).IsLive()) {
      b.unit = MakeAt(MapID(b.type), EDEN, P(0x9E, 5), 4).GetID();
      ScGroup(s.base).TakeUnit(Unit(b.unit));
    }
  }
}

// Eden's Tokamak repair (0x11001e91, every 500 ticks): with 201 or more damage a ConVec comes in (once, while it
// lives) and repairs it; once it's whole, the repair group leaves the map. The ConVec carries nothing: the DLL gives
// it 0x40 (RPG, not a kit) as its cargo, which nothing reads.

void RepairTokamak() {                                       // 0x11001e91, every 500 ticks
  const Unit tokamak(s.edenTokamak);
  if (!(s.edenTokamak != 0 && tokamak.IsLive())) return;
  if (MaxHP(tokamak) - HP(tokamak) >= 201) {
    if (!KeptLive(s.repairer)) {                             // 0x11001ec3
      s.repairer = MakeAt(MapID::ConVec, EDEN, P(0x9F, 0x3A), 4).GetID();
      ScGroup(s.repair).TakeUnit(Unit(s.repairer));
    }
    Unit(s.repairer).DoRepair(tokamak);
  }
  if (HP(tokamak) == MaxHP(tokamak) && KeptLive(s.repairer)) FightGroup(s.repair).DoExitMap();   // 0x11001f17
}

// 0x1100163e: a straight run of tubes, or an L (along x, then along y from the corner, recorded twice).
// The tubes go into the base group's build list in this order, so the order matters.
void RecordTubeLine(int x1, int y1, int x2, int y2) {
  if (x1 != x2 && y1 != y2) {
    RecordTubeLine(x1, y1, x2, y1);
    RecordTubeLine(x2, y1, x2, y2);
    return;
  }
  const int dx = (x2 > x1) ? 1 : (x2 < x1) ? -1 : 0;
  const int dy = (y2 > y1) ? 1 : (y2 < y1) ? -1 : 0;
  int x = x1, y = y1;
  BuildingGroup(s.base).RecordTube(P(x, y));
  while (x != x2 || y != y2) {
    x += dx;
    y += dy;
    BuildingGroup(s.base).RecordTube(P(x, y));
  }
}

// Eden's base (0x11001f2a). The first time: a ConVec, an Earthworker and a RoboMiner come in, and the building group
// is told what to keep standing (mine, guard posts, storage, Tokamak, tubes). Every later time: the lost builders are
// replaced. Every time: the Tokamak is looked up again and its repair watch started if it isn't running.
void BuildBase() {
  if (!s.baseStarted) {
    s.baseStarted = 1;
    s.nBuilders = 3;
    s.builders[0] = { int(MapID::ConVec),      MakeAt(MapID::ConVec,      EDEN, P(0x9E, 5), 4).GetID() };
    s.builders[1] = { int(MapID::Earthworker), MakeAt(MapID::Earthworker, EDEN, P(0x9E, 5), 2).GetID() };
    s.builders[2] = { int(MapID::RoboMiner),   MakeAt(MapID::RoboMiner,   EDEN, P(0x9E, 5), 4).GetID() };
    s.base = NewBuildingGroup(EDEN);
    BuildingGroup base(s.base);
    base.SetRect(R(0x94, 6, 0x9A, 8));
    base.RecordBuilding(P(0x91, 0x1D), MapID::CommonOreMine);
    for (Location at : { P(0x89, 6), P(0x8E, 0x10), P(0x8F, 0x19) }) base.RecordBuilding(at, MapID::GuardPost, MapID::Laser);
    base.RecordBuilding(P(0x9B, 5), MapID::CommonStorage);
    for (Location at : { P(0x8E, 0x22), P(0x8A, 0x10), P(0x93, 6) }) base.RecordBuilding(at, MapID::GuardPost, MapID::Laser);
    base.RecordBuilding(P(0x8A, 2), MapID::Tokamak);
    RecordTubeLine(0x8F, 7, 0x89, 7);
    RecordTubeLine(0x8D, 8, 0x8D, 0x10);
    RecordTubeLine(0x8C, 0x10, 0x8B, 0x18);
    RecordTubeLine(0x8C, 0x18, 0x8F, 0x18);
    RecordTubeLine(0x8E, 0x19, 0x8E, 0x21);
    RecordTubeLine(0x8F, 7, 0x93, 6);
    for (int i = 0; i < s.nBuilders; ++i) ScGroup(s.base).TakeUnit(Unit(s.builders[i].unit));
    const Unit factory = FirstBuilding(EDEN, MapID::StructureFactory);
    if (factory.IsValid()) ScGroup(s.base).TakeUnit(factory);
    s.haveRobominer = 1;
    Repeating(1200, 1200, F_REPLACE_LOST);
  } else {
    ReplaceLostBuilders();
  }
  s.edenTokamak = FirstBuilding(EDEN, MapID::Tokamak).GetID();
  if (!s.tokamakWatch) {                                    // the DLL adds another 500-tick watch on every call
    s.tokamakWatch = 1;
    Repeating(500, 500, F_REPAIR_TOKAMAK);
  }
}

// Eden's mining (0x11002254, every 500 ticks): a new Cargo Truck when two or fewer of the mining group's are alive.
void KeepTrucks() {
  UnitList list;
  GroupUnits(s.mining, list);
  int alive = 0;
  for (Unit u : list) if (u.IsLive()) ++alive;
  if (alive <= 2) ScGroup(s.mining).TakeUnit(MakeAt(MapID::CargoTruck, EDEN, P(0x9E, 4), 4));
}

// Eden's mine is gone (0x11002412): a new RoboMiner for the base group (once the base has started), mining starts
// again once there's a mine, and the base builder runs.
void MineLost() {
  if (s.baseStarted) {
    s.builders[2] = { int(MapID::RoboMiner), MakeAt(MapID::RoboMiner, EDEN, P(0x9E, 5), 4).GetID() };
    if (s.nBuilders < 3) s.nBuilders = 3;
    s.haveRobominer = 1;
    ScGroup(s.base).TakeUnit(Unit(s.builders[2].unit));
  }
  EventWhen(P_EDEN_MINE_1, 0, F_START_MINING);
  BuildBase();
}

// Eden's mining (0x110022e9): with a mine and a smelter, the mining group is set up and takes every Eden Cargo Truck;
// without them, it tries again in 500 ticks. The RoboMiner leaves the base group once the mine is running.
void StartMining() {
  const Unit mine = FirstBuilding(EDEN, MapID::CommonOreMine);
  const Unit smelter = FirstBuilding(EDEN, MapID::CommonOreSmelter);
  if (!(mine.IsValid() && smelter.IsValid())) {
    Once(500, 500, F_START_MINING);
    return;
  }
  MiningGroup(s.mining).Setup(mine, smelter, R(0x8D, 5, 0x93, 9));
  UnitList trucks;
  Units(EDEN, MapID::CargoTruck, trucks);
  for (Unit u : trucks) ScGroup(s.mining).TakeUnit(u);
  Repeating(500, 500, F_KEEP_TRUCKS);
  EventWhen(P_EDEN_MINE_0, 0, F_MINE_LOST);
  if (s.base >= 0 && s.baseStarted && s.haveRobominer) ScGroup(s.base).RemoveUnit(Unit(s.builders[2].unit));
}

// Disasters: earthquakes all over (0x11002965), more near the middle above Easy (0x1100293c), and meteors that miss
// the player's start (0x1100298c). The quakes draw y before x, as the DLL does; the meteor x before y.
void QuakeAnywhere() {
  const int y = Game::GetRand(0x3E);
  const int x = Game::GetRand(100);
  Game::CreateEarthquake(P(x + 0x20, y + 1), 1);
}

// An earthquake near the middle of the map, magnitude 1.
void QuakeMiddle() {
  const int y = Game::GetRand(0x1E);
  const int x = Game::GetRand(0x1E);
  Game::CreateEarthquake(P(x + 0x40, y + 8), 1);
}

// A size-1 meteor: x then y are drawn again while they land in the box around the player's start.
void Meteor() {
  int x, y;
  do {
    x = Game::GetRand(0x6E);
    y = Game::GetRand(0x40);
  } while (x >= 0x0D && x <= 0x19 && y >= 0x15 && y <= 0x1E);
  Game::CreateMeteor(P(x + 0x1F, y - 1), MeteorSize(1));
}

// Eden's groups (0x110029f1), in the DLL's order: two patrols, the base guard, the attack group, the Tokamak guard,
// the raiders, the mining group and the repair group. The group ids depend on this order.
void MakeEdenGroups() {                                      // 0x110029f1
  s.patrolNorth = NewFightGroup(EDEN);
  FightGroup(s.patrolNorth).SetRect(R(0x8B, 4, 0x98, 0x16));
  { const Location r[] = { P(0x8B, 2), P(0x8D, 0x21), P(0x95, 7) }; SetPatrol(s.patrolNorth, r, 3); }
  ScGroup(s.patrolNorth).SetLights(true);
  s.patrolWest = NewFightGroup(EDEN);
  FightGroup(s.patrolWest).SetRect(R(0x8B, 4, 0x98, 0x16));
  { const Location r[] = { P(0x88, 0x0E), P(0x57, 0x17), P(0x30, 9), P(0x28, 0x30), P(0x2E, 0x2C), P(0x8A, 0x30) };
    SetPatrol(s.patrolWest, r, 6); }
  ScGroup(s.patrolWest).SetLights(true);
  s.baseGuard = NewFightGroup(EDEN);
  FightGroup(s.baseGuard).SetRect(R(0x8B, 3, 0x9C, 0x0A));
  FightGroup(s.baseGuard).DoGuardRect();
  ScGroup(s.baseGuard).SetLights(true);
  s.attack = NewFightGroup(EDEN);
  FightGroup(s.attack).SetRect(R(0x2D, 0x15, 0x36, 0x1C));   // beside the player's start
  FightGroup(s.attack).DoAttackEnemy();
  ScGroup(s.attack).SetLights(true);
  s.tokamakGuard = NewFightGroup(EDEN);
  FightGroup(s.tokamakGuard).SetRect(R(0x88, 0x26, 0x8E, 0x2A));
  ScGroup(s.tokamakGuard).SetLights(true);
  s.raiders = NewFightGroup(EDEN);
  FightGroup(s.raiders).SetRect(R(0x2B, 0x2C, 0x2D, 0x2E));
  ScGroup(s.raiders).SetLights(false);
  s.mining = NewMiningGroup(EDEN);
  s.repair = NewFightGroup(EDEN);
  FightGroup(s.repair).SetRect(R(0x9B, 0x32, 0x9F, 0x35));
}

// ---------------------------------------------------------------------------------------------------------------
// The scheduler's dispatchers
// ---------------------------------------------------------------------------------------------------------------

// Runs callback `fn` with its argument: the scheduler's RunFn.
void Run(int fn, int arg) {
  switch (fn) {
    // A repeating event: run it, then draw the next delay from its due tick (after the run, so the draw comes after
    // any the callback makes), and schedule it again.
    case F_REPEAT: {
      auto& r = s.reps[arg];
      Run(r.fn, 0);
      r.due += Delay(r.min, r.max);
      s.sch.At(r.due, F_REPEAT, arg);
      break;
    }
    case F_SEND_SCOUTS:     SendScouts();          break;
    case F_BUILD_BASE:      BuildBase();           break;
    case F_REINFORCE:       Reinforce();           break;
    case F_FIRST_WAVE:      FirstWave();           break;
    case F_SECOND_WAVE:     SecondWave();          break;
    case F_NEXT_WAVE:       NextWave();            break;
    case F_WAVE_BEATEN:     WaveBeaten();          break;
    case F_TOKAMAK_GUARD:   TokamakGuard();        break;
    // New Tokamak guards in 500-1000 ticks.
    case F_REFILL_GUARDS:   Once(500, 1000, F_TOKAMAK_GUARD); break;
    case F_AIM_RAIDERS:     AimRaiders();          break;
    case F_REPLACE_LOST:    ReplaceLostBuilders(); break;
    case F_REPAIR_TOKAMAK:  RepairTokamak();       break;
    case F_KEEP_TRUCKS:     KeepTrucks();          break;
    case F_MINE_LOST:       MineLost();            break;
    case F_START_MINING:    StartMining();         break;
    case F_EXTRA_TRUCKS:    ExtraTrucks();         break;
    // The extra trucks, `arg` ticks later (the delay depends on which event fired).
    case F_TRUCKS_LATER:    Once(arg, arg, F_EXTRA_TRUCKS); break;
    case F_METEOR:          Meteor();              break;
    case F_QUAKE_MIDDLE:    QuakeMiddle();         break;
    case F_QUAKE_ANYWHERE:  QuakeAnywhere();       break;
    case F_SAVE_CARRY:      SaveCarryOver("q01", s.difficulty, "all the victory conditions met"); break;
    default: Log("unknown callback %d", fn);
  }
}

// Tests condition `pred` with its argument: the scheduler's TestFn.
bool Test(int pred, int arg) {
  switch (pred) {
    // OnLosses packs the group id (high part) and the count to fall to (low 16 bits) in one argument.
    case P_LOSSES:         return GroupCount(arg / 65536) <= arg % 65536;
    // The areas by Eden's base (area events, 0x110044d0) that bring out the first and second forces.
    case P_NEAR_FIRST:     return PlayerInRect(HUMAN, R(0x87, 1, 0x87 + 0x18, 1 + 0x20));
    case P_NEAR_SECOND:    return PlayerInRect(HUMAN, R(0x8A, 1, 0x8A + 0x18, 1 + 0x0A));
    case P_EDEN_MINE_1:    return UnitCount(EDEN, MapID::CommonOreMine) == 1;
    case P_EDEN_MINE_0:    return UnitCount(EDEN, MapID::CommonOreMine) == 0;
    case P_HUMAN_MINE_1:   return UnitCount(HUMAN, MapID::CommonOreMine) == 1;
    case P_HUMAN_TRUCKS_0: return UnitCount(HUMAN, MapID::CargoTruck) == 0;
    case P_CARRY_WON:      return s.obj.AllWon();
    default: return false;
  }
}

// ---------------------------------------------------------------------------------------------------------------
// The placement and the difficulty's start
// ---------------------------------------------------------------------------------------------------------------

// One placed unit: its type, its 0-based player, its status-bar tile and its facing (0-7).
struct Placed { MapID type; int player; int x, y; int dir; };

// The players, then the units in the order listed (the unit ids depend on it).
void ApplyPlacement() {
  // Players: colony, human or AI, colour.
  Player[0].GoPlymouth(); Player[0].GoHuman(); Player[0].SetColor(PlayerColor::Red);
  Player[1].GoEden();     Player[1].GoAI();    Player[1].SetColor(PlayerColor::Blue);

  // Units, in order; the beacons come after the 20th (before Eden's mine on one of them).
  static const Placed units[] = {
    { MapID::CommandCenter,    0, 17, 28, 0 },
    { MapID::StructureFactory, 0, 17, 24, 0 },
    { MapID::CommonOreSmelter, 0, 22, 24, 0 },
    { MapID::Tokamak,          0, 12, 46, 0 },
    { MapID::ConVec,           0, 18, 21, 5 },
    { MapID::ConVec,           0, 16, 21, 6 },
    { MapID::CargoTruck,       0, 25, 22, 0 },
    { MapID::CargoTruck,       0, 25, 25, 1 },
    { MapID::CargoTruck,       0, 22, 21, 6 },
    { MapID::RoboSurveyor,     0, 23, 27, 1 },
    { MapID::RoboMiner,        0, 21, 29, 7 },
    { MapID::RoboMiner,        0, 13, 28, 5 },
    { MapID::RoboDozer,        0, 17, 31, 2 },
    { MapID::CommandCenter,    1, 116, 5, 0 },
    { MapID::CommonOreSmelter, 1, 112, 5, 0 },
    { MapID::Tokamak,          1, 126, 61, 0 },
    { MapID::StructureFactory, 1, 121, 5, 0 },
    { MapID::CargoTruck,       1, 107, 17, 2 },
    { MapID::CargoTruck,       1, 108, 9, 2 },
    { MapID::CargoTruck,       1, 109, 25, 2 },
    { MapID::CommonOreMine,    1, 114, 30, 0 },
  };
  int made = 0;
  for (const Placed& u : units) {
    if (made == 20) {
      // The beacons, in this order. Random yields and variants draw from the
      // game's random numbers.
      Game::CreateMine(S(56, 23),  MineType::CommonOre, OreYield::Bar2, OreVariant::Mid);
      Game::CreateMine(S(114, 30), MineType::CommonOre, OreYield::Bar2, OreVariant::Random);
      Game::CreateMine(S(109, 43), MineType::CommonOre, OreYield::Bar3, OreVariant::Mid);
      Game::CreateMine(S(103, 57), MineType::CommonOre, OreYield::Bar2, OreVariant::Mid);
      Game::CreateMine(S(121, 38), MineType::CommonOre, OreYield::Bar3, OreVariant::Random);
      Game::CreateMine(S(17, 10),  MineType::CommonOre, OreYield::Bar1, OreVariant::Mid);
      Game::CreateMine(S(66, 5),   MineType::Fumarole,  OreYield::Random, OreVariant::Random);
    }
    ++made;
    Game::CreateUnit(u.type, S(u.x, u.y), u.player, MapID::None, UnitDirection(u.dir), true);
  }
}

// Both players' start at the chosen difficulty: tech, colonists, food, ore, the
// Structure Factory's kits and the view for Plymouth; tech level 12 and nothing else for Eden.
void MakePlayers(int d) {
  // Plymouth's start, by difficulty.
  struct P1 { int workers, scientists, food, ore; };
  static const P1 p1[3] = { { 28, 5, 2500, 1800 }, { 25, 5, 2000, 1200 }, { 20, 5, 1000, 600 } };

  // Player 1 (Plymouth).
  Player[HUMAN].SetTechLevel(3);
  for (int tech : { 2114, 3201, 3408 }) MarkResearch(HUMAN, tech);
  Player[HUMAN].SetWorkers(p1[d].workers);
  Player[HUMAN].SetScientists(p1[d].scientists);
  Player[HUMAN].SetKids(0);
  Player[HUMAN].SetFoodStored(p1[d].food);
  Player[HUMAN].SetCommonOre(p1[d].ore);
  Player[HUMAN].SetRareOre(0);
  // The Structure Factory's bays: Easy a Residence and an Agridome, then four Microwave Guard Posts; Normal four;
  // Hard two (bays 5 and 6).
  if (Unit f = FirstBuilding(HUMAN, MapID::StructureFactory); f.IsValid()) {
    if (d == 0) {
      SetFactoryCargo(f, 0, MapID::Residence);
      SetFactoryCargo(f, 1, MapID::Agridome);
    }
    const int firstGP = (d == 2) ? 4 : 2;
    for (int bay = firstGP; bay < 6; ++bay) SetFactoryCargo(f, bay, MapID::GuardPost, MapID::Microwave);
  }
  Player[HUMAN].CenterViewOn(S(17, 28));

  // Player 2 (Eden).
  Player[EDEN].SetTechLevel(12);
  Player[EDEN].SetWorkers(0);
  Player[EDEN].SetScientists(0);
  Player[EDEN].SetKids(0);
  Player[EDEN].SetFoodStored(0);
  Player[EDEN].SetCommonOre(0);
  Player[EDEN].SetRareOre(0);
}

// The start: the map's changes, the players, Eden's groups, the objectives and Eden's timetable. Keep the calls in
// this order: the scheduler's entries run in the order they're made, and the random draws must come in this order.
void OnInit() {
  const int d = Difficulty();
  const Goals& goals = GOALS[d];
  s.difficulty = d;
  s.waveSize = (d == 0) ? 0 : 1;
  s.reinforcements = 2;
  // No base group yet: 0 is a valid group id, so -1 marks none (StartMining checks it).
  s.base = -1;
  Log("Difficulty: %s", DifficultyName(d));

  // The bottom row, and one tile by Eden's base, can't be crossed (0x1100137f, 0x11002EE1).
  for (int x = 1; x <= 127; ++x) SetCellType(S(x, 64), 6);
  SetCellType(P(0x96, 9), 6);
  MakePlayers(d);
  Game::SetDaylightEverywhere(false);
  Game::SetDaylightMoves(true);
  Game::FreeMoraleLevel(AllPlayers);
  MakeEdenGroups();

  // Relocation: the base packed into kits, ready to move.
  Victory(s.obj, CreateKitTrigger(MapID::CommonOreSmelter, 1, NoTrigger, HUMAN), "Have a Common Ore Smelter kit in storage");
  Victory(s.obj, CreateKitTrigger(MapID::StructureFactory, 1, NoTrigger, HUMAN), "Have a Structure Factory kit in storage");
  Victory(s.obj, CreateKitTrigger(MapID::CommandCenter, 1, NoTrigger, HUMAN), "Have a Command Center kit in storage");
  Victory(s.obj, CreateKitTrigger(MapID::Tokamak, 1, NoTrigger, HUMAN), "Have a Tokamak kit in storage");
  Failure(s.obj, CreateResourceTrigger(TriggerResource::Colonists, CompareMode::Lower, goals.failColonists, NoTrigger, HUMAN),
          KeepText("fewer than %d colonists", goals.failColonists));
  Failure(s.obj, CreateResourceTrigger(TriggerResource::Scientists, CompareMode::Lower, goals.failScientists, NoTrigger, HUMAN),
          KeepText("fewer than %d scientists", goals.failScientists));

  // Eden's timetable, in the order the DLL makes it (each draw from the game's random numbers in turn).
  Once(goals.scouts[0], goals.scouts[1], F_SEND_SCOUTS);
  Once(goals.baseAt, goals.baseAt, F_BUILD_BASE);
  Once(7500, 7500, F_REINFORCE);
  Once(goals.firstWave[0], goals.firstWave[1], F_FIRST_WAVE);
  Once(goals.secondWave[0], goals.secondWave[1], F_SECOND_WAVE);
  Once(10000, 10000, F_REINFORCE);
  if (d == 0) {
    Once(4000, 8000, F_METEOR);
  } else {
    Repeating(4000, 8000, F_METEOR);
    Repeating(2500, 5500, F_QUAKE_MIDDLE);
  }

  // The colony's goals. The texts are made with KeepText because the game keeps their pointers.
  Victory(s.obj, CreateResourceTrigger(TriggerResource::Food, CompareMode::GreaterEqual, goals.food, NoTrigger, HUMAN),
          KeepText("Store %d units of food", goals.food));
  Victory(s.obj, CreateResourceTrigger(TriggerResource::CommonOre, CompareMode::GreaterEqual, goals.ore, NoTrigger, HUMAN),
          KeepText("Collect %d units of Common Metals", goals.ore));
  Victory(s.obj, CreateResourceTrigger(TriggerResource::Colonists, CompareMode::GreaterEqual, goals.colonists, NoTrigger, HUMAN),
          KeepText("Have at least %d total colonists surviving", goals.colonists));
  Victory(s.obj, CreateResourceTrigger(TriggerResource::Scientists, CompareMode::GreaterEqual, goals.scientists, NoTrigger, HUMAN),
          KeepText("Have at least %d scientists surviving", goals.scientists));
  // The carry-over for q02, once every victory condition has been met. A plain condition: no skipped first check.
  s.sch.When_(P_CARRY_WON, 0, F_SAVE_CARRY, 0);

  // Coming near Eden's base brings its forces out early.
  EventWhen(P_NEAR_FIRST, 0, F_FIRST_WAVE);
  EventWhen(P_NEAR_SECOND, 0, F_SECOND_WAVE);
  Failure(s.obj, CreateOperationalTrigger(MapID::CommandCenter, CompareMode::Equal, 0, HUMAN, NoTrigger),
          "no working Command Center");

  // What follows from the mines on both sides. Eden's mine (P(0x91, 0x1D)) is made by the placement.
  EventWhen(P_EDEN_MINE_0, 0, F_BUILD_BASE);
  // The extra trucks come 1000 ticks later per difficulty step: after the player's first mine, or when the player
  // has no truck left.
  const int truckDelay = d * 1000;
  EventWhen(P_HUMAN_MINE_1, 0, F_TRUCKS_LATER, truckDelay + 2500);
  EventWhen(P_HUMAN_TRUCKS_0, 0, F_TRUCKS_LATER, truckDelay + 500);
  StartMining();
  Repeating(3000, 7000, F_QUAKE_ANYWHERE);
  Repeating(3200, 3200, F_AIM_RAIDERS);
}

// The game's end has been seen (and the carry-over written on a win). Not saved: a loaded game starts it false.
bool gEnded = false;

}  // namespace

// ---------------------------------------------------------------------------------------------------------------
// The mission's exports
// ---------------------------------------------------------------------------------------------------------------

// A new game: a fresh state and log, then the placement and the start.
MISSION_API ibool InitProc() {
  std::memset(&s, 0, sizeof(s));
  gEnded = false;
  LogStart("q01 (C++ Remake) v" REN_VERSION ": Outpost : Renegades - Relocation");
  ApplyPlacement();
  OnInit();
  return 1;
}

// Every game cycle: the scheduler's pump, the objectives' log lines, and the carry-over once the game reports a win
// (reason 3).
MISSION_API void AIProc() {
  s.sch.Pump(&Run, &Test);
  s.obj.Poll();
  if (!gEnded && EndReason() != 0) {
    gEnded = true;
    Log("The game ended: reason %d", EndReason());
    if (EndReason() == 3) SaveCarryOver("q01", s.difficulty, "the game reports the win");
  }
}

// The state the game saves and loads: the whole State struct, as raw bytes.
REN_SAVE_REGIONS(s)

// The game unloads the mission: write the carry-over on a win that AIProc hasn't seen yet.
MISSION_API void OnEndMission(OnEndMissionArgs*) {
  if (!gEnded && EndReason() == 3) {
    gEnded = true;
    SaveCarryOver("q01", s.difficulty, "the game reports the win");
  }
}
