// Motorcycle side project: spawn recon S1 / S2 (analysis/motorcycle_recon.md "Extra vehicle: spawn recon").
//
// Goal: the bike as an EXTRA vehicle spawned from our menu (today the test pack replaces the 4WD's pack). Stock pattern
// (TppReinforceBlock.lua, IH InfVehicle.lua): a mission has named TppVehicle2 slots (locators); script sends
// {id="Respawn", name=slot, type=Vehicle.type.X} to TppVehicle2 and moves it with SetPosition. This probe, run from the
// developer tests button "Spawn test", checks that path from OUR Lua before any pack is built:
//   S1 (read-only): logs mission code, the Vehicle enums (type / subType / paintType / class numbers), the instance
//      counts, and for every free-roam slot name (veh_lv_0000.., veh_trc_0000.., reinforce_vehicle_0000) its game
//      object id and position (distance from Snake).
//   S2: takes the stock light-vehicle slot farthest from Snake (Afghanistan: Soviet 4WD, Africa: western 4WD), sends it
//      Respawn with the map's own light-vehicle type, then SetPosition 6 m in front of Snake two frames later, and logs
//      where it is after ~1.5 s. Nothing new is loaded; a patrol 4WD far away is moved next to Snake.
//   S2 VERIFIED 2026-10-15 (human: "it did"; log: Respawn type 2 -> true, the 4WD stood 6.1 m from Snake).
// S3, the bike as an EXTRA vehicle ([bike] extra = 1; packs from tools/bike_build_extra.py, installed with SnakeBite):
//   - free roam loads the map's bike pack: the chunk wraps TppMissionList.GetMissionPackagePath and hands the wrapper
//     to Mission.SetMissionPackagePathFunc (as TppMissionList does at boot; route of mgsvcs_dog.h). Afghanistan 30010
//     gets mgsvcs_bike_afgh (body type 1, western 4WD: not loaded there), Africa 30020 mgsvcs_bike_mafr (type 2, Soviet
//     4WD: not loaded there). Only when snakebite.xml lists the pack (a missing pack would stall the load).
//   - menu "Spawn the motorcycle": Respawn the farthest light-vehicle slot with the bike's type (that patrol 4WD
//     becomes the bike), SetPosition 6 m in front of Snake. Again later = the same slot: the bike comes to Snake.
// Free roam only (30010 / 30020), never FOB; everything pcall-protected. Lines go to mgsvcs_core.log as "bike spawn:".
//
// Included once by mgsvcs_core.cpp after mgsvcs_dog.h; uses the hitmarker's Lua bridge (mgsvcs_hitlua.h): its
// hl_after_load calls bike_spawn_after_load() on the game's Lua thread after every lua_load.

static volatile LONG g_bsReq = 0;        // the menu button: 1 = run the probe at the next update
static volatile LONG g_bsLogLines = 0;
static volatile LONG g_bsErrors = 0;
static volatile LONG g_bsArmed = 0;      // the update wrapper is in (from the next mission start / checkpoint load)
static DWORD g_bsTick = 0;               // last time the Lua side polled (0 = never)
static volatile LONG g_bsPackMission = 0;   // the mission code the pack was last added to (0 = none yet)
static volatile LONG g_bsMission = 0;       // vars.missionCode at the last Lua poll (0 = not polled yet)
static char g_bsLast[200] = "";          // the last "bike:" result, shown under the menu button (1st test: the log said
                                         // "free roam only (mission 10020)" = Mission 1, the menu said nothing; 2nd
                                         // time 2026-10-29 the line under the button was missed too -> the button is
                                         // off outside free roam and refusals go on screen, TppUiCommand.AnnounceLogView)
static SRWLOCK g_bsLastLock = SRWLOCK_INIT;
static int g_bsInstalled[2] = { -1, -1 };   // afgh, mafr: listed in snakebite.xml (-1 = not checked yet)
static const char* const kBikeExtraPack[2] = { "/Assets/tpp/pack/vehicle/mgsvcs_bike_afgh.fpk",
                                               "/Assets/tpp/pack/vehicle/mgsvcs_bike_mafr.fpk" };

