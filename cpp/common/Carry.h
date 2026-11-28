// Carry.h - the carry-over file of the C++ Renegades missions: the campaign store, <mission folder>\<name>.carry.
//
// What a won mission leaves for the next one, in a JSON file: Json and LoadCarry read one, JsonWriter and SaveCarry
// write one, and CarryOver / SaveCarryOver are the writer q01-q03 share. Each mission's reader, which rebuilds its
// own start from the file, stays in the mission. None of it touches the saved game: a Json is built and used within
// one call.
//
// It uses Renegades.h's helpers (Log, MissionDir, the unit queries, NameOf), so it comes after it; like Renegades.h it goes in one
// translation unit per DLL.
#pragma once

#include "Renegades.h"

#include <algorithm>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace Ren {

// =====================================================================================================================
// The carry-over file (the campaign store): <mission folder>\<name>.carry, JSON
// =====================================================================================================================
//
// The file's format: {"format":"op2lua-carry","version":1,"data":...}. The Renegades loader reads it too, to see
// the win.

/// A JSON value read from a carry-over file, for reading only. Not for the saved state (it holds strings and
/// vectors).
struct Json {
  /// What the value is. Int and Float are kept apart: some values count only as integers.
  enum Type { Null, Bool, Int, Float, String, Array, Object } type = Null;
  bool        b = false;                             // Bool
  long long   i = 0;                                 // Int
  double      f = 0;                                 // Float
  std::string s;                                     // String
  std::vector<Json> items;                           // Array
  std::vector<std::pair<std::string, Json>> fields;  // Object, in the file's order

  /// A missing key or an explicit null.
  bool IsNull()   const { return type == Null; }
  bool IsNumber() const { return type == Int || type == Float; }
  /// The number as an integer (a float truncated), or `dflt` for anything else. The underscore keeps it apart
  /// from the Int enumerator.
  long long Int_(long long dflt = 0) const { return type == Int ? i : type == Float ? (long long)f : dflt; }
  int  AsInt(int dflt = 0) const { return int(Int_(dflt)); }
  /// The boolean, or `dflt` for anything else (a number or string isn't true).
  bool AsBool(bool dflt = false) const { return type == Bool ? b : dflt; }
  /// The string (valid while this Json lives), or `dflt` for anything else.
  const char* AsStr(const char* dflt = nullptr) const { return type == String ? s.c_str() : dflt; }
  /// An Array's items or an Object's fields; 0 for anything else.
  size_t size() const { return type == Array ? items.size() : type == Object ? fields.size() : 0; }

  /// An Object's field (null when missing). An Object's integer keys are strings ("1").
  const Json& operator[](const char* key) const {
    static const Json none;
    if (type != Object) return none;
    for (const auto& kv : fields) if (kv.first == key) return kv.second;
    return none;
  }
  /// The item at a 1-based index: an Array's item, or an Object's integer key.
  const Json& At(int index1) const {
    static const Json none;
    if (type == Array) return (index1 >= 1 && size_t(index1) <= items.size()) ? items[index1 - 1] : none;
    if (type == Object) { char k[24]; std::snprintf(k, sizeof(k), "%d", index1); return (*this)[k]; }
    return none;
  }
  /// A list's length: an Array's size, or for an Object the keys "1", "2", ... counted until the first missing one.
  int Len() const {
    if (type == Array) return int(items.size());
    if (type == Object) { int k = 0; while (!At(k + 1).IsNull()) ++k; return k; }
    return 0;
  }
};

namespace Detail {
/// A small recursive JSON parser, enough for what SaveCarry writes. It doesn't check
/// numbers strictly, and a \u escape keeps only its low byte (the writers escape only control characters that way).
struct JsonReader {
  const char* p;     // the next character to read
  const char* end;   // one past the text's last character
  bool ok = true;    // false once anything is malformed; the result is then not to be used

