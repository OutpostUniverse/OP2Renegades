// Renegades.h - the shared layer of the C++ Renegades missions (q01-q04), on TethysAPI.
//
// The helpers here wrap the game's calls the way the missions need them, so that they play the same game tick for
// tick. Where TethysAPI's own function doesn't (DoMove, DoDock, DoDumpCargo, DoTransferCargo, DoMiningRoute,
// CreateSetTrigger), the helper sends a command packet, or passes the triggers' ids, instead of calling the raw thunk;
// the raw move thunk crashes the pathfinder.
//
// One mission is one translation unit: this header defines the DLL's shared exports (RenNoTrigger) and its globals, so
// include it in exactly one .cpp per DLL.
//
// The carry-over file (the campaign store: reading, writing and the writer q01-q03 share) is in Carry.h, which
// builds on this one.
//
// Coordinates. The original DLLs' numbers are the game's internal tiles, so P(x, y) is just Location(x, y), and
// R(...) a MapRect. Placement files hold status-bar tiles: S(x, y).
//
// Saved games. The game saves the mission's state through GetSaveRegions as raw bytes. Everything a mission keeps
// between ticks (units and groups as ids, the scheduler, the event runner, flags) goes in one plain struct with no
// pointers, no std::string or std::vector, no function pointers (they move with the DLL's load address): callbacks are
// numbers, dispatched by a switch in the mission.
#pragma once

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>

#include "Version.h"   // REN_VERSION, in each mission's log

#include "Tethys/API/API.h"
#include "Tethys/Resource/SoundID.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <utility>
#include <vector>

#pragma comment(lib, "winmm.lib")

namespace Ren {

using namespace Tethys;
using namespace Tethys::TethysAPI;

// =====================================================================================================================
// Coordinates
// =====================================================================================================================

/// A DLL tile (the game's internal one).
constexpr Location P(int x, int y) { return Location(x, y); }
/// A DLL rectangle.
constexpr MapRect R(int x1, int y1, int x2, int y2) { return MapRect(x1, y1, x2, y2); }

/// A status-bar tile (as placement files hold them) as an internal one: no wrap.
inline Location S(int x, int y) { return Location(x - 1 + GameMap::GetPaddingWidth(), y - 1); }
/// A status-bar rectangle: each corner through GameMap::At (wrapped), then put in order (a corner that wraps can come
/// out on the other side).
inline MapRect SR(int x1, int y1, int x2, int y2) {
  const Location a = GameMap::At(x2, y2), b = GameMap::At(x1, y1);
  return MapRect((a.x < b.x) ? a.x : b.x, (a.y < b.y) ? a.y : b.y, (a.x > b.x) ? a.x : b.x, (a.y > b.y) ? a.y : b.y);
}
/// A unit's tile in status-bar coordinates: the inverse of S().
inline int SX(const Unit& u) { return u.GetLocation().x - GameMap::GetPaddingWidth() + 1; }
inline int SY(const Unit& u) { return u.GetLocation().y + 1; }
/// A unit's DLL tile.
inline int IX(const Unit& u) { return u.GetLocation().x; }
inline int IY(const Unit& u) { return u.GetLocation().y; }

/// A tile on the game's padded grid (x within the padded width, y within the height). The setters below ignore a
/// tile off it instead of letting the game write out of bounds.
inline bool OnGrid(Location l) {
  return l.x >= 0 && l.y >= 0 && l.x < GameMap::GetPaddedWidth() && l.y < GameMap::GetHeight();
}

// =====================================================================================================================
// The mission's files: its folder, and the log
// =====================================================================================================================

/// The mission DLL's own module handle (the address of this function lies in it), not the game's.
inline HMODULE ThisModule() {
  HMODULE h = nullptr;
  GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCSTR>(&ThisModule), &h);
  return h;
}

/// The mission DLL's folder: where its WAVs and its carry-over file are. "." if the path
/// has no slash.
inline std::string MissionDir() {
  char p[MAX_PATH] = {};
  GetModuleFileNameA(ThisModule(), p, MAX_PATH);
  std::string s(p);
  const size_t slash = s.find_last_of("\\/");
  return (slash == std::string::npos) ? std::string(".") : s.substr(0, slash);
}
/// The mission DLL's file name without its extension (q01Cpp): the log's name.
inline std::string MissionName() {
  char p[MAX_PATH] = {};
  GetModuleFileNameA(ThisModule(), p, MAX_PATH);
  std::string s(p);
  const size_t slash = s.find_last_of("\\/");
  if (slash != std::string::npos) s = s.substr(slash + 1);
  const size_t dot = s.find_last_of('.');
  if (dot != std::string::npos) s.resize(dot);
  return s;
}

/// The log file: OPU\logs\<dll name>.log beside the game when there's such a folder, else beside the DLL. Worked
/// out once and kept.
inline const std::string& LogPath() {
  static std::string path;
  if (path.empty()) {
    char exe[MAX_PATH] = {};
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    std::string dir(exe);
    const size_t slash = dir.find_last_of("\\/");
    dir = (slash == std::string::npos) ? std::string(".") : dir.substr(0, slash);
    std::string logs = dir + "\\OPU\\logs";
    const DWORD attr = GetFileAttributesA(logs.c_str());
    if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) logs = MissionDir();
    path = logs + "\\" + MissionName() + ".log";
  }
  return path;
}

/// A line in the mission's log, stamped with the game's tick and mark. printf-style, cut at 1023 characters. The
/// file is opened and closed for each line, so a crash loses nothing.
inline void Log(const char* fmt, ...) {
  char text[1024];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(text, sizeof(text), fmt, args);
  va_end(args);
  int tick = 0;
  if (auto* impl = GameImpl::GetInstance()) tick = impl->tick_;
  if (FILE* f = std::fopen(LogPath().c_str(), "a")) {
    std::fprintf(f, "[tick %d, mark %d] %s\n", tick, tick / 100, text);
    std::fclose(f);
  }
}

/// A fresh log for a new game: each game starts the mission's log anew.
inline void LogStart(const char* what) {
  if (FILE* f = std::fopen(LogPath().c_str(), "w")) {
    std::fprintf(f, "%s\n", what);
    std::fclose(f);
  }
}

// =====================================================================================================================
// Messages and sounds
// =====================================================================================================================

/// The game's sound settings: SoundManager +0x920 is the "sound is on" flag
/// (AddMapSound, 0x47EDB0, plays nothing while it is 0), +0x914 the volume step (outpost2.ini's SoundVol; a sound
/// plays at -50 * step hundredths of a dB, 0x47E32D). TethysAPI's SoundManager has no named members for them.
inline int& GameSoundOn()  { return *reinterpret_cast<int*>(reinterpret_cast<char*>(SoundManager::GetInstance()) + 0x920); }
inline int  GameSoundVol() { return *reinterpret_cast<int*>(reinterpret_cast<char*>(SoundManager::GetInstance()) + 0x914); }

