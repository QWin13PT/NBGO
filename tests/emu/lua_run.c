/* Tiny Lua 5.1.5 runner for the offline Lua tests: lua_run <test.lua> <chunk.lua> sets the global CHUNK and runs
   the test. Declares the few API functions it uses (signatures as in Lua 5.1.5's lua.h / lauxlib.h / lualib.h), so it
   builds against Lua objects compiled from the official source (lua.org, MIT). */
#include <stdio.h>
#include <stddef.h>

typedef struct lua_State lua_State;
lua_State* luaL_newstate(void);
void luaL_openlibs(lua_State* L);
int luaL_loadfile(lua_State* L, const char* filename);
int lua_pcall(lua_State* L, int nargs, int nresults, int errfunc);
const char* lua_tolstring(lua_State* L, int idx, size_t* len);
void lua_pushstring(lua_State* L, const char* s);
void lua_setfield(lua_State* L, int idx, const char* k);
void lua_close(lua_State* L);
#define LUA_GLOBALSINDEX (-10002)

int main(int argc, char** argv)
{
    lua_State* L;
    int err;
    if (argc != 3)
    {
        fprintf(stderr, "usage: lua_run <test.lua> <chunk.lua>\n");
        return 2;
    }
    L = luaL_newstate();
    luaL_openlibs(L);
    lua_pushstring(L, argv[2]);
    lua_setfield(L, LUA_GLOBALSINDEX, "CHUNK");
    err = luaL_loadfile(L, argv[1]) || lua_pcall(L, 0, 0, 0);
    if (err)
    {
        fprintf(stderr, "lua error: %s\n", lua_tolstring(L, -1, NULL));
    }
    lua_close(L);
    return err ? 1 : 0;
}