  /// Skips JSON whitespace.
  void Space() { while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) ++p; }
  /// Reads the word `w` (true, false, null) if it's next.
  bool Lit(const char* w) {
    const size_t n = std::strlen(w);
    if (size_t(end - p) >= n && std::memcmp(p, w, n) == 0) { p += n; return true; }
    return false;
  }
  /// Reads a string, p on its opening quote; other escapes (\" \\ \/) give the character itself.
  std::string Str() {
    std::string out;
    ++p;  // "
    while (p < end && *p != '"') {
      if (*p == '\\' && p + 1 < end) {
        ++p;
        switch (*p) {
          case 'n': out += '\n'; break;
          case 'r': out += '\r'; break;
          case 't': out += '\t'; break;
          case 'u': {
            if (end - p >= 5) { out += char(std::strtol(std::string(p + 1, 4).c_str(), nullptr, 16)); p += 4; }
            break;
          }
          default: out += *p;
        }
        ++p;
      } else {
        out += *p++;
      }
    }
    if (p < end) ++p; else ok = false;
    return out;
  }
  /// Reads one value into `v`. Nesting deeper than 64 fails, so a bad file can't overflow the stack. A number with
  /// '.', 'e' or 'E' is a Float, any other an Int.
  void Value(Json& v, int depth) {
    Space();
    if (p >= end || depth > 64) { ok = false; return; }
    if (*p == '{') {
      v.type = Json::Object;
      ++p; Space();
      if (p < end && *p == '}') { ++p; return; }
      while (ok) {
        Space();
        if (p >= end || *p != '"') { ok = false; return; }
        std::string k = Str();
        Space();
        if (p >= end || *p != ':') { ok = false; return; }
        ++p;
        v.fields.emplace_back(std::move(k), Json());
        Value(v.fields.back().second, depth + 1);
        Space();
        if (p < end && *p == ',') { ++p; continue; }
        if (p < end && *p == '}') { ++p; return; }
        ok = false;
      }
    } else if (*p == '[') {
      v.type = Json::Array;
      ++p; Space();
      if (p < end && *p == ']') { ++p; return; }
      while (ok) {
        v.items.emplace_back();
        Value(v.items.back(), depth + 1);
        Space();
        if (p < end && *p == ',') { ++p; continue; }
        if (p < end && *p == ']') { ++p; return; }
        ok = false;
      }
    } else if (*p == '"') {
      v.type = Json::String;
      v.s = Str();
    } else if (Lit("true"))  { v.type = Json::Bool; v.b = true; }
    else if (Lit("false"))   { v.type = Json::Bool; v.b = false; }
    else if (Lit("null"))    { v.type = Json::Null; }
    else {
      const char* s = p;
      bool flt = false;
      while (p < end && (std::strchr("+-0123456789.eE", *p) != nullptr)) { if (std::strchr(".eE", *p)) flt = true; ++p; }
      if (p == s) { ok = false; return; }
      const std::string num(s, p);
      if (flt) { v.type = Json::Float; v.f = std::strtod(num.c_str(), nullptr); }
      else     { v.type = Json::Int;   v.i = std::strtoll(num.c_str(), nullptr, 10); }
    }
  }
};
}  // namespace Detail

/// The carry-over file for a name: <mission folder>\<name>.carry.
inline std::string CarryPath(const char* name) { return MissionDir() + "\\" + name + ".carry"; }

/// Reads a carry-over file: its data into `out`; false (and why in the log) without a file or a good one. A good one
/// is one JSON object as the whole text, "format" "op2lua-carry", "version" the integer 1, "data" an object or array.
inline bool LoadCarry(const char* name, Json& out) {
  const std::string path = CarryPath(name);
  std::string text;
  if (FILE* f = std::fopen(path.c_str(), "rb")) {
    char buf[65536];
    size_t n;
    while ((n = std::fread(buf, 1, sizeof(buf), f)) > 0) text.append(buf, n);
    std::fclose(f);
  } else {
    Log("LoadCarry('%s'): no file %s", name, path.c_str());
    return false;
  }
  Json root;
  Detail::JsonReader r{ text.data(), text.data() + text.size() };
  r.Value(root, 0);
  r.Space();
  if (!r.ok || r.p != r.end || root.type != Json::Object) { Log("LoadCarry('%s'): not a campaign file", name); return false; }
  const char* fmt = root["format"].AsStr();
  if (fmt == nullptr || std::strcmp(fmt, "op2lua-carry") != 0) { Log("LoadCarry('%s'): not a campaign file", name); return false; }
  if (root["version"].type != Json::Int || root["version"].i != 1) { Log("LoadCarry('%s'): a newer campaign file version", name); return false; }
  const Json& data = root["data"];
  if (data.type != Json::Object && data.type != Json::Array) { Log("LoadCarry('%s'): the file holds no table", name); return false; }
  out = data;
  Log("LoadCarry('%s'): %u bytes from %s", name, unsigned(text.size()), path.c_str());
  return true;
}