/// A message for every player, at pixel (0, 0); sound id 0 (Beep8) by default.
inline void Message(const char* text, int sound = 0) {
  Game::AddMessage(text, SoundID(sound), AllPlayers, 0, 0);
  Log("Message: %s", text);
}
/// A message with no sound. AddMessage itself always plays one, so the game's sound flag is cleared for the call and
/// put back.
inline void MessageSilent(const char* text) {
  int& on = GameSoundOn();
  const int was = on;
  on = 0;
  Game::AddMessage(text, SoundID(0), AllPlayers, 0, 0);
  on = was;
  Log("Message: %s", text);
}
/// A message for one player (0-based), at a pixel (the message's map link).
inline void MessageAt(const char* text, int sound, int player0, int px, int py) {
  Game::AddMessage(text, SoundID(sound), player0, px, py);
  Log("MessageAt: %s", text);
}
/// A global game sound, for every player or one.
inline void Sound(int sound, int player0 = AllPlayers) { Game::AddGameSound(SoundID(sound), player0); }

namespace Detail {
/// The WAV that's playing: PlaySound's SND_MEMORY plays from this buffer, so it has to outlive the call.
inline std::vector<char>& WavBytes() { static std::vector<char> bytes; return bytes; }

// Scales a RIFF WAVE's PCM samples in place by the game's volume step (-50 * step hundredths of a dB), as the game
// scales its own sounds. Walks the chunks from byte 12 (after "RIFF", size, "WAVE"); each chunk is padded to an even
// size. 8-bit samples are unsigned around 128, 16-bit ones signed. Anything but PCM (format 1) is left as it is.
inline void ScaleWav(std::vector<char>& w, int step) {
  if (step <= 0) return;
  const double gain = std::pow(10.0, -50.0 * step / 2000.0);
  int bits = 0;
  for (size_t at = 12; at + 8 <= w.size();) {
    uint32_t len;
    std::memcpy(&len, w.data() + at + 4, 4);
    const size_t body = at + 8;
    if (body + len > w.size()) break;
    if (std::memcmp(w.data() + at, "fmt ", 4) == 0 && len >= 16) {
      uint16_t fmt, b;
      std::memcpy(&fmt, w.data() + body, 2);
      std::memcpy(&b, w.data() + body + 14, 2);
      if (fmt != 1) return;
      bits = b;
    } else if (std::memcmp(w.data() + at, "data", 4) == 0) {
      if (bits == 8) {
        for (size_t i = 0; i < len; ++i) {
          auto& v = reinterpret_cast<unsigned char&>(w[body + i]);
          v = static_cast<unsigned char>(128 + std::lround((v - 128) * gain));
        }
      } else if (bits == 16) {
        for (size_t i = 0; i + 1 < len; i += 2) {
          int16_t v;
          std::memcpy(&v, w.data() + body + i, 2);
          v = static_cast<int16_t>(std::lround(v * gain));
          std::memcpy(w.data() + body + i, &v, 2);
        }
      }
      return;
    }
    at = body + len + (len & 1);
  }
}
}  // namespace Detail

/// A WAV in the mission's folder, through Windows at the game's volume, one at a time. True when the file is there
/// and is a WAV (whether or not it plays here); a caller can fall back to a stock sound when it's false. Played only
/// on the machine of the player it's for; a new one stops the one playing.
inline bool PlayWav(const char* file, int player0 = AllPlayers) {
  const std::string path = MissionDir() + "\\" + file;
  std::vector<char> data;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) data.insert(data.end(), buf, buf + n);
    std::fclose(f);
  }
  if (data.size() < 44 || std::memcmp(data.data(), "RIFF", 4) != 0 || std::memcmp(data.data() + 8, "WAVE", 4) != 0) {
    Log("PlayWav: %s %s", path.c_str(), data.empty() ? "not found" : "is not a WAV file");
    return false;
  }
  if (player0 != AllPlayers && player0 != Game::LocalPlayer()) return true;
  if (GameSoundOn() == 0) { Log("PlayWav: %s not played: the game's sound is off", file); return true; }
  Detail::ScaleWav(data, GameSoundVol());
  // Stop the one playing before its buffer is replaced.
  PlaySoundA(nullptr, nullptr, 0);
  Detail::WavBytes().swap(data);
  PlaySoundA(Detail::WavBytes().data(), nullptr, SND_MEMORY | SND_ASYNC | SND_NODEFAULT);
  Log("PlayWav: %s", file);
  return true;
}
/// Stops the WAV that's playing and frees its buffer.
inline void StopWav() { PlaySoundA(nullptr, nullptr, 0); Detail::WavBytes().clear(); }

// =====================================================================================================================
// Names (for the carry-over file, which holds units by name) and weapons
// =====================================================================================================================

// Every MapID the carry-over file can name, as an X-macro: NameOf and MapIdOf expand it into their comparisons. The
// names are TethysAPI's MapID members.
#define REN_MAP_IDS(X)                                                                                                \
  X(CargoTruck) X(ConVec) X(Spider) X(Scorpion) X(Lynx) X(Panther) X(Tiger) X(RoboSurveyor) X(RoboMiner) X(GeoCon)    \
  X(Scout) X(RoboDozer) X(EvacuationTransport) X(RepairVehicle) X(Earthworker) X(SmallCapacityAirTransport) X(Tube)   \
  X(Wall) X(LavaWall) X(MicrobeWall) X(CommonOreMine) X(RareOreMine) X(GuardPost) X(LightTower) X(CommonStorage)       \
  X(RareStorage) X(Forum) X(CommandCenter) X(MHDGenerator) X(Residence) X(RobotCommand) X(TradeCenter) X(BasicLab)     \
  X(MedicalCenter) X(Nursery) X(SolarPowerArray) X(RecreationFacility) X(University) X(Agridome) X(DIRT) X(Garage)     \
  X(MagmaWell) X(MeteorDefense) X(GeothermalPlant) X(ArachnidFactory) X(ConsumerFactory) X(StructureFactory)           \
  X(VehicleFactory) X(StandardLab) X(AdvancedLab) X(Observatory) X(ReinforcedResidence) X(AdvancedResidence)           \
  X(CommonOreSmelter) X(Spaceport) X(RareOreSmelter) X(GORF) X(Tokamak) X(AcidCloud) X(EMP) X(Laser) X(Microwave)     \
  X(RailGun) X(RPG) X(Starflare) X(Supernova) X(ESG) X(Stickyfoam) X(ThorsHammer) X(EnergyCannon) X(EMPMissile)       \
  X(MiningBeacon) X(MagmaVent) X(Fumarole) X(Wreckage)

/// A MapID's name: "None" for none or an unknown id; a Guard Post's StarflareGP / SupernovaGP read as the weapon's
/// own name.
inline const char* NameOf(MapID id) {
  if (id == MapID::StarflareGP) return "Starflare";
  if (id == MapID::SupernovaGP) return "Supernova";
// One id: its name.
#define REN_NAME_CASE(n) if (id == MapID::n) return #n;
  REN_MAP_IDS(REN_NAME_CASE)
#undef REN_NAME_CASE
  return "None";
}
/// A name's MapID: MapID::None for an unknown name.
inline MapID MapIdOf(const char* name) {
  if (name == nullptr) return MapID::None;
// One name: its id.
#define REN_ID_CASE(n) if (std::strcmp(name, #n) == 0) return MapID::n;
  REN_MAP_IDS(REN_ID_CASE)
#undef REN_ID_CASE
  return MapID::None;
}
/// MapIdOf for a std::string (a name read from the carry-over file).
inline MapID MapIdOf(const std::string& name) { return MapIdOf(name.c_str()); }