// SnakeBite lists every installed file in snakebite.xml next to the exe (the game's working folder)
static int bs_pack_installed(int map, int recheck)
{
    if (map < 0 || map > 1)
    {
        return 0;
    }
    if (g_bsInstalled[map] == -1 || recheck)
    {
        FILE* f = NULL;
        char line[1024];
        int found = 0;
        if (fopen_s(&f, "snakebite.xml", "r") == 0 && f != NULL)
        {
            while (fgets(line, sizeof(line), f))
            {
                if (strstr(line, kBikeExtraPack[map]) != NULL)
                {
                    found = 1;
                    break;
                }
            }
            fclose(f);
        }
        g_bsInstalled[map] = found;
    }
    return g_bsInstalled[map];
}

static const char kBikeSpawnChunk[] =
    "local log, want, packFor = MgsvCsBikeLog, MgsvCsBikeWant, MgsvCsBikePack\n"
    "local M = {}\n"
    "local job = nil\n"
    "local BIKE_TYPE = {[30010] = 1, [30020] = 2}\n"
    "local bike = {slot = nil}\n"
    "local function freeRoam(c) return c == 30010 or c == 30020 end\n"
    "local function isFob()\n"
    "  local ok, r = pcall(function() return TppMission.IsFOBMission(vars.missionCode) end)\n"
    "  return ok and r\n"
    "end\n"
    "local function enumLine(name, t)\n"
    "  local ok, err = pcall(function()\n"
    "    local parts = {}\n"
    "    for k, v in pairs(t) do parts[#parts + 1] = tostring(k) .. '=' .. tostring(v) end\n"
    "    table.sort(parts)\n"
    "    log(name .. ' (' .. #parts .. '): ' .. table.concat(parts, ' '))\n"
    "  end)\n"
    "  if not ok then log(name .. ': ' .. tostring(t) .. ' (' .. tostring(err) .. ')') end\n"
    "end\n"
    "local function pos(id)\n"
    "  local ok, p = pcall(GameObject.SendCommand, id, {id = 'GetPosition'})\n"
    "  if ok and p ~= nil and type(p) ~= 'number' and type(p) ~= 'boolean' then\n"
    "    local ok2, x, y, z = pcall(function() return p:GetX(), p:GetY(), p:GetZ() end)\n"
    "    if ok2 then return x, y, z end\n"
    "  end\n"
    "  return nil, tostring(ok) .. ' ' .. tostring(p)\n"
    "end\n"
    "local function dist(x, y, z)\n"
    "  local dx, dy, dz = x - vars.playerPosX, y - vars.playerPosY, z - vars.playerPosZ\n"
    "  return math.sqrt(dx * dx + dy * dy + dz * dz)\n"
    "end\n"
    "local function names()\n"
    "  local t = {}\n"
    "  for i = 0, 15 do t[#t + 1] = string.format('veh_lv_%04d', i) end\n"
    "  for i = 0, 11 do t[#t + 1] = string.format('veh_trc_%04d', i) end\n"
    "  t[#t + 1] = 'reinforce_vehicle_0000'\n"
    "  return t\n"
    "end\n"
    "local function yaw()\n"
    "  local ok, r = pcall(function() return vars.playerRotY end)\n"
    "  if ok and type(r) == 'number' then return r, 'playerRotY' end\n"
    "  ok, r = pcall(function() return vars.playerCameraRotation[1] end)\n"
    "  if ok and type(r) == 'number' then return r, 'playerCameraRotation[1]' end\n"
    "  return 0, 'none'\n"
    "end\n"
    "local function survey()\n"
    "  local code = vars.missionCode\n"
    "  log(string.format('S1 mission %s, Snake (%.1f, %.1f, %.1f), playerVehicleGameObjectId %s', tostring(code),\n"
    "    vars.playerPosX, vars.playerPosY, vars.playerPosZ, tostring(vars.playerVehicleGameObjectId)))\n"
    "  local r, src = yaw()\n"
    "  log('S1 yaw ' .. tostring(r) .. ' from ' .. src)\n"
    "  enumLine('S1 Vehicle.type', Vehicle.type)\n"
    "  enumLine('S1 Vehicle.subType', Vehicle.subType)\n"
    "  enumLine('S1 Vehicle.paintType', Vehicle.paintType)\n"
    "  enumLine('S1 Vehicle.class', Vehicle.class)\n"
    "  log('S1 Vehicle.instanceCountMax ' .. tostring(Vehicle.instanceCountMax) .. ', mission instanceCount ' ..\n"
    "    tostring(mvars.ene_vehicleDefine and mvars.ene_vehicleDefine.instanceCount))\n"
    "  local best, bestD = nil, -1\n"
    "  for _, n in ipairs(names()) do\n"
    "    local ok, id = pcall(GameObject.GetGameObjectId, 'TppVehicle2', n)\n"
    "    if ok and id ~= nil and id ~= GameObject.NULL_ID then\n"
    "      local x, y, z = pos(id)\n"
    "      if x then\n"
    "        local d = dist(x, y, z)\n"
    "        log(string.format('S1 %s id %s at (%.1f, %.1f, %.1f), %.0f m from Snake', n, tostring(id), x, y, z, d))\n"
    "        if n:sub(1, 6) == 'veh_lv' and d > bestD then best, bestD = n, d end\n"
    "      else\n"
    "        log('S1 ' .. n .. ' id ' .. tostring(id) .. ', no position (' .. tostring(y) .. ')')\n"
    "        if n:sub(1, 6) == 'veh_lv' and bestD < 0 then best = n end\n"
    "      end\n"
    "    end\n"
    "  end\n"
    "  return best, bestD\n"
    "end\n"
    "local function start()\n"
    "  local best, d = survey()\n"
    "  if not best then log('S2 no light-vehicle slot found: nothing spawned') return end\n"
    "  local T = vars.missionCode == 30020 and Vehicle.type.WESTERN_LIGHT_VEHICLE or Vehicle.type.EASTERN_LIGHT_VEHICLE\n"
    "  local okR, rR = pcall(GameObject.SendCommand, {type = 'TppVehicle2'}, {id = 'Respawn', name = best, type = T})\n"
    "  log(string.format('S2 Respawn %s (%.0f m away) type %s -> %s %s', best, d, tostring(T), tostring(okR), tostring(rR)))\n"
    "  job = {name = best, frame = 0}\n"
    "end\n"
    "local function place()\n"
    "  local okI, id = pcall(GameObject.GetGameObjectId, 'TppVehicle2', job.name)\n"
    "  local r, src = yaw()\n"
    "  local a = math.abs(r) > 6.3 and math.rad(r) or r\n"
    "  local fx, fz = math.sin(a), math.cos(a)\n"
    "  local x, y, z = vars.playerPosX + fx * 6, vars.playerPosY + 0.5, vars.playerPosZ + fz * 6\n"
    "  local okS, rS = pcall(GameObject.SendCommand, id, {id = 'SetPosition', position = Vector3(x, y, z), rotY = r})\n"
    "  log(string.format('S2 SetPosition %s id %s to (%.1f, %.1f, %.1f) rotY %s (%s) -> %s %s', job.name, tostring(id), x, y, z,\n"
    "    tostring(r), src, tostring(okS), tostring(rS)))\n"
    "end\n"
    "local function check()\n"
    "  local okI, id = pcall(GameObject.GetGameObjectId, 'TppVehicle2', job.name)\n"
    "  local x, y, z = pos(id)\n"
    "  if x then\n"
    "    log(string.format('S2 result: %s now (%.1f, %.1f, %.1f), %.1f m from Snake', job.name, x, y, z, dist(x, y, z)))\n"
    "    if bike.slot == job.name then log(string.format('bike: here, %.0f m from Snake', dist(x, y, z))) end\n"
    "  else\n"
    "    log('S2 result: ' .. job.name .. ' no position (' .. tostring(y) .. ')')\n"
    "  end\n"
    "end\n"
    "local function farthest()\n"
    "  local best, bestD = nil, -1\n"
    "  for i = 0, 15 do\n"
    "    local n = string.format('veh_lv_%04d', i)\n"
    "    local ok, id = pcall(GameObject.GetGameObjectId, 'TppVehicle2', n)\n"
    "    if ok and id ~= nil and id ~= GameObject.NULL_ID then\n"
    "      local x, y, z = pos(id)\n"
    "      local d = x and dist(x, y, z) or 0\n"
    "      if d > bestD then best, bestD = n, d end\n"
    "    end\n"
    "  end\n"
    "  return best, bestD\n"
    "end\n"
    "local function say(text)\n"
    "  local ok, err = pcall(TppUiCommand.AnnounceLogView, text)\n"
    "  if not ok then log('on-screen message failed: ' .. tostring(err)) end\n"
    "end\n"
    "local function spawnBike()\n"
    "  local code = vars.missionCode\n"
    "  if not freeRoam(code) then\n"
    "    log('bike: free roam only - this is mission ' .. tostring(code) .. ' (free roam = 30010 Afghanistan, 30020 Africa)')\n"
    "    say('Motorcycle: free roam only (ACC > Free Roam > Afghanistan or Africa)')\n"
    "    return\n"
    "  end\n"
    "  if M.packFor ~= code then\n"
    "    log('bike: no bike pack in this mission (installed with SnakeBite? then restart free roam or reload the checkpoint)')\n"
    "    say('Motorcycle: not loaded in this free roam - reload the checkpoint')\n"
    "    return\n"
    "  end\n"
    "  local slot, d = bike.slot, 0\n"
    "  if not slot then slot, d = farthest() end\n"
    "  if not slot then log('bike: no light-vehicle slot found') say('Motorcycle: no vehicle slot free here') return end\n"
    "  local okR, rR = pcall(GameObject.SendCommand, {type = 'TppVehicle2'}, {id = 'Respawn', name = slot, type = BIKE_TYPE[code]})\n"
    "  log(string.format('bike: Respawn %s (%.0f m away) type %d -> %s %s', slot, d, BIKE_TYPE[code], tostring(okR), tostring(rR)))\n"
    "  bike.slot = slot\n"
    "  job = {name = slot, frame = 0}\n"
    "end\n"
    "local function step()\n"
    "  local w = want(vars.missionCode)\n"
    "  if w == 1 then\n"
    "    if freeRoam(vars.missionCode) then start() else log('spawn test: free roam only (mission ' .. tostring(vars.missionCode) .. ')') end\n"
    "  elseif w == 2 then\n"
    "    spawnBike()\n"
    "  end\n"
    "  if job then\n"
    "    job.frame = job.frame + 1\n"
    "    if job.frame == 2 then place() end\n"
    "    if job.frame == 90 then check() job = nil end\n"
    "  end\n"
    "end\n"
    "function M.OnUpdate()\n"
    "  local ok, err = pcall(step)\n"
    "  if not ok then job = nil pcall(log, 'error: ' .. tostring(err)) end\n"
    "end\n"
    "rawset(_G, 'MgsvCsBike', M)\n"
    "rawset(_G, 'MgsvCsBikeEnsure', function()\n"
    "  local done = 1\n"
    "  local ML, MI = rawget(_G, 'TppMissionList'), rawget(_G, 'Mission')\n"
    "  if type(ML) == 'table' and type(ML.GetMissionPackagePath) == 'function' and type(MI) == 'table'\n"
    "     and type(MI.SetMissionPackagePathFunc) == 'function' and not rawget(ML, '_mgsvcsBike') then\n"
    "    local orig = ML.GetMissionPackagePath\n"
    "    local function wrapped(code, ...)\n"
    "      local list = orig(code, ...)\n"
    "      M.packFor = nil\n"
    "      pcall(function()\n"
    "        if not freeRoam(code) or type(list) ~= 'table' then return end\n"
    "        local pack = packFor(code)\n"
    "        if type(pack) ~= 'string' then return end\n"
    "        for _, p in ipairs(list) do if p == pack then M.packFor = code return end end\n"
    "        list[#list + 1] = pack\n"
    "        M.packFor = code\n"
    "        log('bike pack added to mission ' .. tostring(code) .. ': ' .. pack)\n"
    "      end)\n"
    "      return list\n"
    "    end\n"
    "    ML.GetMissionPackagePath = wrapped\n"
    "    MI.SetMissionPackagePathFunc(wrapped)\n"
    "    rawset(ML, '_mgsvcsBike', true)\n"
    "    log('TppMissionList.GetMissionPackagePath wrapped (free roam loads the bike pack when installed)')\n"
    "    done = 2\n"
    "  end\n"
    "  local TM = rawget(_G, 'TppMain')\n"
    "  if type(TM) == 'table' and type(TM.SetUpdateFunction) == 'function' and not rawget(TM, '_mgsvcsBike') then\n"
    "    local origU = TM.SetUpdateFunction\n"
    "    TM.SetUpdateFunction = function(n, ...)\n"
    "      if type(n) == 'table' then\n"
    "        bike.slot, job = nil, nil\n"
    "        if isFob() then n.MgsvCsBike = nil else n.MgsvCsBike = M end\n"
    "      end\n"
    "      return origU(n, ...)\n"
    "    end\n"
    "    rawset(TM, '_mgsvcsBike', true)\n"
    "    done = 2\n"
    "  end\n"
    "  return done\n"
    "end)\n";