/// The carry-over file's JSON writer: lists as arrays, an object's keys sorted, strings escaped as Esc does. The
/// caller writes the keys of an object in sorted order.
///
/// The order: integer keys first, by value, then string keys by std::string's `<`, which compares bytes, so "kit"
/// comes before "player" and "x" before "y", and an uppercase letter before any lowercase. The order is part of the
/// file's format: get it wrong and the carry-over file differs. No spaces or newlines.
struct JsonWriter {
  std::string out;           // the JSON written so far
  std::vector<bool> first;   // per open container: no item written yet

  /// The comma before an item or key, unless it's the first in its container.
  void Sep() { if (!first.empty()) { if (!first.back()) out += ','; first.back() = false; } }
  /// A quoted string, escaped: \" \\ \n \r \t, other control characters as \u00XX
  /// (lowercase hex), every other byte (UTF-8 included) as it is. '/' isn't escaped.
  void Esc(const char* s) {
    out += '"';
    for (const unsigned char* c = reinterpret_cast<const unsigned char*>(s); *c; ++c) {
      switch (*c) {
        case '"':  out += "\\\""; break;
        case '\\': out += "\\\\"; break;
        case '\n': out += "\\n";  break;
        case '\r': out += "\\r";  break;
        case '\t': out += "\\t";  break;
        default:
          if (*c < 0x20) { char b[8]; std::snprintf(b, sizeof(b), "\\u%04x", *c); out += b; }
          else out += char(*c);
      }
    }
    out += '"';
  }
  /// An object's key; the next value written is its value (so it takes no comma of its own).
  JsonWriter& Key(const char* k) { Sep(); Esc(k); out += ':'; pendingKey = true; return *this; }
  /// Opens and closes an object or an array. Each call returns the writer, so calls chain.
  JsonWriter& BeginObject() { Item(); out += '{'; first.push_back(true); return *this; }
  JsonWriter& EndObject()   { out += '}'; first.pop_back(); return *this; }
  JsonWriter& BeginArray()  { Item(); out += '['; first.push_back(true); return *this; }
  JsonWriter& EndArray()    { out += ']'; first.pop_back(); return *this; }
  /// An integer, a boolean, a string. No floats: the carry-over holds none.
  JsonWriter& Int(long long v) { Item(); out += std::to_string(v); return *this; }
  JsonWriter& Bool(bool v)  { Item(); out += v ? "true" : "false"; return *this; }
  JsonWriter& Str(const char* v) { Item(); Esc(v); return *this; }

private:
  bool pendingKey = false;   // a Key was just written: the next value follows its colon
  // Before a value: a comma when it's an array item after the first, none when it's a key's value.
  void Item() {
    if (pendingKey) { pendingKey = false; return; }
    Sep();
  }
};

/// Writes a carry-over file: `dataJson` is the data written by a JsonWriter. The wrapper's keys are in a fixed order
/// (format, version, data), not sorted, with a newline at the end. Written to <file>.tmp and moved over the file, so
/// a failed write leaves the old one (without MOVEFILE_WRITE_THROUGH).
inline bool SaveCarry(const char* name, const std::string& dataJson) {
  const std::string text = std::string("{\"format\":\"op2lua-carry\",\"version\":1,\"data\":") + dataJson + "}\n";
  const std::string path = CarryPath(name);
  const std::string tmp = path + ".tmp";
  FILE* f = std::fopen(tmp.c_str(), "wb");
  if (f == nullptr) { Log("SaveCarry('%s'): can't write %s", name, tmp.c_str()); return false; }
  const bool ok = std::fwrite(text.data(), 1, text.size(), f) == text.size();
  std::fclose(f);
  if (!ok || !MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING)) {
    DeleteFileA(tmp.c_str());
    Log("SaveCarry('%s'): can't write %s", name, path.c_str());
    return false;
  }
  Log("SaveCarry('%s'): %u bytes to %s", name, unsigned(text.size()), path.c_str());
  return true;
}