/// A Guard Post's Starflare and Supernova are its own turret versions (StarflareGP, SupernovaGP), so the plain
/// weapon names give the right unit. Any other carrier or weapon is unchanged.
constexpr MapID WeaponFor(MapID carrier, MapID weapon) {
  return (carrier != MapID::GuardPost) ? weapon
       : (weapon == MapID::Starflare)  ? MapID::StarflareGP
       : (weapon == MapID::Supernova)  ? MapID::SupernovaGP
       : weapon;
}

/// A truck's cargo names, as the carry-over file holds them: Empty, Food, CommonOre, RareOre, CommonMetal, RareMetal,
/// CommonRubble, RareRubble, Spacecraft, Wreckage, GeneBank, in CargoType's order. "Empty" for a value out of range.
inline const char* CargoName(CargoType c) {
  static const char* const kNames[] = { "Empty", "Food", "CommonOre", "RareOre", "CommonMetal", "RareMetal",
                                        "CommonRubble", "RareRubble", "Spacecraft", "Wreckage", "GeneBank" };
  const int i = int(c);
  return (i >= 0 && i < int(sizeof(kNames) / sizeof(kNames[0]))) ? kNames[i] : "Empty";
}
/// A cargo name back to its CargoType number, -1 for an unknown one. "Ore", "Metal" and "Rubble" are taken for the
/// common kinds too.
inline int CargoTypeOf(const char* name) {
  static const char* const kNames[] = { "Empty", "Food", "CommonOre", "RareOre", "CommonMetal", "RareMetal",
                                        "CommonRubble", "RareRubble", "Spacecraft", "Wreckage", "GeneBank" };
  if (name == nullptr) return -1;
  for (int i = 0; i < int(sizeof(kNames) / sizeof(kNames[0])); ++i) if (std::strcmp(name, kNames[i]) == 0) return i;
  if (std::strcmp(name, "Ore") == 0) return 2;
  if (std::strcmp(name, "Metal") == 0) return 4;
  if (std::strcmp(name, "Rubble") == 0) return 6;
  return -1;
}

// =====================================================================================================================
// Units
// =====================================================================================================================

/// One unit on `at` itself. Lights on by default. The weapon goes through WeaponFor and the direction is taken
/// modulo 8.
inline Unit Make(MapID type, int player0, Location at, int direction = 0, MapID weapon = MapID::None,
                 bool lights = true) {
  return Game::CreateUnit(type, at, player0, WeaponFor(type, weapon), UnitDirection(direction & 7), lights);
}

/// One unit on a clear tile the game finds near `at`, or on `at` when it finds none.
inline Unit MakeNear(MapID type, int player0, Location at, int direction = 0, MapID weapon = MapID::None,
                     bool lights = true) {
  Location spot = GameMap::FindUnitPlacementLocation(at, type);
  if (spot.x < 0) spot = at;
  return Game::CreateUnit(type, spot, player0, WeaponFor(type, weapon), UnitDirection(direction & 7), lights);
}

/// A beacon made with a mission DLL's own numbers, passed unchanged to Outpost2.exe's exported
/// TethysGame::CreateBeacon (0x478940, a static __fastcall, in 1.3.6 and 1.4.1). Game::CreateMine turns a variant
/// name into the internal number by the bar count and can pre-roll the yield; this doesn't, and takes numbers with
/// no name too, such as q02.dll's variant 3, which the game keeps and draws nothing for. ore 0 common, 1 rare; yield
/// 0 three bars, 1 two, 2 one; variant the internal number; -1 random. Returns the beacon, or an empty Unit when the
/// game made none.
inline Unit CreateBeaconRaw(Location at, MapID type, int ore, int yield, int variant) {
  using Fn = ibool FASTCALL(MapID, int, int, int, int, int);
  return OP2Thunk<0x478940, Fn>(type, at.x, at.y, ore, yield, variant) ? *(_Player::GetInstance(6)->GetBeacons())
                                                                         : Unit();
}

/// Wreckage made with a mission DLL's own numbers,
/// passed unchanged to Outpost2.exe's exported TethysGame::CreateWreck (0x4789F0, a static __fastcall, in 1.3.6 and
/// 1.4.1). TethysAPI's Game::CreateWreckage makes nothing unless techId is 8000-12095; a DLL calls the game with any
/// number, e.g. q04.dll's unit parts with tech 0 (0x11003EA9), and the game makes that wreck, which takes a unit id
/// as any wreck does. Returns the wreckage, or an empty Unit when the game made none.
inline Unit CreateWreckRaw(Location at, int techId, bool discovered) {
  using Fn = ibool FASTCALL(int, int, int, ibool);
  return OP2Thunk<0x4789F0, Fn>(at.x, at.y, techId, discovered ? 1 : 0) ? *(_Player::GetInstance(6)->GetBeacons())
                                                                        : Unit();
}

namespace Detail {
/// Hands a command packet to the unit owner's _Player::ProcessCommandPacket, the way a player's own order goes in
/// (rather than through the game's thunks for the orders). False when the game refuses it.
inline bool SendPacket(const Unit& u, const CommandPacket& packet) {
  _Player* p = _Player::GetInstance(u.GetOwner());
  return p != nullptr && p->ProcessCommandPacket(packet);
}
}  // namespace Detail

/// A Build order with a mission DLL's own numbers, unconverted: the waypoint in map pixels and the site in the
/// game's tiles, as Renegades' OP2EXTRA.DLL IUnit::Build (0x1000112F) sends them. Unit::DoDeploy sends its own (the
/// tile's top-left corner, the site (x-1, y)-(x, y)), and the site's terrain counts in the build time. For a ConVec,
/// a Robo-Miner or a GeoCon.
inline void BuildRaw(Unit u, int px, int py, MapRect site) {
  if (!u.IsLive()) return;
  CommandPacket packet = { CommandType::Build, sizeof(BuildCommand) };
  packet.data.build.numUnits     = 1;
  packet.data.build.unitID[0]    = uint16(u.GetID());
  packet.data.build.numWaypoints = 1;
  Waypoint w = {};
  w.x = uint32(px);
  w.y = uint32(py);
  packet.data.build.waypoint[0]  = w;
  packet.data.build.rect         = site.AsPacked();
  packet.data.build.unknown      = -1;
  Detail::SendPacket(u, packet);
}

/// Move: a Move command packet. A tile off the grid is ignored. TethysAPI's Unit::DoMove calls the game's move thunk
/// directly, which crashes the pathfinder on a unit made this tick.
inline void Move(Unit u, Location where) {
  if (!u.IsLive() || !OnGrid(where)) return;
  CommandPacket packet = { CommandType::Move, sizeof(MoveCommand) };
  packet.data.move.numUnits     = 1;
  packet.data.move.unitID[0]    = uint16(u.GetID());
  packet.data.move.numWaypoints = 1;
  packet.data.move.waypoint[0]  = where.AsWaypoint();
  Detail::SendPacket(u, packet);
}

