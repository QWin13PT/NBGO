# Lua 5.1 C API addresses, mgsvtpp.exe 1.0.15.4 (EN) — verified 2026-10-13

Source table: IHHook (MIT; TinManTex/IHHook, kapuragu fork, `IHHook/hooks/mgsvtpp_adresses_1_0_15_4_en.h`, master as of 2026-10-13). Addresses are absolute VAs with image base 0x140000000.
Checked statically with `python -I tools/verify_lua_addresses.py <exe> <addresses.h> <patterns.h>` against the Steam `mgsvtpp.exe` and the `mgsvtpp_offline.exe` copy. Both give identical results.

How to read the columns:
- **.pdata start:** the address begins a function in the exe's exception table. Small leaf functions (`lua_pushnil`…) have no entry, so "NO" there is normal.
- **IHHook pattern:** IHHook's byte pattern rarely matches, because it was written with different instruction encodings for the same instructions (e.g. `48 89 D7` vs the exe's `48 8B FA`, both `mov rdi,rdx`). So it is not evidence either way.
- **semantic:** these are our checks. Expected Lua 5.1 callees are called at the listed addresses. Lua's own literals are referenced (`"bad argument #%d (%s)"`, `"=stdin"`, `"%s:%d: "`…). Index-taking functions call `index2adr` (0x141a136a0, read from `lua_pushvalue`). Push functions store the right type tag (x64 layout: `L->top` at +0x10, `L->base` +0x18, TValue tag at +8).
- **via caller:** confirmed because a checked function calls it at exactly that address.

Known discrepancy: IHHook's `lua_newstate` (0x141a16510) is the inner 3-argument function. The real 2-argument `lua_newstate` is 0x141a16500 (`xor r8d,r8d; jmp 0x141a16510`), which is what `luaL_newstate` calls. We don't use it.
`lua_cpcall` (0x140bf2e90) sits outside the Lua code range and is unchecked. We don't use it.

image base 0x140000000, .pdata functions 141291
index2adr (from lua_pushvalue) = 0x141a136a0
entries 95, with semantic checks all passing 59 / 60 checked, 11 more confirmed as a checked caller's callee