// =====================================================================================================================
// The morale record and the research
// =====================================================================================================================
//
// What the game itself passes from one campaign mission to the next (LoadCampaignState, 0x4899C0), carried in the file
// so that it alone carries the campaign on: player 1's morale record and the topics it has. ../../../tools/carry/FORMAT.md,
// "morale" and "techs".

/// The morale record's 18 words (PlayerImpl +0x34-+0x78, TethysAPI's MoraleState), in memory order, under the names
/// the carry-over file's "morale" object gives them.
constexpr const char* kMoraleFields[] = {
  "level", "event", "zeroed", "morale", "trend", "residence_demand", "food_supply", "disabled_ratio",
  "rec_forum_demand", "forum_demand", "med_center_demand", "nursery", "university", "warning_systems",
  "dirt_prevention", "unoccupied", "scientists_as_workers", "gorf",
};
constexpr int kNumMoraleFields = int(sizeof(kMoraleFields) / sizeof(kMoraleFields[0]));
static_assert(kNumMoraleFields * 4 == sizeof(MoraleState), "a name for each word of MoraleState");

/// A player's morale record as 18 words, or nullptr for a player number out of range.
inline int32_t* MoraleWords(int player0) {
  if (player0 < 0 || player0 >= int(MaxPlayers)) return nullptr;
  PlayerImpl* impl = _Player(player0).GetImpl();
  return impl ? reinterpret_cast<int32_t*>(&impl->moraleState_) : nullptr;
}

/// Writes a player's morale record as a JSON object, its keys in byte order.
inline void WriteMoraleState(JsonWriter& w, int player0) {
  const int32_t* words = MoraleWords(player0);
  int order[kNumMoraleFields];
  for (int i = 0; i < kNumMoraleFields; ++i) order[i] = i;
  std::sort(order, order + kNumMoraleFields,
            [](int a, int b) { return std::strcmp(kMoraleFields[a], kMoraleFields[b]) < 0; });
  w.BeginObject();
  if (words != nullptr)
    for (int i : order) w.Key(kMoraleFields[i]).Int(words[i]);
  w.EndObject();
}

/// Writes the topic ids the player has, in the tech tree's order (lowest id first). An empty list is written as {}
/// (an object), not [], as the file format has it.
inline void WriteTechs(JsonWriter& w, int player0) {
  Research* r = Research::GetInstance();
  std::vector<int> ids;
  if (r != nullptr && r->ppTechInfos_ != nullptr && player0 >= 0 && player0 < int(MaxPlayers)) {
    for (int i = 0; i < r->numTechs_; ++i) {
      const TechInfo* t = r->ppTechInfos_[i];
      if (t != nullptr && t->playerHasTechMask.Get(player0)) ids.push_back(t->techID);
    }
  }
  if (ids.empty()) { w.BeginObject().EndObject(); return; }
  w.BeginArray();
  for (int id : ids) w.Int(id);
  w.EndArray();
}