/// Attack a unit, or move to where it was when it's gone. The order is issued at once.
inline void Attack(Unit u, Unit target) {
  if (!u.IsLive()) return;
  if (target.IsLive()) u.DoAttack(target);
  else                 Move(u, target.GetLocation());
}
/// Attack the ground.
inline void AttackGround(Unit u, Location where) { if (u.IsLive()) u.DoAttack(where); }

/// Dock: a Dock command packet on the structure's dock tile (a Move packet's layout); TethysAPI's DoDock is a raw
/// thunk. Nothing without a dock tile.
inline void Dock(Unit u, Unit at) {
  const Location d = at.GetDockLocation();
  if (!u.IsLive() || !at.IsValid() || !d) return;
  CommandPacket packet = { CommandType::Dock, sizeof(MoveCommand) };
  packet.data.move.numUnits     = 1;
  packet.data.move.unitID[0]    = uint16(u.GetID());
  packet.data.move.numWaypoints = 1;
  packet.data.move.waypoint[0]  = d.AsWaypoint();
  Detail::SendPacket(u, packet);
}

/// Dump cargo: a DumpCargo command packet (DoSimpleCommand), not TethysAPI's DoDumpCargo thunk.
inline void DumpCargo(Unit u) { if (u.IsLive()) u.DoSimpleCommand(CommandType::DumpCargo); }

/// A factory's bay (0-5) onto the vehicle on its dock. Refused without a kit or a vehicle on the dock. A
/// TransferCargo packet, not TethysAPI's DoTransferCargo thunk.
inline void TransferCargo(Unit factory, int bay0) {
  if (!factory.IsLive() || !factory.IsFactory() || bay0 < 0 || bay0 > 5) return;
  if (factory.GetFactoryCargo(bay0).unitType == MapID::None || !factory.GetUnitOnDock().IsLive()) return;
  CommandPacket packet = { CommandType::TransferCargo, sizeof(TransferCargoCommand) };
  packet.data.transferCargo.unitID  = uint16(factory.GetID());
  packet.data.transferCargo.bay     = uint16(bay0);
  packet.data.transferCargo.unknown = 0;
  Detail::SendPacket(factory, packet);
}

/// A truck's mining route: a CargoRoute packet (TethysAPI's DoMiningRoute puts the unit id in numUnits). Three
/// waypoints, mine dock, smelter dock, mine dock; 0 is the mine, 1 the smelter.
inline void MiningRoute(Unit truck, Unit mine, Unit smelter) {
  if (!truck.IsLive() || !mine.IsLive() || !smelter.IsLive()) return;
  CommandPacket packet = { CommandType::CargoRoute, sizeof(CargoRouteCommand) };
  packet.data.cargoRoute.numUnits             = 1;
  packet.data.cargoRoute.unitID[0]            = uint16(truck.GetID());
  packet.data.cargoRoute.numWaypoints         = 3;
  packet.data.cargoRoute.waypoint[0]          = mine.GetDockLocation().AsWaypoint();
  packet.data.cargoRoute.waypoint[1]          = smelter.GetDockLocation().AsWaypoint();
  packet.data.cargoRoute.waypoint[2]          = mine.GetDockLocation().AsWaypoint();
  packet.data.cargoRoute.mineWaypointIndex    = 0;
  packet.data.cargoRoute.smelterWaypointIndex = 1;
  packet.data.cargoRoute.mineUnitId           = uint16(mine.GetID());
  packet.data.cargoRoute.smelterUnitId        = uint16(smelter.GetID());
  Detail::SendPacket(truck, packet);
}

/// Headlights on or off.
inline void SetLights(Unit u, bool on) { if (u.IsLive()) u.DoSetLights(on); }
/// op2extra's SetOffensive, the MoFlagOffensive bit.
inline void SetOffensive(Unit u, bool on) { if (u.IsLive()) u.SetFlag(MoFlagOffensive, on); }
/// EMP a unit for `ticks`: -1 (or more than 65535) the longest the game's 16-bit timer holds, 0 ends it.
inline void SetEMP(Unit u, int ticks) { if (u.IsLive()) u.SetEMPed((ticks < 0 || ticks > 0xFFFF) ? 0xFFFF : ticks); }
/// A ConVec's structure kit, with its topping (a Guard Post's weapon).
inline void SetKit(Unit u, MapID kit, MapID topping = MapID::None) {
  if (u.IsLive()) u.SetCargo(kit, WeaponFor(kit, topping));
}
/// A Cargo Truck's load (1000 by default). No IsLive check, unlike the setters around it.
inline void SetTruckCargo(Unit u, CargoType cargo, int amount = 1000) { u.SetCargo(cargo, amount); }
/// A factory bay's kit: bay 0-5; `extra` (a Guard Post kit's weapon) goes through
/// WeaponFor.
inline void SetFactoryCargo(Unit u, int bay0, MapID kit, MapID extra = MapID::None) {
  if (u.IsLive()) u.SetFactoryCargo(bay0, kit, WeaponFor(kit, extra));
}
/// The game's Unit::PutInGarage (0x476160), bay 0-5, `dock` the Garage's dock tile. Called by address (a __thiscall
/// on the Unit: bay, x, y); any other bay does nothing.
inline void PutInGarage(Unit u, int bay0, Location dock) {
  if (!u.IsLive() || bay0 < 0 || bay0 > 5) return;
  using Fn = void(__thiscall*)(Unit*, int, int, int);
  reinterpret_cast<Fn>(0x476160)(&u, bay0, dock.x, dock.y);
}
/// Hit points (max hp less damage, 0 for a dead unit) and max hit points.
inline int HP(const Unit& u)    { return u.IsLive() ? u.GetMaxHitpoints() - u.GetDamage() : 0; }
inline int MaxHP(const Unit& u) { return u.GetMaxHitpoints(); }
/// The unit is alive.
inline bool Alive(const Unit& u) { return u.IsLive(); }
/// The unit's current command, as the game's CommandType number.
inline int Command(const Unit& u) { return int(u.GetCommand()); }

// =====================================================================================================================
// Players' units
// =====================================================================================================================

/// A short list of units, filled by the queries below (not for the saved state: it's built and used in one call).
/// A fixed array, so filling it allocates nothing.
struct UnitList {
  static constexpr int Max = 2048;   // the most it holds; Add drops the rest
  int  n = 0;                        // how many are in it
  Unit u[Max];                       // the units, in the query's order
  /// Appends a unit, or drops it when the list is full.
  void Add(Unit x) { if (n < Max) u[n++] = x; }
  /// The i-th unit, 0-based (no bounds check).
  Unit operator[](int i) const { return u[i]; }
  /// The first unit, or an invalid Unit when the list is empty.
  Unit First() const { return (n > 0) ? u[0] : Unit(); }
  /// The count, and begin/end for range-for.
  int  size() const { return n; }
  const Unit* begin() const { return u; }
  const Unit* end()   const { return u + n; }
};

