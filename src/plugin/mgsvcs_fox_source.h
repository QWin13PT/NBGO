// Fox's own shader source, taken at runtime from the bytecode the game hands to CreatePixelShader (ADR-0062 W3). Fox ships
// its shaders with SDBG debug info: the chunk holds the whole preprocessed HLSL as plain text (Shift-JIS comments),
// preceded by the file's path and followed by a symbol table (one line, no newline). Nothing of Fox's is kept in this
// repository: the plugin reads it from the player's own game, patches it, compiles it (mgsvcs_wall_relief.h).
// Shared by the plugin and tests/emu/blinn_ps_emu.cpp. Needs only <string> and <string.h>.
#pragma once
#include <string.h>
#include <string>

// The HLSL text of a DXBC blob's SDBG chunk; 0 when the blob has none. The longest run without NUL bytes in the chunk is
// the main source (tools/dxbc_source.py); its first line is the file's path and its last line the symbol table.
static int fox_source_from_dxbc(const void* blob, size_t n, std::string& out)
{
    const unsigned char* b = (const unsigned char*)blob;
    if (b == NULL || n < 32 || memcmp(b, "DXBC", 4) != 0)
    {
        return 0;
    }
    unsigned count = 0;
    memcpy(&count, b + 28, 4);
    if (32 + (size_t)count * 4 > n)
    {
        return 0;
    }
    for (unsigned k = 0; k < count; ++k)
    {
        unsigned off = 0, size = 0;
        memcpy(&off, b + 32 + k * 4, 4);
        if ((size_t)off + 8 > n || memcmp(b + off, "SDBG", 4) != 0)
        {
            continue;
        }
        memcpy(&size, b + off + 4, 4);
        const unsigned char* c = b + off + 8;
        size_t len = (size_t)off + 8 + size <= n ? size : n - off - 8;
        size_t best = 0, bestAt = 0, run = 0;
        for (size_t i = 0; i <= len; ++i)
        {
            if (i == len || c[i] == 0)
            {
                if (run > best)
                {
                    best = run;
                    bestAt = i - run;
                }
                run = 0;
            }
            else
            {
                ++run;
            }
        }
        if (best < 200)
        {
            return 0;
        }
        std::string s((const char*)c + bestAt, best);
        size_t first = s.find('\n');
        size_t last = s.rfind('\n');
        if (first == std::string::npos || last == std::string::npos || last <= first)
        {
            return 0;
        }
        out = s.substr(first + 1, last - first);   // without the path line and the symbol table
        return 1;
    }
    return 0;
}