// MgsvCsBikeLog(text): one log line (at most 600 per session)
static int bs_lua_log_cf(lua_State* L)
{
    char line[600];
    const char* msg = g_hlType(L, 1) == kHlTString ? g_hlTolstring(L, 1, NULL) : "?";
    if (InterlockedIncrement(&g_bsLogLines) > 600)
    {
        return 0;
    }
    _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike spawn: %s", msg ? msg : "");
    log_core(line);
    if (msg != NULL && (strncmp(msg, "bike", 4) == 0 || strncmp(msg, "S2 result", 9) == 0))
    {
        AcquireSRWLockExclusive(&g_bsLastLock);
        strncpy_s(g_bsLast, sizeof(g_bsLast), msg, _TRUNCATE);
        ReleaseSRWLockExclusive(&g_bsLastLock);
    }
    return 0;
}

// MgsvCsBikeWant(missionCode) -> 1 / 2 once per menu button press (the menu shows the mission it was given)
static void bike_idroid_apply(void);
static void bike_idroid_menu(void);

static int bs_lua_want_cf(lua_State* L)
{
    g_bsTick = GetTickCount();
    bike_idroid_apply();   // the iDroid's 4WD list follows [bike] idroid_bike (mgsvcs_bike_idroid.h)
    if (g_hlType(L, 1) == kHlTNumber)
    {
        InterlockedExchange(&g_bsMission, (LONG)g_hlTonumber(L, 1));
    }
    g_hlPushnumber(L, (double)InterlockedExchange(&g_bsReq, 0));
    return 1;
}