/// A player's structures of a type, in PlayerBuildingEnum's order. MapID::Any for all.
inline void Buildings(int player0, MapID type, UnitList& out) {
  out.n = 0;
  for (Unit u : PlayerBuildingEnum(player0, type)) out.Add(u);
}
/// A player's first structure of a type, or an invalid Unit: the first one PlayerBuildingEnum gives, without a list.
inline Unit FirstBuilding(int player0, MapID type) {
  for (Unit u : PlayerBuildingEnum(player0, type)) return u;
  return Unit();
}
/// A player's units of a type: the vehicles (PlayerVehicleEnum), then the buildings.
inline void Units(int player0, MapID type, UnitList& out) {
  out.n = 0;
  for (Unit u : PlayerVehicleEnum(player0, type))  out.Add(u);
  for (Unit u : PlayerBuildingEnum(player0, type)) out.Add(u);
}
/// How many units of a type a player has: buildings and vehicles counted by enumeration (not the player's own
/// counters).
inline int UnitCount(int player0, MapID type) {
  int c = 0;
  for (Unit u : PlayerBuildingEnum(player0, type)) { (void)u; ++c; }
  for (Unit u : PlayerVehicleEnum(player0, type))  { (void)u; ++c; }
  return c;
}

/// Every player's units in the rectangle, in InRectEnumerator's order.
inline void UnitsInRect(const MapRect& r, UnitList& out) {
  out.n = 0;
  for (Unit u : InRectEnumerator(r)) out.Add(u);
}
/// Whether any of the player's units is in the rectangle (for the missions' area events).
inline bool PlayerInRect(int player0, const MapRect& r) {
  for (Unit u : InRectEnumerator(r)) if (u.GetOwner() == player0) return true;
  return false;
}

/// A group's units, in the group's own order. Empty for a negative id or a group the game
/// doesn't have.
inline void GroupUnits(int groupId, UnitList& out) {
  out.n = 0;
  if (groupId < 0) return;
  ScGroup g(groupId);
  if (g.GetImpl() == nullptr) return;
  for (Unit u : g) out.Add(u);
}
/// A group's unit count, the game's own (ScGroup::TotalUnitCount); 0 for a negative id.
inline int GroupCount(int groupId) { return (groupId >= 0) ? ScGroup(groupId).TotalUnitCount() : 0; }
/// The group's first live unit of the type, whatever its weapon.
inline Unit GroupFirstOfType(int groupId, MapID type) {
  if (groupId < 0) return Unit();
  ScGroup g(groupId);
  if (g.GetImpl() == nullptr) return Unit();
  for (Unit u : g) if (u.IsLive() && u.GetType() == type) return u;
  return Unit();
}
/// The group's first unit of the type and weapon: the game's own lookup (ScGroup::GetFirstOfType), weapon through
/// WeaponFor; an invalid Unit unless the one found is alive.
inline Unit GroupFirstOfType(int groupId, MapID type, MapID weapon) {
  if (groupId < 0) return Unit();
  ScGroup g(groupId);
  if (g.GetImpl() == nullptr) return Unit();
  const Unit u = g.GetFirstOfType(type, WeaponFor(type, weapon));
  return u.IsLive() ? u : Unit();
}

// =====================================================================================================================
// Groups: ids in the saved state, wrappers made where they're used
// =====================================================================================================================

/// A new fight, building or mining group for the player (0-based), as its id. Groups are numbered in the order
/// they're made, so the order the missions make them in matters.
inline int NewFightGroup(int player0)    { return CreateFightGroup(_Player(player0)).GetID(); }
inline int NewBuildingGroup(int player0) { return CreateBuildingGroup(_Player(player0)).GetID(); }
inline int NewMiningGroup(int player0)   { return CreateMiningGroup(_Player(player0)).GetID(); }

/// A fight group's patrol: up to 8 waypoints. The game keeps the route's pointer, so the waypoints are held for the
/// DLL's life. Unused slots are (-1, -1); `first` is the route's first field. A pool of 256 is reused: the 257th
/// route overwrites the first.
inline void SetPatrol(int fightGroupId, const Location* points, int count, int first = 0) {
  // A route and its eight waypoints, which the route points at.
  struct Held { Location w[8]; PatrolRoute route; };
  static Held pool[256];
  static int used = 0;
  Held& h = pool[used % 256];
  ++used;
  for (int i = 0; i < 8; ++i) h.w[i] = (i < count) ? points[i] : Location(-1, -1);
  h.route.field_00   = first;
  h.route.pWaypoints = h.w;
  FightGroup(fightGroupId).SetPatrolMode(h.route);
}

// =====================================================================================================================
// Map
// =====================================================================================================================

/// A tile's cell type or tile index: DLL tiles, ignored off the grid. InitialSetTile sets a tile as the map loads
/// (a setup's own map edits), SetTile one during the game.
inline void SetCellType(Location l, int type) { if (OnGrid(l)) GameMap::SetCellType(l, CellType(type)); }
inline void SetTile(Location l, int index)    { if (OnGrid(l)) GameMap::SetTile(l, index); }
inline void InitialSetTile(Location l, int index) { if (OnGrid(l)) GameMap::InitialSetTile(l, index); }
/// A DLL tile's tile index (no grid check).
inline int  GetTile(Location l) { return GameMap::GetTile(l); }
/// A status-bar tile's cell type (wrapped).
inline int  CellTypeAt(int sx, int sy) { return int(GameMap::GetCellType(GameMap::At(sx, sy))); }
/// Lava possible (or not) on every tile of the DLL rectangle, corners included.
inline void SetLavaPossible(const MapRect& r, bool on = true) {
  for (int y = r.y1; y <= r.y2; ++y)
    for (int x = r.x1; x <= r.x2; ++x)
      GameMap::SetLavaPossible(Location(x, y), on ? 1 : 0);
}
/// A random tile in the rectangle: the game's own MAP_RECT::RandPt (0x475CC0), as a DLL tile, so its draws from the
/// game's random numbers go as the original DLL's do. Called by address: a __thiscall on the rectangle
/// that writes its result through a pointer on the stack (`ret 4`). TethysAPI's MapRect::RandomPoint thunk reads
/// that result back wrong.
inline Location RandPoint(const MapRect& r) {
  Location p;
  using RandPt = Location*(__thiscall*)(const MapRect*, Location*);
  reinterpret_cast<RandPt>(0x475CC0)(&r, &p);
  return p;
}
/// The game's synchronized random numbers, 0 to n - 1. A negative n gives 0 without drawing.
inline int Rand(int n) { return (n < 0) ? 0 : Game::GetRand(n); }

/// A mining beacon, fumarole or magma vent on a DLL tile. Random yield or variant draw
/// from the game's random numbers.
inline Unit Beacon(Location at, MineType type, OreYield yield = OreYield::Random,
                   OreVariant variant = OreVariant::Random) {
  return Game::CreateMine(at, type, yield, variant);
}

// =====================================================================================================================
// Triggers, victory and failure
// =====================================================================================================================

/// The trigger function a trigger without its own names: an exported no-op, so the game resolves it.
constexpr const char* NoTrigger = "RenNoTrigger";

/// A set trigger: the game's CreateSetTrigger with the triggers' ids, which is what the game reads (TethysAPI's
/// template passes the Trigger objects themselves). The game's function at 0x4794E0 is
/// cdecl: enabled, one-shot, the trigger count, how many must fire, the callback's name, then the ids.
template <typename... Ts>
Trigger SetTrigger(const char* fn, int needed, bool oneShot, bool enabled, Ts... triggers) {
  return OP2Thunk<0x4794E0, Trigger CDECL(ibool, ibool, int, int, const char*, ...)>(
    enabled, oneShot, int(sizeof...(Ts)), needed, fn, triggers.GetID()...);
}