/// Restores the carried colony, the same in q02-q04: before the mission's own setup, gives
/// player 1 back the file's colony values (each only when it is an integer), its whole morale record and each topic
/// this mission's tech tree has and player 1 hasn't, where the game gives a campaign mission its own carry-over.
/// `carried` is the loaded data, or nullptr without a file (then nothing happens).
inline void RestoreColony(const Json* carried) {
  if (carried == nullptr) return;
  _Player& p = Player[0];
  const Json& c = (*carried)["colony"];
  // The colony values, in this order; each only when it's a JSON integer.
  if (c["food"].type == Json::Int)       p.SetFoodStored(c["food"].AsInt());
  if (c["ore"].type == Json::Int)        p.SetCommonOre(c["ore"].AsInt());
  if (c["rare_ore"].type == Json::Int)   p.SetRareOre(c["rare_ore"].AsInt());
  if (c["workers"].type == Json::Int)    p.SetWorkers(c["workers"].AsInt());
  if (c["scientists"].type == Json::Int) p.SetScientists(c["scientists"].AsInt());
  if (c["kids"].type == Json::Int)       p.SetKids(c["kids"].AsInt());

  // The morale record: each field the file names; the others keep their values. A field the record hasn't, or a
  // value that isn't a whole number, is logged and skipped, so a bad field doesn't stop the mission's setup. An
  // array has no names: each of its entries is logged as a field the record hasn't.
  const Json& morale = (*carried)["morale"];
  if (morale.type == Json::Array) {
    for (int i = 1; i <= morale.Len(); ++i) Log("Morale: no morale field '%d'", i);
  }
  if (morale.type == Json::Object) {
    if (int32_t* words = MoraleWords(0)) {
      for (const auto& kv : morale.fields) {
        int i = 0;
        while (i < kNumMoraleFields && kv.first != kMoraleFields[i]) ++i;
        if (i == kNumMoraleFields)          { Log("Morale: no morale field '%s'", kv.first.c_str()); continue; }
        if (kv.second.type != Json::Int)    { Log("Morale: '%s' isn't a whole number", kv.first.c_str()); continue; }
        words[i] = int32_t(kv.second.i);
      }
    }
  }

  // The topics: each one the tree has and the player hasn't, granted with MarkResearch.
  const Json& techs = (*carried)["techs"];
  int given = 0;
  const int total = techs.Len();
  for (int i = 1; i <= total; ++i) {
    const Json& id = techs.At(i);
    if (id.type != Json::Int) continue;
    const int tech = id.AsInt();
    if (IsValidTech(tech) && !HasTech(0, tech)) {
      MarkResearch(0, tech);
      ++given;
    }
  }

  // The log line: each value as text, "none" for a missing one.
  auto str = [](const Json& v) {
    char b[32];
    if (v.type == Json::Int) { std::snprintf(b, sizeof(b), "%lld", v.i); return std::string(b); }
    if (v.type == Json::String) return v.s;
    return std::string("none");
  };
  const bool hasMorale = (morale.type == Json::Object || morale.type == Json::Array);
  Log("Carry-over given back: food %s, workers %s, morale %s (level %s), %d of %d topics", str(c["food"]).c_str(),
      str(c["workers"]).c_str(), hasMorale ? str(morale["morale"]).c_str() : "not carried",
      hasMorale ? str(morale["level"]).c_str() : "-", given, total);
}

