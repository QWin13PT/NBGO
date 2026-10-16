"""Write one C string constant (e.g. kDogLuaChunk) from a header to a file, with the C escapes decoded.

Usage: python tests/emu/extract_c_string.py src/plugin/mgsvcs_dog.h kDogLuaChunk out.lua
"""
import ast
import re
import sys


def main() -> None:
    src, name, out = sys.argv[1:4]
    text = open(src, encoding="utf-8").read()
    m = re.search(r"static const char " + re.escape(name) + r"\[\] =(.*?);\n", text, re.S)
    if not m:
        raise SystemExit(f"{name} not found in {src}")
    parts = re.findall(r'"((?:[^"\\]|\\.)*)"', m.group(1))
    open(out, "w", encoding="utf-8", newline="\n").write("".join(ast.literal_eval('"' + p + '"') for p in parts))
    print(f"{name}: {sum(1 for _ in parts)} lines -> {out}")


if __name__ == "__main__":
    main()