/// What a mission keeps of its objectives, for the play log and the carry-over: each victory condition with its text,
/// and each failure condition with its label; logged once when it fires for the human player (player 0).
/// Plain data, so it goes in a mission's saved state; zero it before use.
struct Objectives {
  static constexpr int Max = 32;   // the most it keeps; Add ignores the rest
  /// One condition: `id` the victory or failure trigger's id (-1 once forgotten), `victory` 1 for a victory
  /// condition, 0 for a failure, `logged` 1 once its line is in the log, `text` its objective text or label.
  struct Entry { int id; int victory; int logged; char text[120]; };
  Entry e[Max];                    // the conditions, in the order they're made
  int   n;                         // how many of e[] are in use

  /// Keeps a condition the game has just made (the text is copied, cut at 119 characters).
  void Add(Trigger t, bool victory, const char* text) {
    if (n >= Max) return;
    Entry& x = e[n++];
    x.id = t.GetID();
    x.victory = victory ? 1 : 0;
    x.logged = 0;
    std::snprintf(x.text, sizeof(x.text), "%s", text ? text : "?");
  }
  /// Writes a line for each objective met and each failure that fired since the last call.
  void Poll() {
    for (int i = 0; i < n; ++i) {
      Entry& x = e[i];
      if (x.logged) continue;
      Trigger t(x.id);
      if (t.IsValid() && t.GetImpl() != nullptr && t.HasFired(0)) {
        x.logged = 1;
        Log("%s: %s (mark %d)", x.victory ? "Objective met" : "Failure", x.text, Game::Tick() / 100);
      }
    }
  }
  /// Every victory condition still standing has fired for player 0, and there is one. A trigger the game no longer
  /// has counts as gone.
  bool AllWon() {
    bool any = false;
    for (int i = 0; i < n; ++i) {
      if (!e[i].victory) continue;
      Trigger t(e[i].id);
      if (!t.IsValid() || t.GetImpl() == nullptr) continue;
      if (!t.HasFired(0)) return false;
      any = true;
    }
    return any;
  }
  /// The objective made off a victory condition later removed: forget it, so AllWon no longer counts it.
  void Forget(int id) { for (int i = 0; i < n; ++i) if (e[i].id == id) e[i].id = -1; }
};

/// A victory condition with its objective text. The game keeps the text's pointer: pass a string that lives on
/// (a literal, or one kept in static storage). Kept in `o` for the log and AllWon.
inline Trigger Victory(Objectives& o, Trigger t, const char* text, bool oneShot = false, bool enabled = true) {
  Trigger v = CreateVictoryCondition(t, text, oneShot, enabled);
  o.Add(v, true, text);
  return v;
}
/// A failure condition: the label is only for the log; the game shows no text for a failure.
inline Trigger Failure(Objectives& o, Trigger t, const char* label, bool enabled = true) {
  Trigger f = CreateFailureCondition(t, enabled);
  o.Add(f, false, label);
  return f;
}

/// Text that has to outlive the call (an objective made from a format), kept for the DLL's life. printf-style, cut
/// at 159 characters; a pool of 64 is reused, so the 65th call overwrites the first.
inline const char* KeepText(const char* fmt, ...) {
  static char pool[64][160];
  static int used = 0;
  char* s = pool[used++ % 64];
  va_list args;
  va_start(args, fmt);
  std::vsnprintf(s, 160, fmt, args);
  va_end(args);
  return s;
}

// =====================================================================================================================
// The scheduler (after / every / when / at), for q01 and the missions' own watches
// =====================================================================================================================
//
// Once per AIProc: the timers in order, each due one run (a repeating one due again `every` later); then the
// conditions in order, each true one run once and dropped. Whatever a callback makes during the pump waits in a
// buffer, merged in after both loops. Callbacks are numbers (fn, arg) the mission's dispatchers run.
//
// The order matters: entries run in the order they were made, so the order a mission makes them in counts. A
// timer or condition made during a pump first runs on the next pump at the earliest (it isn't in the lists the pump
// walks); a timer made by a condition's callback is merged in the same tick, so it can be due on the next one.

/// Timers and conditions in plain data: a mission keeps it in its saved state. Zero it before use.
struct Scheduler {
  static constexpr int MaxTimers = 512;   // the most timers (more are dropped silently)
  static constexpr int MaxWhens  = 256;   // the most conditions (more are dropped silently)

  /// A timer: runs fn(arg) once the tick reaches `at`; `every` > 0 repeats it that many ticks later (0 for once).
  /// `cancelled` set by Cancel; `id` its handle.
  struct Timer { int at; int every; int fn; int arg; int cancelled; int id; };
  /// A condition: runs fn(fnArg) once, the first pump where pred(predArg) is true. `skip` 1 makes the first check
  /// read false without calling pred. `id` its handle (a condition can't be cancelled).
  struct When  { int pred; int predArg; int fn; int fnArg; int skip; int id; };

  Timer timers[MaxTimers];   int nTimers;      // the timers, in the order they were made
  When  whens[MaxWhens];     int nWhens;       // the conditions, in the order they were made
  Timer addTimers[MaxTimers]; int nAddTimers;  // timers made during a pump, merged in when it ends
  When  addWhens[MaxWhens];  int nAddWhens;    // conditions made during a pump, merged in when it ends
  int   pumping;                               // 1 while Pump runs: new entries go to the buffers
  int   nextId;                                // the last id handed out (ids start at 1)

  /// Runs fn(arg) once, `ticks` from now; returns the timer's id (for Cancel).
  int After(int ticks, int fn, int arg = 0) { return Push(Game::Tick() + ticks, 0, fn, arg); }
  /// An After for the ticks left until `tick` (a past tick is due on the next pump).
  int At(int tick, int fn, int arg = 0) { return After(tick - Game::Tick(), fn, arg); }
  /// First due `ticks` from now, then every `ticks` after the tick it was due (not after it ran).
  int Every(int ticks, int fn, int arg = 0) { return Push(Game::Tick() + ticks, ticks, fn, arg); }
  /// Runs fn(fnArg) once pred(predArg) holds. `skipFirst`: the pred reads false on its first check (q01's events).
  /// Named When_ because When is the struct. Returns the condition's id.
  int When_(int pred, int predArg, int fn, int fnArg, bool skipFirst = false) {
    When w = { pred, predArg, fn, fnArg, skipFirst ? 1 : 0, ++nextId };
    if (pumping) { if (nAddWhens < MaxWhens) addWhens[nAddWhens++] = w; }
    else         { if (nWhens < MaxWhens)    whens[nWhens++] = w; }
    return w.id;
  }
  /// The timer with this id won't run again, whether it's in the list or still buffered.
  void Cancel(int id) {
    for (int i = 0; i < nTimers; ++i)    if (timers[i].id == id)    timers[i].cancelled = 1;
    for (int i = 0; i < nAddTimers; ++i) if (addTimers[i].id == id) addTimers[i].cancelled = 1;
  }