// MgsvCsBikePack(missionCode) -> the map's bike pack path, or nothing when [bike] extra = 0 / not installed
static int bs_lua_pack_cf(lua_State* L)
{
    int code = g_hlType(L, 1) == kHlTNumber ? (int)g_hlTonumber(L, 1) : 0;
    int map = code == 30010 ? 0 : (code == 30020 ? 1 : -1);
    if (!g_bsExtra || g_bikeIdroid || map < 0 || !bs_pack_installed(map, 1))
    {
        if (map >= 0 && g_bikeIdroid)
        {
            log_core("mgsvcs_core: bike spawn: iDroid delivery is on - the bike comes as the iDroid's 4WD, no extra pack");
        }
        else if (map >= 0 && g_bsExtra)
        {
            log_core(map == 0 ? "mgsvcs_core: bike spawn: mgsvcs_bike_afgh not in snakebite.xml - no bike in this free roam"
                              : "mgsvcs_core: bike spawn: mgsvcs_bike_mafr not in snakebite.xml - no bike in this free roam");
        }
        return 0;
    }
    InterlockedExchange(&g_bsPackMission, code);
    g_hlPushstring(L, kBikeExtraPack[map]);
    return 1;
}

// Runs under lua_pcall. Returns MgsvCsBikeEnsure()'s code (number) or a load error (string).
static int bs_lua_inject_cf(lua_State* L)
{
    int g;
    g_hlPushvalue(L, kHlGlobalsIndex);
    g = hl_gettop(L);
    hl_rawget_global(L, g, "MgsvCsBikeEnsure");
    if (g_hlType(L, -1) != kHlTFunction)
    {
        g_hlSettop(L, g);
        hl_rawget_global(L, g, "Tpp");
        if (g_hlType(L, -1) != kHlTTable)
        {
            g_hlPushnumber(L, 0);   // the game's libraries are not up yet
            return 1;
        }
        g_hlSettop(L, g);
        g_hlPushstring(L, "MgsvCsBikeLog");
        g_hlPushcclosure(L, bs_lua_log_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsBikeWant");
        g_hlPushcclosure(L, bs_lua_want_cf, 0);
        g_hlRawset(L, g);
        g_hlPushstring(L, "MgsvCsBikePack");
        g_hlPushcclosure(L, bs_lua_pack_cf, 0);
        g_hlRawset(L, g);
        if (g_hlLoadbuffer(L, kBikeSpawnChunk, sizeof(kBikeSpawnChunk) - 1, "=mgsvcs_bikespawn") != 0)
        {
            return 1;               // error message string
        }
        g_hlCall(L, 0, 0);
        hl_rawget_global(L, g, "MgsvCsBikeEnsure");
    }
    g_hlCall(L, 0, 1);
    return 1;
}

// Called by hl_after_load (same thread, same Lua state, t_hlBusy held).
static void bike_spawn_after_load(lua_State* L)
{
    if (!g_bikeSpawnProbe)
    {
        return;
    }
    const int top = hl_gettop(L);
    g_hlPushcclosure(L, bs_lua_inject_cf, 0);
    const int err = g_hlPcall(L, 0, 1, 0);
    if (err != 0 || g_hlType(L, -1) == kHlTString)
    {
        if (InterlockedIncrement(&g_bsErrors) <= 10)
        {
            char line[400];
            const char* msg = g_hlType(L, -1) == kHlTString ? g_hlTolstring(L, -1, NULL) : "(no message)";
            _snprintf_s(line, sizeof(line), _TRUNCATE, "mgsvcs_core: bike spawn: inject error %d: %s", err, msg ? msg : "");
            log_core(line);
        }
    }
    else if (g_hlType(L, -1) == kHlTNumber && (int)g_hlTonumber(L, -1) == 2 && InterlockedExchange(&g_bsArmed, 1) == 0)
    {
        log_core("mgsvcs_core: bike spawn: Lua module in (pack list / update wrapped) - spawning works from the next "
                 "free-roam start / checkpoint load");
    }
    g_hlSettop(L, top);
}

// developer tests panel (mgsvcs_bike.h bike_body_menu)
static void bike_spawn_menu(void)
{
    if (!g_bikeSpawnProbe)
    {
        ImGui::TextDisabled("Spawn test off ([bike] spawn_probe = 0)");
        return;
    }
    if (ImGui::Button("Spawn test: move a far 4WD next to Snake (free roam)##bikespawn"))
    {
        InterlockedExchange(&g_bsReq, 1);
    }
    DWORD tick = g_bsTick;
    if (tick == 0)
    {
        ImGui::TextDisabled(g_bsArmed ? "spawn test: armed, waiting for the mission's update (reload the checkpoint)"
                                      : "spawn test: Lua not reached yet (start or reload free roam)");
    }
    else
    {
        ImGui::TextDisabled("spawn test: ready (Lua polled %.1f s ago); results in mgsvcs_core.log, \"bike spawn:\"",
            (double)(GetTickCount() - tick) / 1000.0);
    }
}

// main bike section (mgsvcs_bike.h bike_menu_section): the extra bike
static void bike_spawn_main_menu(void)
{
    if (!g_bikeSpawnProbe)
    {
        return;
    }
    ImGui::SeparatorText("Extra motorcycle (free roam)");
    bike_idroid_menu();
    int a = bs_pack_installed(0, 0), m = bs_pack_installed(1, 0);
    if (!g_bsExtra)
    {
        ImGui::TextDisabled("off ([bike] extra = 0)");
        return;
    }
    if (!a && !m)
    {
        ImGui::TextDisabled("bike packs not installed (SnakeBite: mgsvcs_bike_afgh / mgsvcs_bike_mafr)");
        if (ImGui::SmallButton("Check again##bikespawn"))
        {
            bs_pack_installed(0, 1);
            bs_pack_installed(1, 1);
        }
        return;
    }
    // the mission at the last Lua poll; a poll older than 3 s = title / loading / paused: let the press through (Lua
    // answers it when it runs)
    LONG mission = g_bsMission;
    DWORD tick = g_bsTick;
    const bool known = mission != 0 && tick != 0 && GetTickCount() - tick < 3000;
    const bool story = known && mission != 30010 && mission != 30020;
    if (story)
    {
        ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.3f, 1.0f), "Free roam only: this is mission %ld (a story mission).", mission);
        ImGui::TextWrapped("Go to the ACC (helicopter), choose Free Roam, then Afghanistan or Africa.");
    }
    ImGui::BeginDisabled(story);
    if (ImGui::Button("Spawn the motorcycle next to Snake##bikespawn"))
    {
        InterlockedExchange(&g_bsReq, 2);
    }
    ImGui::EndDisabled();
    char last[200];
    AcquireSRWLockShared(&g_bsLastLock);
    strcpy_s(last, sizeof(last), g_bsLast);
    ReleaseSRWLockShared(&g_bsLastLock);
    if (last[0])
    {
        ImGui::TextWrapped("%s", last);
    }
    LONG pm = g_bsPackMission;
    ImGui::TextDisabled("installed: Afghanistan %s, Africa %s; last free roam loaded: %s", a ? "yes" : "no", m ? "yes" : "no",
        pm == 30010 ? "Afghanistan" : (pm == 30020 ? "Africa" : "none yet (start free roam after the game starts)"));
}

// hand the menus to the bike layer (mgsvcs_bike.h calls them through these pointers)
static const int g_bsMenuReg = (g_bikeSpawnMenuFn = bike_spawn_menu, g_bikeSpawnMainMenuFn = bike_spawn_main_menu, 0);

#include "mgsvcs_bike_idroid.h"   // the iDroid delivers the motorcycle
