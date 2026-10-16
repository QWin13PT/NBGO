-- Offline test of the Ridgeback Lua module (src/plugin/mgsvcs_dog.h kDogLuaChunk) on stock Lua 5.1.5.
-- An imitation of the game's script side: TppMissionList.GetMissionPackagePath registered with
-- Mission.SetMissionPackagePathFunc (as TppMissionList.lua does), TppMain.SetUpdateFunction, vars, Vector3, and a dog
-- game object whose Warp / SetPosition / GetPosition behaviour each test can switch.
-- Run: tests\emu\run_doglua_emu.bat <lua-5.1.5\src>   (CHUNK = the chunk extracted from the header)

local PACK = "/Assets/tpp/pack/mgsvcs/ridgeback/rdg_t0.fpk"
local fails, passes = 0, 0
local function check(ok, what)
  print((ok and "PASS " or "FAIL ") .. what)
  if ok then passes = passes + 1 else fails = fails + 1 end
end

local logs = {}
local function countLog(pat, from)
  local n = 0
  for i = from or 1, #logs do if string.find(logs[i], pat, 1, true) then n = n + 1 end end
  return n
end
MgsvCsDogLog = function(s) logs[#logs + 1] = s; print("  log| " .. s) end
MgsvCsDogPack = function() return PACK end

-- the game's side ---------------------------------------------------------------------------------------------------
local V = {}
V.__index = V
function V:GetX() return self.x end
function V:GetY() return self.y end
function V:GetZ() return self.z end
Vector3 = function(x, y, z) return setmetatable({x = x, y = y, z = z}, V) end

vars = {missionCode = 30010, playerPosX = 100, playerPosY = 50, playerPosZ = -20}
local dog = {x = 800, y = 10, z = 800, mode = "warp", posError = false, calls = {}}
GameObject = {
  NULL_ID = 65535,
  GetGameObjectId = function(t, n) return 0x1234 end,
  SendCommand = function(id, cmd)
    assert(type(id) == "table" and id.type == "TppBuddyPuppy" and id.index == 0, "wrong dog id")
    dog.calls[#dog.calls + 1] = cmd.id
    if cmd.id == "GetPosition" then
      if dog.posError then error("no such command") end
      return Vector3(dog.x, dog.y, dog.z)
    elseif cmd.id == "Warp" then
      if dog.mode ~= "warp" then return false end
      dog.x, dog.y, dog.z = cmd.position:GetX(), cmd.position:GetY(), cmd.position:GetZ()
      return true
    elseif cmd.id == "SetPosition" then
      if dog.mode ~= "setpos" then return false end
      dog.x, dog.y, dog.z = cmd.position:GetX(), cmd.position:GetY(), cmd.position:GetZ()
      return true
    elseif cmd.id == "SetFultonEnabled" then
      return true
    end
    error("unknown command " .. tostring(cmd.id))
  end,
}
TppMission = {IsFOBMission = function(c) return c == 50050 end}
Tpp = {}
local registered
Mission = {SetMissionPackagePathFunc = function(f) registered = f end}
TppMissionList = {}
function TppMissionList.GetMissionPackagePath(code)
  local list = {"/Assets/tpp/pack/location/afgh/pack_common/afgh_script.fpk"}
  if code == 30010 then list[#list + 1] = "/Assets/tpp/pack/mission2/free/f30010/f30010.fpk" end
  return list
end
Mission.SetMissionPackagePathFunc(TppMissionList.GetMissionPackagePath)
local updateTable
TppMain = {SetUpdateFunction = function(t) updateTable = t end}

-- load the module ---------------------------------------------------------------------------------------------------
local f = assert(loadfile(CHUNK))
f()
check(type(MgsvCsDog) == "table" and type(MgsvCsDogEnsure) == "function", "module and Ensure registered")
check(MgsvCsDogEnsure() == 2, "first Ensure wraps (returns 2)")
check(MgsvCsDogEnsure() == 1, "second Ensure leaves it alone (returns 1)")
check(registered ~= nil and registered == TppMissionList.GetMissionPackagePath, "wrapper handed to SetMissionPackagePathFunc")

local function has(list, p) for _, v in ipairs(list) do if v == p then return true end end return false end
local l1 = registered(30010)
check(has(l1, PACK) and #l1 == 3, "free roam Afghanistan (30010) gets the pack, stock packs kept")
check(has(registered(30020), PACK), "free roam Africa (30020) gets the pack")
check(not has(registered(10020), PACK), "story mission 10020 untouched")
check(not has(registered(30050), PACK), "Mother Base 30050 untouched")
check(not has(registered(50050), PACK), "FOB 50050 untouched")

-- update hook
local t = {}
TppMain.SetUpdateFunction(t)
check(t.MgsvCsDog == MgsvCsDog, "update list gains MgsvCsDog")
vars.missionCode = 50050
local tf = {MgsvCsDog = "stale"}
TppMain.SetUpdateFunction(tf)
check(tf.MgsvCsDog == nil, "FOB update list never gets it")
vars.missionCode = 30010

-- run: Warp works
TppMain.SetUpdateFunction({})
local mark = #logs
for _ = 1, 359 do MgsvCsDog.OnUpdate() end
check(countLog("Warp", mark + 1) == 0, "nothing sent before ~6 s (359 frames)")
MgsvCsDog.OnUpdate()
check(countLog("Warp -> true true, now 2.1 m from Snake", mark + 1) == 1, "frame 360: Warp puts the dog 2.1 m from Snake")
check(countLog("SetPosition", mark + 1) == 0, "SetPosition not needed when Warp works")
check(countLog("SetFultonEnabled false -> true", mark + 1) == 1, "Fulton disabled")
check(countLog("puppy before: (800.0, 10.0, 800.0)", mark + 1) == 1, "position before the move logged")
for _ = 1, 300 do MgsvCsDog.OnUpdate() end
check(countLog("t+5s puppy 2.1 m from Snake", mark + 1) == 1, "distance logged 5 s later")
vars.playerPosX = 130
for _ = 1, 300 do MgsvCsDog.OnUpdate() end
check(countLog("t+10s puppy 28.0 m from Snake", mark + 1) == 1, "Snake walks 30 m: distance follows")

-- run: Warp ignored, SetPosition works
dog.mode, dog.x, dog.y, dog.z = "setpos", 800, 10, 800
vars.playerPosX = 100
TppMain.SetUpdateFunction({})
mark = #logs
for _ = 1, 360 do MgsvCsDog.OnUpdate() end
check(countLog("Warp -> true false, now", mark + 1) == 1, "Warp without effect logged")
check(countLog("SetPosition -> true true, now 2.1 m from Snake", mark + 1) == 1, "falls back to SetPosition")

-- no GetPosition on this type: logged, no error
dog.mode, dog.posError = "warp", true
TppMain.SetUpdateFunction({})
mark = #logs
for _ = 1, 661 do MgsvCsDog.OnUpdate() end
check(countLog("puppy before: no position", mark + 1) == 1, "missing GetPosition reported before the move")
check(countLog("t+5s puppy has no position", mark + 1) == 1, "and in the 5 s log")
check(countLog("error:", mark + 1) == 0, "no Lua error when GetPosition fails")
dog.posError = false

-- not free roam: nothing at all
vars.missionCode = 10020
TppMain.SetUpdateFunction({})
mark = #logs
for _ = 1, 1000 do MgsvCsDog.OnUpdate() end
check(#logs == mark, "story mission: no commands, no logs")

-- an error inside is caught and logged, the update loop survives
vars.missionCode = 30010
TppMain.SetUpdateFunction({})
local saved = GameObject
GameObject = nil
mark = #logs
local ok = pcall(function() for _ = 1, 361 do MgsvCsDog.OnUpdate() end end)
GameObject = saved
check(ok and countLog("error:", mark + 1) >= 1, "errors are caught and logged, never thrown into the game")

-- log cap: at most 120 distance lines per mission
TppMain.SetUpdateFunction({})
mark = #logs
for _ = 1, 360 + 300 * 130 do MgsvCsDog.OnUpdate() end
check(countLog("t+", mark + 1) == 120, "distance log stops after 120 lines (~10 min)")

print(string.format("%d passed, %d failed", passes, fails))
if fails > 0 then os.exit(1) end