  /// The mission's dispatcher: runs callback number `fn` with its argument.
  using RunFn  = void (*)(int fn, int arg);
  /// The mission's condition tester: whether condition number `pred` holds for its argument.
  using TestFn = bool (*)(int pred, int arg);

  /// The pump, once per AIProc. Every timer is visited against the same `now`, so a timer due this tick runs
  /// this tick whatever the callbacks before it do.
  void Pump(RunFn run, TestFn test) {
    const int now = Game::Tick();
    pumping = 1;
    // The timers, compacted in place: `keep` counts the ones that stay (never ahead of i, so nothing is overwritten
    // before it's read). A cancelled one is dropped.
    int keep = 0;
    for (int i = 0; i < nTimers; ++i) {
      Timer e = timers[i];
      if (e.cancelled) continue;
      if (now >= e.at) {
        run(e.fn, e.arg);
        // A Cancel from inside the callback marks timers[i], not this copy.
        if (timers[i].cancelled) e.cancelled = 1;
        if (e.every && !e.cancelled) { e.at += e.every; timers[keep++] = e; }
      } else {
        timers[keep++] = e;
      }
    }
    nTimers = keep;

    // The conditions, in order: a true one runs and is dropped, the rest stay.
    int wkeep = 0;
    for (int i = 0; i < nWhens; ++i) {
      When w = whens[i];
      bool fired;
      if (w.skip) { w.skip = 0; fired = false; }
      else fired = test(w.pred, w.predArg);
      if (fired) run(w.fn, w.fnArg);
      else whens[wkeep++] = w;
    }
    nWhens = wkeep;

    // What the callbacks made, appended after the survivors, timers then conditions.
    for (int i = 0; i < nAddTimers; ++i) if (nTimers < MaxTimers) timers[nTimers++] = addTimers[i];
    for (int i = 0; i < nAddWhens; ++i)  if (nWhens < MaxWhens)  whens[nWhens++] = addWhens[i];
    nAddTimers = nAddWhens = 0;
    pumping = 0;
  }

private:
  // A new timer: into the list, or into the buffer during a pump. Returns its id.
  int Push(int at, int every, int fn, int arg) {
    Timer t = { at, every, fn, arg, 0, ++nextId };
    if (pumping) { if (nAddTimers < MaxTimers) addTimers[nAddTimers++] = t; }
    else         { if (nTimers < MaxTimers)    timers[nTimers++] = t; }
    return t.id;
  }
};

// =====================================================================================================================
// The DLL's own event runner (q02-q04; ../findings/decompile/mission-framework.md)
// =====================================================================================================================
//
// Every pass goes from the newest event to the oldest; an event made during a pass, or since
// the last one, is skipped by the pass that first visits it (its "new" mark cleared then), so it first runs on the
// pass after; a one-shot event goes once it fires. A time event is due min + GetRand(max - min) ticks after it's
// made (exactly min when they're equal); a repeating one is due that long again after each run, drawn after its
// callback. Up to 512 events ("Maximum number of events reached!").
//
// Events are found by their id (Find): the list is compacted after each pass, so an index doesn't last.

/// One event of the DLL's runner: plain data, so it goes in the saved state.
struct Event {
  int id;          // unique, never reused
  int kind;        // the mission's own kind number; Events::Time for a time event
  int fn;          // the callback, the mission's own number
  int oneShot;     // 1: the event goes (dead) when it fires, before its callback runs
  int active;      // q03's events can be made inactive
  int skip;        // the "new" mark: the next pass skips the event and clears it
  int dead;        // cancelled or fired one-shot: dropped when the pass ends
  int value;       // passed to fn when the test gives none (q03's e.value)
  // Time events: `due` the tick it fires, `last` the tick of its last visit (it fires once when a visit finds it
  // newly due), `min` and `max` the delay's range.
  int due, last, min, max;
  int a[8];        // the mission's own arguments (players, tiles, groups, counts, ...)
};

/// The DLL's event list and runner, in plain data for the saved state.
struct Events {
  static constexpr int Max  = 512;   // the DLL's limit
  static constexpr int Time = -1;    // Event::kind of a time event

  Event ev[Max];   // the events, oldest first
  int   n;         // how many of ev[] are in use
  int   nextId;    // the last id handed out (ids start at 1)

  /// A new event (skip set), or nullptr when the list is full. The pointer lasts until the end of the
  /// current pass (Run compacts the list); keep the id.
  Event* Add(int kind, int fn, bool oneShot, int value = 0) {
    if (n >= Max) { Log("Maximum number of events reached!"); return nullptr; }
    Event& e = ev[n++];
    std::memset(&e, 0, sizeof(e));
    e.id = ++nextId;
    e.kind = kind;
    e.fn = fn;
    e.oneShot = oneShot ? 1 : 0;
    e.active = 1;
    e.skip = 1;
    e.value = value;
    return &e;
  }

  /// A time event's delay. No draw from the game's random numbers when min equals max.
  static int Draw(int min, int max) { return (min == max) ? min : min + Game::GetRand(max - min); }

  /// A new time event: the draw comes now, as the DLL's event maker draws it.
  Event* AddTime(bool oneShot, int min, int max, int fn, int value = 0) {
    const int now = Game::Tick();
    const int due = now + Draw(min, max);   // drawn before the list is checked, so a full list still draws
    Event* e = Add(Time, fn, oneShot, value);
    if (e == nullptr) return nullptr;
    e->last = now;
    e->due  = due;
    e->min  = min;
    e->max  = max;
    return e;
  }

  /// The live or dead-this-pass event with this id, or nullptr (also for id 0, "no event").
  Event* Find(int id) {
    if (id <= 0) return nullptr;
    for (int i = 0; i < n; ++i) if (ev[i].id == id) return &ev[i];
    return nullptr;
  }
  /// Cancels an event: marked dead, so it doesn't run again; it leaves the list when the pass ends.
  void Cancel(int id) { if (Event* e = Find(id)) e->dead = 1; }

  /// The mission's callback for a firing event: a one-shot event goes, then the callback runs.
  using FireFn = void (*)(Event& e, int value);
  /// A condition event's test: true (and *value set when it found one) to fire.
  using TestFn = bool (*)(Event& e, int* value);

  /// Once per AIProc: one pass, newest event first (as the DLL's runner walks its list), then the dead
  /// ones dropped. The order matters: a callback that changes what an older event tests is seen in the same pass.
  void Run(FireFn fire, TestFn test) {
    const int count = n;   // events added during the pass aren't visited by it
    for (int i = count - 1; i >= 0; --i) {
      // ev[i] stays put during the pass: Add only appends, and nothing is removed before the pass ends.
      if (ev[i].active && !ev[i].skip && !ev[i].dead) RunOne(i, fire, test);
      // The "new" mark goes on the first visit, run or not, so a new event first runs on the next pass.
      ev[i].skip = 0;
    }
    // Drop the dead ones, keeping the others' order.
    int keep = 0;
    for (int i = 0; i < n; ++i) if (!ev[i].dead) { if (keep != i) ev[keep] = ev[i]; ++keep; }
    n = keep;
  }

private:
  // One visit. A time event fires when this visit is the first at or after its due tick, then draws its next delay
  // (after the callback, so the callback's own draws come first). A condition event fires when its test is true.
  void RunOne(int i, FireFn fire, TestFn test) {
    if (ev[i].kind == Time) {
      const int t = Game::Tick();
      if (t >= ev[i].due && ev[i].last < ev[i].due) {
        Fire(i, fire, ev[i].value);
        if (ev[i].dead) return;
        ev[i].due += Draw(ev[i].min, ev[i].max);
      }
      ev[i].last = t;
    } else {
      int value = ev[i].value;
      if (test(ev[i], &value)) Fire(i, fire, value);
    }
  }
  // Fires an event: a one-shot event is marked dead first, so its callback can't make it run again.
  void Fire(int i, FireFn fire, int value) {
    if (ev[i].oneShot) ev[i].dead = 1;
    fire(ev[i], value);      // the callback may add events: they're appended, so ev[i] stays put
  }
};