/// The carry-over writer, the same for q01-q03: the cells above type 0xF (dozed 0x15 and
/// rubble 0x16 with their tile), player 0's colony values and the difficulty, and every player's units, the highest
/// player first, structures then vehicles, with a ConVec's kit and its weapon, a truck's cargo, any other unit's
/// weapon and a Structure Factory's or Spaceport's six bays. Status-bar tiles and 1-based players.
inline std::string CarryOver(const char* missionName, int difficulty) {
  JsonWriter w;
  // Keys in sorted order: cells, colony, mission, morale, techs, tick, units.
  w.BeginObject();
  w.Key("cells").BeginArray();
  const int mw = GameMap::GetWidth(), mh = GameMap::GetHeight();
  for (int y = 1; y <= mh; ++y) {
    for (int x = 1; x <= mw; ++x) {
      const int t = CellTypeAt(x, y);
      if (t > 0xF) {
        w.BeginArray().Int(x).Int(y).Int(t);
        if (t == 0x15 || t == 0x16) w.Int(GameMap::GetTile(S(x, y)));
        w.EndArray();
      }
    }
  }
  w.EndArray();
  _Player& p = Player[0];
  w.Key("colony").BeginObject()
     .Key("difficulty").Int(difficulty)
     .Key("food").Int(p.GetFoodStored())
     .Key("kids").Int(p.GetKids())
     .Key("ore").Int(p.GetCommonOre())
     .Key("rare_ore").Int(p.GetRareOre())
     .Key("scientists").Int(p.GetScientists())
     .Key("workers").Int(p.GetWorkers())
     .EndObject();
  w.Key("mission").Str(missionName);
  // Player 1's morale record and topics: what the game carries between campaign missions.
  w.Key("morale");
  WriteMoraleState(w, 0);
  w.Key("techs");
  WriteTechs(w, 0);
  w.Key("tick").Int(Game::Tick());
  w.Key("units").BeginArray();

  // A name worth writing: not empty, "None" or "Empty" (those are left out).
  auto named = [](const char* v) { return v != nullptr && v[0] != 0 && std::strcmp(v, "None") != 0 &&
                                          std::strcmp(v, "Empty") != 0; };
  // One unit's object, for 1-based player id1. A key the unit has nothing for is left out.
  auto add = [&](int id1, Unit u) {
    const MapID type = u.GetType();
    const bool convec = (type == MapID::ConVec), truck = (type == MapID::CargoTruck);
    const char* typeName = NameOf(type);
    const char* weapon = nullptr;
    const char* kit = nullptr;
    if (!convec && !truck) { const char* wn = NameOf(u.GetWeapon()); if (named(wn)) weapon = wn; }
    if (convec) {
      const CargoKit k = u.GetConVecCargo();
      const char* kn = NameOf(k.unitType);
      if (named(kn)) {
        kit = kn;
        // The kit's weapon: none unless the kit has one.
        if (k.cargoOrWeaponType != MapID::None) { const char* wn = NameOf(k.cargoOrWeaponType); if (named(wn)) weapon = wn; }
      }
    }
    const char* cargo = nullptr;
    int amount = 0;
    if (truck) {
      const TruckCargo c = u.GetTruckCargo();
      const char* cn = CargoName(c.cargoType);
      if (named(cn)) { cargo = cn; amount = c.amount; }
    }
    const bool bays = (type == MapID::StructureFactory || type == MapID::Spaceport);
    // Sorted keys: amount, bays, cargo, kit, player, type, vehicle, weapon, x, y.
    w.BeginObject();
    if (cargo) w.Key("amount").Int(amount);
    if (bays) {
      w.Key("bays").BeginArray();
      for (int bay = 0; bay < 6; ++bay) {
        const CargoKit k = u.GetFactoryCargo(bay);
        w.BeginArray().Str(NameOf(k.unitType));
        // The bay's second entry: the kit's weapon or cargo, or none.
        if (k.unitType != MapID::None && k.cargoOrWeaponType != MapID::None) {
          const char* en = NameOf(k.cargoOrWeaponType);
          if (named(en)) w.Str(en);
        }
        w.EndArray();
      }
      w.EndArray();
    }
    if (cargo) w.Key("cargo").Str(cargo);
    if (kit) w.Key("kit").Str(kit);
    w.Key("player").Int(id1);
    w.Key("type").Str(typeName);
    if (u.IsVehicle()) w.Key("vehicle").Bool(true);
    if (weapon) w.Key("weapon").Str(weapon);
    w.Key("x").Int(SX(u));
    w.Key("y").Int(SY(u));
    w.EndObject();
  };
  for (int id = Game::NumPlayers(); id >= 1; --id) {
    UnitList list;
    Units(id - 1, MapID::Any, list);
    for (Unit u : list) if (u.IsBuilding()) add(id, u);
    for (Unit u : list) if (u.IsVehicle())  add(id, u);
  }
  w.EndArray();
  w.EndObject();
  return w.out;
}

/// Builds and saves the carry-over, and logs whether it was saved and why
/// it was written.
inline void SaveCarryOver(const char* missionName, int difficulty, const char* why) {
  const std::string data = CarryOver(missionName, difficulty);
  const bool ok = SaveCarry(missionName, data);
  Log("Carry-over %s.carry (%s): %s", missionName, why, ok ? "saved" : "not saved");
}

}  // namespace Ren