| function | address | section | .pdata start | IHHook pattern | semantic | notes |
|---|---|---|---|---|---|---|
| `lua_newstate` | 0x141a16510 | .xtext | yes | NO | - |  |
| `lua_close` | 0x141a16480 | .xtext | yes | match (1x) | - |  |
| `lua_newthread` | 0x141a11550 | .xtext | yes | NO | - |  |
| `lua_atpanic` | 0x141a10ca0 | .xtext | NO | match (1x) | - |  |
| `lua_settop` | 0x141a11f70 | .xtext | NO | match (1x) | 2/2 |  |
| `lua_pushvalue` | 0x141a119d0 | .xtext | yes | NO | 1/1 |  |
| `lua_remove` | 0x141a11c20 | .xtext | yes | NO | 1/1 |  |
| `lua_insert` | 0x141a11390 | .xtext | yes | NO | 1/1 |  |
| `lua_replace` | 0x141a11c70 | .xtext | yes | NO | 1/1 |  |
| `lua_checkstack` | 0x141a10d10 | .xtext | yes | NO | - |  |
| `lua_xmove` | 0x141a12350 | .xtext | NO | NO | - |  |
| `lua_isnumber` | 0x141a11410 | .xtext | yes | NO | 1/1 |  |
| `lua_isstring` | 0x141a11440 | .xtext | yes | NO | 1/1 |  |
| `lua_iscfunction` | 0x141a113e0 | .xtext | yes | match (1x) | 1/1 |  |
| `lua_type` | 0x141a12300 | .xtext | yes | NO | 1/1 |  |
| `lua_rawequal` | 0x141a11a50 | .xtext | yes | NO | 1/1 |  |
| `lua_lessthan` | 0x141a114b0 | .xtext | yes | NO | 1/1 |  |
| `lua_tonumber` | 0x141a121f0 | .xtext | yes | NO | 1/1 |  |
| `lua_tointeger` | 0x141a12120 | .xtext | yes | NO | 1/1 |  |
| `lua_toboolean` | 0x141a120c0 | .xtext | yes | match (1x) | 1/1 |  |
| `lua_tolstring` | 0x141a12150 | .xtext | yes | NO | 1/1 |  |
| `lua_objlen` | 0x141a11640 | .xtext | yes | NO | 1/1 |  |
| `lua_tocfunction` | 0x141a120f0 | .xtext | yes | match (1x) | 1/1 |  |
| `lua_touserdata` | 0x141a122c0 | .xtext | yes | match (1x) | 1/1 |  |
| `lua_tothread` | 0x141a122a0 | .xtext | yes | match (1x) | 1/1 |  |
| `lua_topointer` | 0x141a12230 | .xtext | yes | NO | 1/1 |  |
| `lua_pushnil` | 0x141a11930 | .xtext | NO | match (1x) | 2/2 |  |
| `lua_pushnumber` | 0x141a11950 | .xtext | NO | match (1x) | 1/1 |  |
| `lua_pushinteger` | 0x141a11880 | .xtext | NO | match (1x) | 1/1 |  |
| `lua_pushlstring` | 0x141a118c0 | .xtext | yes | NO | - |  |
| `lua_pushstring` | 0x141a11970 | .xtext | NO | match (1x) | via caller | called by luaL_openlibs |
| `lua_pushvfstring` | 0x141a11a00 | .xtext | yes | NO | via caller | called by luaL_error |
| `lua_pushfstring` | 0x141a11830 | .xtext | yes | match (1x) | via caller | called by luaL_where |
| `lua_pushcclosure` | 0x141a11770 | .xtext | yes | match (1x) | via caller | called by luaL_openlibs |
| `lua_pushboolean` | 0x141a11750 | .xtext | NO | NO | 1/1 |  |
| `lua_pushlightuserdata` | 0x141a118a0 | .xtext | NO | match (1x) | 1/1 |  |
| `lua_pushthread` | 0x141a119a0 | .xtext | NO | match (1x) | - |  |
| `lua_gettable` | 0x141a112b0 | .xtext | yes | NO | 1/1 |  |
| `lua_getfield` | 0x141a111e0 | .xtext | yes | NO | 1/1 |  |
| `lua_rawget` | 0x141a11aa0 | .xtext | yes | NO | 1/1 |  |
| `lua_rawgeti` | 0x141a11ae0 | .xtext | yes | NO | 1/1 |  |
| `lua_createtable` | 0x141a10e80 | .xtext | yes | NO | 1/1 |  |
| `lua_newuserdata` | 0x141a11590 | .xtext | yes | NO | - |  |
| `lua_getmetatable` | 0x141a11250 | .xtext | yes | NO | 1/1 |  |
| `lua_getfenv` | 0x141a11160 | .xtext | yes | NO | 1/1 |  |
| `lua_settable` | 0x141a11f40 | .xtext | yes | NO | 1/1 |  |
| `lua_setfield` | 0x141a11e00 | .xtext | yes | NO | 1/1 |  |
| `lua_rawset` | 0x141a11b20 | .xtext | yes | NO | 1/1 |  |
| `lua_rawseti` | 0x141a11ba0 | .xtext | yes | NO | 1/1 |  |
| `lua_setmetatable` | 0x141a11e80 | .xtext | yes | NO | 1/1 |  |
| `lua_setfenv` | 0x141a11d60 | .xtext | yes | NO | 1/1 |  |
| `lua_call` | 0x141a10cc0 | .xtext | yes | match (1x) | via caller | called by luaL_callmeta, luaL_openlibs |
| `lua_pcall` | 0x141a116c0 | .xtext | yes | NO | 1/1 |  |
| `lua_cpcall` | 0x140bf2e90 | .xtext | NO | - | - |  |
| `lua_load` | 0x141a11500 | .xtext | yes | match (1x) | via caller | called by luaL_loadfile, luaL_loadbuffer |
| `lua_dump` | 0x141a10ef0 | .xtext | yes | NO | - |  |
| `lua_resume` | 0x141a13320 | .xtext | yes | NO | - |  |
| `lua_gc` | 0x141a10fb0 | .xtext | yes | match (1x) | - |  |
| `lua_error` | 0x141a10fa0 | .xtext | yes | NO | via caller | called by luaL_error |
| `lua_next` | 0x141a11600 | .xtext | yes | NO | 1/1 |  |
| `lua_concat` | 0x141a10db0 | .xtext | yes | NO | via caller | called by luaL_error |
| `lua_getstack` | 0x141a20d40 | .xtext | NO | NO | via caller | called by luaL_argerror, luaL_where |
| `lua_getinfo` | 0x141a20be0 | .xtext | yes | NO | via caller | called by luaL_argerror, luaL_where |
| `lua_getlocal` | 0x141a20cd0 | .xtext | yes | match (1x) | - |  |
| `lua_setlocal` | 0x141a20df0 | .xtext | yes | match (1x) | - |  |
| `lua_getupvalue` | 0x141a112f0 | .xtext | yes | NO | 1/1 |  |
| `lua_setupvalue` | 0x141a11fd0 | .xtext | yes | match (2x) | 1/1 |  |
| `lua_sethook` | 0x141a20dc0 | .xtext | NO | NO | - |  |
| `luaL_getmetafield` | 0x141a17410 | .xtext | yes | NO | via caller | called by luaL_callmeta |
| `luaL_callmeta` | 0x141a16e80 | .xtext | yes | NO | 2/2 |  |
| `luaL_typerror` | 0x141a18240 | .xtext | yes | match (1x) | 2/2 |  |
| `luaL_argerror` | 0x141a16d70 | .xtext | yes | NO | 4/4 |  |
| `luaL_checklstring` | 0x141a16f90 | .xtext | yes | NO | 1/1 |  |
| `luaL_optlstring` | 0x141a17e20 | .xtext | yes | NO | 1/1 |  |
| `luaL_checknumber` | 0x141a17020 | .xtext | yes | NO | 1/1 |  |
| `luaL_checkinteger` | 0x141a16f40 | .xtext | yes | NO | 1/1 |  |
| `luaL_optinteger` | 0x141a17db0 | .xtext | yes | NO | 1/1 |  |
| `luaL_checkstack` | 0x141a17140 | .xtext | yes | NO | 1/1 |  |
| `luaL_checktype` | 0x141a17180 | .xtext | yes | NO | - |  |
| `luaL_checkany` | 0x141a16f00 | .xtext | yes | NO | 1/1 |  |
| `luaL_newmetatable` | 0x141a17b70 | .xtext | yes | NO | - |  |
| `luaL_checkudata` | 0x141a171c0 | .xtext | yes | NO | 3/3 |  |
| `luaL_where` | 0x141a18170 | .xtext | yes | NO | 4/4 |  |
| `luaL_error` | 0x141a17280 | .xtext | yes | match (1x) | 4/4 |  |
| `luaL_checkoption` | 0x141a17080 | .xtext | yes | NO | 2/2 |  |
| `luaL_loadfile` | 0x141a17910 | .xtext | yes | match (1x) | 3/3 |  |
| `luaL_loadbuffer` | 0x141a178e0 | .xtext | yes | match (1x) | 1/1 |  |
| `luaL_newstate` | 0x141a17bf0 | .xtext | yes | NO | 0/1 | no call lua_newstate |
| `luaL_gsub` | 0x141a17490 | .xtext | yes | match (1x) | - |  |
| `luaL_findtable` | 0x141a172e0 | .xtext | yes | NO | - |  |
| `luaL_prepbuffer` | 0x141a17f10 | .xtext | yes | NO | - |  |
| `luaL_addlstring` | 0x141a16bf0 | .xtext | yes | match (1x) | - |  |
| `luaL_addvalue` | 0x141a16cb0 | .xtext | yes | NO | - |  |
| `luaL_pushresult` | 0x141a17f70 | .xtext | yes | NO | - |  |
| `luaL_openlibs` | 0x141a16980 | .xtext | yes | NO | 3/3 |  |
