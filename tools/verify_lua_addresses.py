"""Static check of a Lua C API address table against mgsvtpp.exe (no disassembler).

Input: IHHook's generated address header (mgsvtpp_adresses_<ver>.h) and,
optionally, its pattern header (mgsvtpp_patterns.h). IHHook is MIT
(TinManTex/IHHook, kapuragu fork); we only read its tables.

Checks per lua_/luaL_ entry:
  pdata   address is a function start in the exe's exception table (.pdata)
  pattern IHHook's byte pattern matches at that address (and how often in .text)
  calls   expected Lua 5.1 callees appear as direct E8/E9 calls in the body
  idx     index-taking API functions call index2adr (taken from lua_pushvalue)
  strings expected Lua 5.1 literals are referenced rip-relative from the body
  bytes   expected TValue-tag stores for the push functions (x64 Lua 5.1 layout)

Usage:
  python -I tools/verify_lua_addresses.py <exe> <addresses.h> [patterns.h] [--md out.md]
"""
import re
import struct
import sys

IMAGE_BASE_DEFAULT = 0x140000000
BODY_MAX = 0x400  # bytes scanned per function when .pdata end is missing

# Lua 5.1 lapi/lauxlib relationships that survive compilation (checked loosely:
# a callee may be inlined, so a miss is a warning, a wrong hit is not possible).
EXPECT_CALLS = {
    "luaL_newstate": ["lua_newstate"],
    "luaL_checklstring": ["lua_tolstring"],
    "luaL_optlstring": ["luaL_checklstring"],
    "luaL_checknumber": ["lua_tonumber"],
    "luaL_checkinteger": ["lua_tointeger"],
    "luaL_optinteger": ["lua_tointeger"],  # luaL_checkinteger inlined
    "luaL_typerror": ["luaL_argerror"],
    "luaL_checkoption": ["luaL_argerror"],
    "luaL_loadbuffer": ["lua_load"],
    "luaL_loadfile": ["lua_load"],
    "luaL_error": ["luaL_where", "lua_pushvfstring", "lua_concat", "lua_error"],
    "luaL_argerror": ["lua_getstack", "lua_getinfo", "luaL_error"],
    "luaL_callmeta": ["luaL_getmetafield", "lua_call"],
    "luaL_checkudata": ["lua_touserdata", "lua_getmetatable", "lua_rawequal"],
    "luaL_openlibs": ["lua_pushcclosure", "lua_pushstring", "lua_call"],
    "luaL_where": ["lua_getstack", "lua_getinfo", "lua_pushfstring"],
}
EXPECT_STRINGS = {
    "luaL_argerror": ["bad argument #%d (%s)"],
    "luaL_typerror": ["%s expected, got %s"],
    "luaL_checkoption": ["invalid option '%s'"],
    "luaL_checkstack": ["stack overflow (%s)"],
    "luaL_checkany": ["value expected"],
    "luaL_where": ["%s:%d: "],
    "luaL_loadfile": ["=stdin", "@%s"],
}
INDEX_FUNCS = {
    "lua_pushvalue", "lua_remove", "lua_insert", "lua_replace", "lua_isnumber",
    "lua_isstring", "lua_iscfunction", "lua_type", "lua_rawequal", "lua_lessthan",
    "lua_tonumber", "lua_tointeger", "lua_toboolean", "lua_tolstring", "lua_objlen",
    "lua_tocfunction", "lua_touserdata", "lua_tothread", "lua_topointer",
    "lua_gettable", "lua_getfield", "lua_rawget", "lua_rawgeti", "lua_getmetatable",
    "lua_getfenv", "lua_settable", "lua_setfield", "lua_rawset", "lua_rawseti",
    "lua_setmetatable", "lua_setfenv", "lua_next", "lua_getupvalue", "lua_setupvalue",
    "lua_pcall",  # errfunc index
}
# push functions: L->top at [L+0x10]; TValue = 16 bytes, tag at +8.
# LUA_TNIL 0, TBOOLEAN 1, TLIGHTUSERDATA 2, TNUMBER 3.
EXPECT_BYTES = {
    "lua_pushnil": [bytes.fromhex("C7400800000000"), bytes.fromhex("4883411010")],
    "lua_pushboolean": [bytes.fromhex("C7400801000000")],
    "lua_pushlightuserdata": [bytes.fromhex("C7400802000000")],
    "lua_pushnumber": [bytes.fromhex("C7400803000000")],
    "lua_pushinteger": [bytes.fromhex("C7400803000000")],
    "lua_settop": [bytes.fromhex("44894808"), bytes.fromhex("4883411010")],  # setnil loop
    "lua_createtable": [bytes.fromhex("C7430805000000")],  # LUA_TTABLE 5
}


