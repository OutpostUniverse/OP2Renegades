-- q05Lua.lua  -  Outpost : Renegades - Sound test (Lua Remake)
--
-- Plays Renegades' own voice lines, one after another, each with a message saying which it is and where the
-- missions use it. In 2006 they replaced the game's savnt228-savnt234 ("Alliance formed with player 1" ... "Alliance
-- with player 1 broken") through Renegades' extra.vol; here they're ren228.wav-ren234.wav beside the mission, played
-- with OP2Lua's game.play_wav. On a core without it, the stock alliance lines play instead.
--
-- Everything is also written to OP2Lua's log, OPU\logs\OP2Lua-q05Lua.log.

-- Sound id (the game's SoundID), its file, the stock line it replaces, and where Renegades uses it.
local SOUNDS = {
  { 178, "ren228.wav", "Alliance formed with player 1", "q03 'Colonists transferred safely.', q04 'Scientists captured'" },
  { 179, "ren229.wav", "Alliance formed with player 2", "not used by q01-q04" },
  { 180, "ren230.wav", "Alliance formed with player 3", "q04 'Retrieved Rare Ore technologies'" },
  { 181, "ren231.wav", "Alliance formed with player 4", "not used by q01-q04" },
  { 182, "ren232.wav", "Alliance formed with player 5", "q04 'Retrieved RPG data.', 'Retrieved Panther design plans'" },
  { 183, "ren233.wav", "Alliance formed with player 6", "q04 'It seems those Eden units are here for the same reason'" },
  { 184, "ren234.wav", "Alliance with player 1 broken", "not used by q01-q04" },
}

-- Marks between sounds (a mark is 100 ticks), and the pause before the list starts again.
local GAP = 2
local PAUSE = 10

local round = 0

local function play(i)
  local s = SOUNDS[i]
  local id, file, stock, use = s[1], s[2], s[3], s[4]
  local how
  if game.play_wav then
    game.message(string.format("Sound %d/%d: %s", i, #SOUNDS, file), false)
    how = game.play_wav(file) and "game.play_wav" or "game.play_wav refused it (see the log above)"
  else
    game.message(string.format("Sound %d/%d: stock id %d (no game.play_wav)", i, #SOUNDS, id), id)
    how = "the stock sound id (this OP2LuaCore has no game.play_wav)"
  end
  print(string.format("[sound test] round %d, mark %d: %s via %s (id %d, stock: \"%s\"); Renegades: %s",
    round, game.mark(), file, how, id, stock, use))
end

local function run_list()
  round = round + 1
  print(string.format("[sound test] round %d starts at mark %d", round, game.mark()))
  for i = 1, #SOUNDS do
    after(marks((i - 1) * GAP), function() play(i) end)
  end
  after(marks(#SOUNDS * GAP + PAUSE), run_list)
end

function on_init()
  print("[sound test] Outpost : Renegades - Sound test. If you hear 'Alliance formed with player N', extra.vol "
    .. "wasn't loaded and these are the game's stock lines.")
  for _, s in ipairs(SOUNDS) do
    print(string.format("[sound test] id %d  %s  replaces \"%s\"  -  %s", s[1], s[2], s[3], s[4]))
  end
  game.message("Renegades sound test: 7 voice lines, one every " .. GAP .. " marks", 0)
  after(marks(2), run_list)
end