/// The game's end reason now (0 while it runs; 3 won, 4 lost): GameImpl's gameTermReasons_, 0 before the game
/// exists.
inline int EndReason() {
  auto* impl = GameImpl::GetInstance();
  return impl ? int(impl->gameTermReasons_) : 0;
}

/// A tech id the loaded tree has: the game crashes on one it hasn't.
inline bool IsValidTech(int techId) { return Research::GetInstance()->GetTechNum(techId) >= 0; }
/// Marks a tech researched for a player: refused, with a log line, for a tech the tree hasn't.
inline void MarkResearch(int player0, int techId) {
  if (!IsValidTech(techId)) { Log("mark_research: tech %d isn't in this tech tree", techId); return; }
  Player[player0].MarkResearchComplete(techId);
}
/// The player has the tech: false for a tech the tree hasn't.
inline bool HasTech(int player0, int techId) { return IsValidTech(techId) && Player[player0].HasTechnology(techId); }

/// Player 1's difficulty: 0 Easy, 1 Normal, 2 Hard; Normal for anything else.
inline int Difficulty() {
  const int d = int(Player[0].GetDifficulty());
  return (d >= 0 && d <= 2) ? d : 1;
}
/// The difficulty's name, for the log.
inline const char* DifficultyName(int d) { return d == 0 ? "Easy" : d == 2 ? "Hard" : "Normal"; }

// ---------------------------------------------------------------------------------------------------------------
// Small helpers more than one mission uses
// ---------------------------------------------------------------------------------------------------------------

/// A DLL rectangle given to the game as it is, as the DLL's MAP_RECT is: not clamped, and not wrapped onto the map.
inline MapRect LR(int x1, int y1, int x2, int y2) { return MapRect(x1, y1, x2, y2); }
/// A status-bar rectangle: each corner through GameMap::At, then put in order.
inline MapRect StatusRect(int x1, int y1, int x2, int y2) {
  const Location a = GameMap::At(x2, y2), b = GameMap::At(x1, y1);
  return MapRect((std::min)(a.x, b.x), (std::min)(a.y, b.y), (std::max)(a.x, b.x), (std::max)(a.y, b.y));
}

/// One unit on exactly that tile, lights on. dir: 0 East, clockwise to 7 North-East.
inline Unit MakeAt(MapID type, int player0, Location at, int dir = 0, MapID weapon = MapID::None) {
  return Make(type, player0, at, dir, weapon);
}
/// The game's exported Unit::IsBusy (0x475E60), called by address: whether the unit is busy with an order. False for
/// an invalid Unit.
inline bool Busy(const Unit& u) {
  if (!u.IsValid()) return false;
  using Fn = int(__thiscall*)(const Unit*);
  return reinterpret_cast<Fn>(0x475E60)(&u) != 0;
}
/// The game's Unit::IsLive on a kept unit's id, as the DLLs call it on their slots. The game's
/// Unit::IsLive (0x475DD0) sets the Unit it's called on to id 0 when the unit is dead (0x475E0D), so each kept unit
/// the DLL checks clears itself the first time it's checked after it dies, and the DLL's later `id > 0` tests and the
/// game's reuse of the id see that.
inline bool KeptLive(int& id) {
  if (id != 0 && Unit(id).IsLive()) return true;
  id = 0;
  return false;
}
/// The kept unit lives and, when a type is given, is still of that type. The game reuses a dead
/// unit's id, so a kept id can come to name another unit (findings/CRASH-LEADS.md 12).
inline bool AliveAs(int id, MapID type = MapID::None) {
  if (id == 0) return false;
  const Unit u(id);
  return u.IsLive() && (type == MapID::None || u.GetType() == type);
}
/// The ConVec stands at a Structure Factory's dock: the first unit the game's LocationEnumerator
/// gives on the tile one up and one left of the ConVec for Eden, two right for the others, is a Structure Factory.
/// The enumerator finds a structure on any tile of its footprint, not only on its own tile.
inline bool OnFactoryDock(const Unit& v) {
  const Location at = v.GetLocation();
  const Location tile(at.x + (Player[v.GetOwner()].IsEden() ? -1 : 2), at.y - 1);
  for (Unit u : LocationEnumerator(tile)) return u.GetType() == MapID::StructureFactory;
  return false;
}
/// How many working structures of a type a player has: those not Idle (command 0x12), being built
/// (Develop, 0x21) or being taken down (UnDevelop, 0x22).
inline int Operational(int player0, MapID type) {
  int n = 0;
  for (Unit b : PlayerBuildingEnum(player0, type)) {
    const int c = Command(b);
    if (c != 0x12 && c != 0x21 && c != 0x22) ++n;
  }
  return n;
}

// Group calls by id: a group id < 0 is "no group", and the call does nothing.
/// The id names a group that still exists.
inline bool GroupValid(int g) { return g >= 0 && ScGroup(g).GetImpl() != nullptr; }
/// The game's TakeUnit, skipped for a bad group or unit.
inline void GroupTake(int g, Unit u) { if (g >= 0 && u.IsValid()) ScGroup(g).TakeUnit(u); }
/// A structure the building group builds, and rebuilds when it's lost; the weapon goes through WeaponFor.
inline void RecordBuildingAt(int g, Location at, MapID type, MapID weapon = MapID::None) {
  BuildingGroup(g).RecordBuilding(at, type, WeaponFor(type, weapon));
}
/// The building group g's factory builds for `target`. Each record
/// counts: recording a group twice weights the factory's choice.
inline void Reinforce(int g, int target, int priority) {
  if (target >= 0) BuildingGroup(g).RecordVehReinforceGroup(ScGroup(target), priority);
}
/// Takes one such record off.
inline void Unrecord(int g, int target) { if (target >= 0) BuildingGroup(g).UnRecordVehGroup(ScGroup(target)); }

}  // namespace Ren

/// A mission's GetSaveRegions: the game saves and loads `state` as raw bytes, so it holds plain data only (ids, not
/// pointers), and a saved game loads back whatever the DLL's load address.
#define REN_SAVE_REGIONS(state)                          \
  MISSION_API void GetSaveRegions(SaveRegion* pSave) {   \
    pSave->pData = &(state);                             \
    pSave->size  = sizeof(state);                        \
  }

// The no-op trigger function every trigger without its own names (Ren::NoTrigger). Exported by name: the game
// looks a trigger's function up in the mission DLL, also when it loads a saved game.
MISSION_API void RenNoTrigger() { }