class PE:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        nsec = struct.unpack_from("<H", d, pe + 6)[0]
        optsz = struct.unpack_from("<H", d, pe + 20)[0]
        opt = pe + 24
        self.base = struct.unpack_from("<Q", d, opt + 24)[0]
        # data directory 3 = exception (.pdata)
        exc_rva, exc_sz = struct.unpack_from("<II", d, opt + 112 + 3 * 8)
        self.sections = []
        s = opt + optsz
        for i in range(nsec):
            name = d[s:s + 8].rstrip(b"\0").decode("ascii", "replace")
            vsz, va, rsz, raw = struct.unpack_from("<IIII", d, s + 8)
            chars = struct.unpack_from("<I", d, s + 36)[0]
            self.sections.append((name, va, max(vsz, rsz), raw, rsz, chars))
            s += 40
        self.funcs = {}
        off = self.rva_to_off(exc_rva)
        for i in range(exc_sz // 12):
            b, e, _ = struct.unpack_from("<III", d, off + i * 12)
            if b and b not in self.funcs:
                self.funcs[b] = e

    def section_of(self, rva):
        for sec in self.sections:
            if sec[1] <= rva < sec[1] + sec[2]:
                return sec
        return None

    def rva_to_off(self, rva):
        sec = self.section_of(rva)
        if not sec or rva - sec[1] >= sec[4]:
            return None
        return sec[3] + rva - sec[1]

    def read(self, rva, n):
        off = self.rva_to_off(rva)
        return None if off is None else self.data[off:off + n]

    def cstring(self, rva, maxlen=128):
        b = self.read(rva, maxlen)
        if not b or b"\0" not in b:
            return None
        s = b.split(b"\0", 1)[0]
        return s.decode("latin-1") if s and all(32 <= c < 127 for c in s) else None


def parse_table(path, value_re):
    out = {}
    for line in open(path, encoding="utf-8", errors="replace"):
        if line.lstrip().startswith("//"):
            continue
        m = re.search(r'\{"(\w+)",\s*' + value_re + r"\}", line)
        if m:
            out[m.group(1)] = m.group(2)
    return out


def pattern_regex(p):
    parts = []
    for tok in p.split():
        parts.append(b"." if tok == "?" else re.escape(bytes([int(tok, 16)])))
    return re.compile(b"".join(parts), re.S)


def body(pe, rva, next_rva=None):
    # .pdata can describe only the first chunk of a split function, so the
    # window runs to the next listed address instead (capped).
    n = BODY_MAX if next_rva is None else max(0x20, min(next_rva - rva, BODY_MAX))
    return pe.read(rva, n) or b""


def direct_calls(rva, code):
    out = set()
    for i in range(len(code) - 4):
        if code[i] == 0xE8:
            rel = struct.unpack_from("<i", code, i + 1)[0]
            out.add(rva + i + 5 + rel)
        elif code[i] == 0xE9 and i + 5 <= len(code):  # tail call
            rel = struct.unpack_from("<i", code, i + 1)[0]
            out.add(rva + i + 5 + rel)
    return out


def rip_strings(pe, rva, code):
    out = set()
    for i in range(len(code) - 6):
        # lea r64, [rip+disp32]: REX.W(48/4C) 8D modrm(mod=00, rm=101)
        if code[i] in (0x48, 0x4C) and code[i + 1] == 0x8D and (code[i + 2] & 0xC7) == 0x05:
            disp = struct.unpack_from("<i", code, i + 3)[0]
            s = pe.cstring(rva + i + 7 + disp)
            if s:
                out.add(s)
    return out


def main():
    args = [a for a in sys.argv[1:] if not a.startswith("--")]
    md = sys.argv[sys.argv.index("--md") + 1] if "--md" in sys.argv else None
    if md in args:
        args.remove(md)
    exe, addr_h = args[0], args[1]
    pat_h = args[2] if len(args) > 2 else None

    pe = PE(exe)
    table = {k: int(v, 16) for k, v in parse_table(addr_h, r"(0x[0-9a-fA-F]+)").items()
             if k.startswith(("lua_", "luaL_"))}
    pats = parse_table(pat_h, r'"([0-9A-Fa-f ?]+)"') if pat_h else {}
    # code section(s): executable flag (this exe names its code .xtext)
    code_secs = [s for s in pe.sections if s[5] & 0x20000000]
    text_bytes = b"".join(pe.data[s[3]:s[3] + s[4]] for s in code_secs)
    starts = sorted(v - pe.base for v in table.values())
    nxt = {a: (starts[i + 1] if i + 1 < len(starts) else None) for i, a in enumerate(starts)}
    index2adr = None
    if "lua_pushvalue" in table:
        r0 = table["lua_pushvalue"] - pe.base
        c = pe.read(r0, 0x20)
        i = c.find(bytes([0xE8]))
        if i >= 0:
            index2adr = r0 + i + 5 + struct.unpack_from("<i", c, i + 1)[0]

    rows = []
    confirmed_by_caller = {}
    for name, va in table.items():
        rva = va - pe.base
        sec = pe.section_of(rva)
        r = {"name": name, "va": va, "sec": sec[0] if sec else "-",
             "pdata": rva in pe.funcs, "notes": []}
        code = body(pe, rva, nxt.get(rva))
        if name in pats:
            rx = pattern_regex(pats[name])
            at = bool(rx.match(pe.read(rva, 256) or b""))
            hits = sum(1 for _ in rx.finditer(text_bytes)) if at else 0
            r["pattern"] = f"{'match' if at else 'NO'}{f' ({hits}x)' if at else ''}"
        else:
            r["pattern"] = "-"
        checks = 0
        fails = 0
        if name in EXPECT_CALLS:
            calls = direct_calls(rva, code)
            for callee in EXPECT_CALLS[name]:
                if callee not in table:
                    continue
                checks += 1
                if table[callee] - pe.base not in calls:
                    fails += 1
                    r["notes"].append(f"no call {callee}")
                else:
                    confirmed_by_caller.setdefault(callee, []).append(name)
        if name in EXPECT_STRINGS:
            strs = rip_strings(pe, rva, code)
            for s in EXPECT_STRINGS[name]:
                checks += 1
                if s not in strs:
                    fails += 1
                    r["notes"].append(f"no str '{s}'")
        if index2adr is not None and name in INDEX_FUNCS:
            checks += 1
            if index2adr not in direct_calls(rva, code):
                fails += 1
                r["notes"].append("no call index2adr (may be inlined)")
        if name in EXPECT_BYTES:
            for b in EXPECT_BYTES[name]:
                checks += 1
                if b not in code:
                    fails += 1
                    r["notes"].append(f"no bytes {b.hex()}")
        r["sem"] = "-" if not checks else f"{checks - fails}/{checks}"
        r["exec"] = bool(sec and sec[5] & 0x20000000)
        rows.append(r)

    for r in rows:
        if r["sem"] == "-" and r["name"] in confirmed_by_caller:
            r["sem"] = "via caller"
            r["notes"].append("called by " + ", ".join(confirmed_by_caller[r["name"]]))
    ok = [r for r in rows if r["exec"] and "/" in r["sem"] and r["sem"].split("/")[0] == r["sem"].split("/")[1]]
    lines = [f"exe: {exe}", f"image base 0x{pe.base:x}, .pdata functions {len(pe.funcs)}",
             f"index2adr (from lua_pushvalue) = {hex(index2adr + pe.base) if index2adr is not None else '-'}",
             f"entries {len(rows)}, with semantic checks all passing {len(ok)} / "
             f"{sum(1 for r in rows if r['sem'] not in ('-', 'via caller'))} checked, "
             f"{sum(1 for r in rows if r['sem'] == 'via caller')} more confirmed as a checked caller's callee", "",
             "| function | address | section | .pdata start | IHHook pattern | semantic | notes |",
             "|---|---|---|---|---|---|---|"]
    for r in rows:
        lines.append(f"| `{r['name']}` | 0x{r['va']:x} | {r['sec']} | {'yes' if r['pdata'] else 'NO'} | "
                     f"{r['pattern']} | {r['sem']} | {'; '.join(r['notes'])} |")
    out = "\n".join(lines)
    print(out)
    if md:
        open(md, "w", encoding="utf-8").write(out + "\n")


if __name__ == "__main__":
    main()
