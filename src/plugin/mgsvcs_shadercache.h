// Shader bytecode cache for the core's own shaders (lighting, voxels, AO, GI, shadows...), the same scheme as the water
// cache (mgsvcs_water.h): every launch compiled ~40 shaders from source with D3DCompile (voxel lamps alone 8-9 s), so the game
// loaded slowly. sc_D3DCompile has D3DCompile's signature; the bytecode is kept in mgsvcs_cache\core_<key>.cso (game folder,
// created at runtime, safe to delete) under a key of the source text, its name, the macros, entry, target, flags and - when
// includes are allowed - every .hlsli in mgsvcs_shaders\. A redeploy that changes a shader or an include misses once; a warm
// launch compiles nothing. [core] shader_cache = 0 compiles every launch (as before).
// Included from mgsvcs_core.cpp right after read_whole_file.
#pragma once

static int g_scEnable = 1;
static SRWLOCK g_scLock = SRWLOCK_INIT;
static uint64_t g_scIncludeHash = 0;
static int g_scIncludeHashed = 0;
static volatile LONG g_scHits = 0;
static volatile LONG g_scMisses = 0;

static uint64_t sc_hash(uint64_t h, const void* data, size_t n)
{
    const unsigned char* p = (const unsigned char*)data;
    for (size_t i = 0; i < n; ++i)
    {
        h ^= p[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static uint64_t sc_include_hash(void)
{
    AcquireSRWLockExclusive(&g_scLock);
    if (!g_scIncludeHashed)
    {
        uint64_t h = 1469598103934665603ULL;
        WIN32_FIND_DATAA fd;
        HANDLE f = FindFirstFileA("mgsvcs_shaders\\*.hlsli", &fd);
        if (f != INVALID_HANDLE_VALUE)
        {
            do
            {
                char p[200];
                sprintf_s(p, sizeof(p), "mgsvcs_shaders\\%s", fd.cFileName);
                char* s = read_whole_file(p);
                h = sc_hash(h, fd.cFileName, strlen(fd.cFileName));
                if (s != NULL)
                {
                    h = sc_hash(h, s, strlen(s));
                    free(s);
                }
            } while (FindNextFileA(f, &fd));
            FindClose(f);
        }
        g_scIncludeHash = h;
        g_scIncludeHashed = 1;
    }
    uint64_t r = g_scIncludeHash;
    ReleaseSRWLockExclusive(&g_scLock);
    return r;
}

static ID3DBlob* sc_load(const char* path)
{
    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return NULL;
    }
    DWORD size = GetFileSize(h, NULL);
    ID3DBlob* blob = NULL;
    if (size != INVALID_FILE_SIZE && size > 0 && size < 8 * 1024 * 1024 && SUCCEEDED(D3DCreateBlob(size, &blob)))
    {
        DWORD nread = 0;
        if (!ReadFile(h, blob->GetBufferPointer(), size, &nread, NULL) || nread != size)
        {
            blob->Release();
            blob = NULL;
        }
    }
    CloseHandle(h);
    return blob;
}

static void sc_store(const char* path, ID3DBlob* blob)
{
    char tmp[220];
    CreateDirectoryA("mgsvcs_cache", NULL);
    sprintf_s(tmp, sizeof(tmp), "%s.%lu.tmp", path, (unsigned long)GetCurrentThreadId());
    HANDLE h = CreateFileA(tmp, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    if (h == INVALID_HANDLE_VALUE)
    {
        return;
    }
    DWORD nw = 0;
    BOOL ok = WriteFile(h, blob->GetBufferPointer(), (DWORD)blob->GetBufferSize(), &nw, NULL) &&
        nw == (DWORD)blob->GetBufferSize();
    CloseHandle(h);
    // written under a temporary name and renamed: a crash mid-write never leaves a truncated entry behind
    if (!ok || !MoveFileExA(tmp, path, MOVEFILE_REPLACE_EXISTING))
    {
        DeleteFileA(tmp);
    }
}

static HRESULT sc_D3DCompile(LPCVOID src, SIZE_T len, LPCSTR name, const D3D_SHADER_MACRO* macros, ID3DInclude* include,
    LPCSTR entry, LPCSTR target, UINT flags1, UINT flags2, ID3DBlob** code, ID3DBlob** errors)
{
    char cpath[200];
    cpath[0] = 0;
    if (errors != NULL)
    {
        *errors = NULL;
    }
    if (g_scEnable && code != NULL)
    {
        uint64_t key = include != NULL ? sc_include_hash() : 1469598103934665603ULL;
        key = sc_hash(key, src, len);
        if (name != NULL)
        {
            key = sc_hash(key, name, strlen(name));
        }
        key = sc_hash(key, "|", 1);
        key = sc_hash(key, entry, strlen(entry));
        key = sc_hash(key, "|", 1);
        key = sc_hash(key, target, strlen(target));
        key = sc_hash(key, &flags1, sizeof(flags1));
        key = sc_hash(key, &flags2, sizeof(flags2));
        for (const D3D_SHADER_MACRO* m = macros; m != NULL && m->Name != NULL; ++m)
        {
            key = sc_hash(key, m->Name, strlen(m->Name));
            key = sc_hash(key, "=", 1);
            if (m->Definition != NULL)
            {
                key = sc_hash(key, m->Definition, strlen(m->Definition));
            }
            key = sc_hash(key, ";", 1);
        }
        sprintf_s(cpath, sizeof(cpath), "mgsvcs_cache\\core_%016llx.cso", (unsigned long long)key);
        ID3DBlob* blob = sc_load(cpath);
        if (blob != NULL)
        {
            *code = blob;
            if (InterlockedIncrement(&g_scHits) == 1)
            {
                log_core("mgsvcs_core: shader cache in use (mgsvcs_cache\\core_*.cso)");
            }
            return S_OK;
        }
    }
    LARGE_INTEGER f, t0, t1;
    QueryPerformanceFrequency(&f);
    QueryPerformanceCounter(&t0);
    HRESULT hr = D3DCompile(src, len, name, macros, include, entry, target, flags1, flags2, code, errors);
    QueryPerformanceCounter(&t1);
    if (SUCCEEDED(hr) && cpath[0] != 0 && code != NULL && *code != NULL)
    {
        sc_store(cpath, *code);
    }
    InterlockedIncrement(&g_scMisses);
    char line[300];
    sprintf_s(line, sizeof(line), "mgsvcs_core: compiled %s (%s %s) in %.0f ms%s", name != NULL ? name : "(inline)", entry,
        target, (double)(t1.QuadPart - t0.QuadPart) * 1000.0 / (double)f.QuadPart,
        cpath[0] != 0 ? ", cached for the next launch" : "");
    log_core(line);
    return hr;
}
