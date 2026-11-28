-- q05Lua.placement.lua  -  Outpost : Renegades - Sound test (Lua Remake)
-- A small base on q01's map, to listen to Renegades' own voice lines (extra.vol). Not a mission of the campaign.
-- Coordinates are the in-game status-bar ones.
return {
  name = "Outpost : Renegades - Sound test (Lua Remake)", map = "Q01.MAP", tech = "Q01.tek",
  type = "Colony", max_tech = 3, players_count = 2,

  players = {
    [1] = { colony = "Plymouth", human = true, color = "Red",
            resources = { common_ore = 5000, food = 5000, kids = 10, workers = 25, scientists = 6 },
            center_view = { 17, 28 } },
    [2] = { colony = "Eden", human = false, color = "Blue" },
  },

  units = {
    { type = "CommandCenter", player = 1, at = { 17, 28 } },
    { type = "StructureFactory", player = 1, at = { 17, 24 } },
    { type = "Tokamak", player = 1, at = { 12, 46 } },
    { type = "Agridome", player = 1, at = { 23, 28 } },
    { type = "Agridome", player = 1, at = { 27, 28 } },
    { type = "ConVec", direction = "North", player = 1, at = { 16, 21 } },
    { type = "CargoTruck", direction = "East", player = 1, at = { 25, 22 } },
    { type = "CommandCenter", player = 2, at = { 116, 5 } },
  },

  -- tubes from the Command Center to the Agridomes, so they are connected
  walls = { { type = "Tube", at = { 19, 28 } }, { type = "Tube", at = { 20, 28 } }, { type = "Tube", at = { 21, 28 } },
            { type = "Tube", at = { 25, 28 } } },
}
