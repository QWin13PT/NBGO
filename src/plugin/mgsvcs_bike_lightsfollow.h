// ARCHIVED 2026-10-25 (human: "since we changed to the matrix system, the gameplay is not as good, especially
// turning / leaning" - reverted to the bone lean: [bike] lights_follow = 0; the beam had not followed yet either).
// Motorcycle side project: the bike's lights follow its drawn lean ([bike] lights_follow; analysis/bike_lights_native.md
// "plugin route"). Recon from two night captures of the stock 4WD (captures/inbox/4wd_night*.rdc, tools/rdc_vehicle_lights.py):
//  - the lit lamp glass (head and tail) = small "lights on" meshes drawn into the G-buffer with a RIGID vertex shader
//    (VS 5f6c711f.., placed by cVSObject's world only, no bones): the plugin's bone lean never moved them, so they floated
//    beside a leaning bike; the halo round them is bloom;
//  - the headlight beam = a spot light (VS dccec69b.. / PS 7014cf23..), the tail = a small point light (VS 69390e70.. /
//    PS 248ad750..), each drawn twice (stencil mark, light) with a 176-byte material buffer b3: row 3 = position in VIEW
//    space, row 5 = spot direction in view space, row 4 colour, rows 6-7 range / cone; fixed rows: row 1 = 0.25 x4,
//    row 8 = (0, 1, 0, 0).
// So: (1) the bike's object uploads (cVSObject, 208 B: rows 0-3 view x world, rows 4-7 world) get world x L - every bike
// mesh leans, skinned or rigid, with no bone lean for the bike; (2) any light upload whose position lies inside the bike's
// outline gets the same turn (position, and direction for a spot). The view matrix comes from the bike's own upload:
// V = (view x world) x world^-1, taken only when it maps the eye (cVSObject row 9) to the origin (not a shadow pass).
// All edits happen in the plugin's Unmap hook before the game's Unmap (the mapped memory is still ours to write).

static float g_lfV[12];        // world -> view (3x4) of the main camera, from the bike's last main-pass upload
static double g_lfVT = -100.0;
static SRWLOCK g_lfLock = SRWLOCK_INIT;

// the lean for an upload now: the value of the frame it belongs to (see bike_same_frame)
static float bike_lf_lean(void)
{
    AcquireSRWLockShared(&g_bikeLock);
    int stepped = bike_same_frame(water_now() - g_bike.t);
    float lean = stepped ? g_bike.leanPrev : g_bike.lean;
    ReleaseSRWLockShared(&g_bikeLock);
    return g_bikeLean ? lean : 0.0f;
}

static int bike_lf_active(void)
{
    return g_bikeLightsFollow && g_bikeLean;
}

// from bike_on_unmap, a bike (kind 1) object upload, f = the 208-byte buffer: latch the view, then lean the world
static void bike_lf_object(float* f)
{
    float vw[12], w[12], winv[12], v[12], e[3];
    memcpy(vw, f, sizeof(vw));        // rows 0-2 of view x world (row 3 = 0 0 0 1)
    memcpy(w, f + 16, sizeof(w));     // rows 4-6 = world
    bike_inv34(w, winv);
    bike_mul34(vw, winv, v);
    bike_pt34(v, f + 36, e);          // the eye in view space: ~0 for the camera's own pass
    if (e[0] * e[0] + e[1] * e[1] + e[2] * e[2] < 0.05f * 0.05f)
    {
        AcquireSRWLockExclusive(&g_lfLock);
        memcpy(g_lfV, v, sizeof(g_lfV));
        g_lfVT = water_now();
        ReleaseSRWLockExclusive(&g_lfLock);
    }
    float lean = bike_lf_lean();
    if (fabsf(lean) < 1e-5f)
    {
        return;
    }
    float L[12], vw2[12], w2[12];
    bike_rotz34(-lean, L);   // the same model-space turn the bone lean used (+ lean = top towards the bike's +X)
    bike_mul34(vw, L, vw2);
    bike_mul34(w, L, w2);
    memcpy(f, vw2, sizeof(vw2));
    memcpy(f + 16, w2, sizeof(w2));
    InterlockedIncrement(&g_lfObjects);
}

// test 1 (2026-10-24, human: "the bike leans but the beam doesn't follow"): diagnostics - where the light buffers come
// from (Map / UpdateSubresource), the view latch's age, and the nearest light to the bike in its own frame
static volatile LONG g_lfVia[2] = { 0, 0 };   // light-signature buffers seen through Map, through UpdateSubresource
static float g_lfNearQ[3] = { 0, 0, 0 };
static float g_lfNearD = 1e9f;
static volatile LONG g_lfSkip[3] = { 0, 0, 0 };   // skipped: no bike / old view, no lean, outside the outline

// from bike_on_unmap, a 176-byte material buffer: a light inside the bike's outline turns with the bike
static void bike_lf_light(float* f)
{
    if (fabsf(f[4] - 0.25f) > 1e-4f || fabsf(f[5] - 0.25f) > 1e-4f || fabsf(f[6] - 0.25f) > 1e-4f ||
        fabsf(f[7] - 0.25f) > 1e-4f || f[32] != 0.0f || f[33] != 1.0f || f[34] != 0.0f || f[35] != 0.0f)
    {
        return;   // not a local light's buffer
    }
    InterlockedIncrement(&g_lfLightSeen);
    float v[12], w[12];
    double vt;
    AcquireSRWLockShared(&g_lfLock);
    memcpy(v, g_lfV, sizeof(v));
    vt = g_lfVT;
    ReleaseSRWLockShared(&g_lfLock);
    AcquireSRWLockShared(&g_bikeLock);
    int ok = bike_on_screen();
    memcpy(w, g_bike.world, sizeof(w));
    ReleaseSRWLockShared(&g_bikeLock);
    if (!ok || water_now() - vt > 0.1)
    {
        InterlockedIncrement(&g_lfSkip[0]);
        return;
    }
    float vinv[12], winv[12], P[3], q[3];
    bike_inv34(v, vinv);
    bike_inv34(w, winv);
    bike_pt34(vinv, f + 12, P);   // view -> world
    bike_pt34(winv, P, q);        // world -> the bike's frame
    float qd = q[0] * q[0] + q[1] * q[1] + q[2] * q[2];
    if (qd < g_lfNearD)
    {
        g_lfNearD = qd;   // diagnostics only: torn writes are harmless
        memcpy(g_lfNearQ, q, sizeof(g_lfNearQ));
    }
    float lean = bike_lf_lean();
    if (fabsf(lean) < 1e-5f)
    {
        InterlockedIncrement(&g_lfSkip[1]);
        return;
    }
    if (!(fabsf(q[0]) < 0.9f && q[2] > -1.7f && q[2] < 1.6f && q[1] > -0.3f && q[1] < 1.9f))
    {
        InterlockedIncrement(&g_lfSkip[2]);
        return;   // not on this bike
    }
    // the bike's turn in view space: T = V W L W^-1 V^-1
    float L[12], t1[12], t2[12], t3[12], T[12];
    bike_rotz34(-lean, L);
    bike_mul34(w, L, t1);
    bike_mul34(t1, winv, t2);
    bike_mul34(v, t2, t3);
    bike_mul34(t3, vinv, T);
    float p2[3], d2[3];
    bike_pt34(T, f + 12, p2);
    f[12] = p2[0];
    f[13] = p2[1];
    f[14] = p2[2];
    float dl = f[20] * f[20] + f[21] * f[21] + f[22] * f[22];
    if (dl > 0.25f)
    {
        bike_dir34(T, f + 20, d2);
        f[20] = d2[0];
        f[21] = d2[1];
        f[22] = d2[2];
    }
    InterlockedIncrement(&g_lfLights);
}

// from HookUpdateSubresource: a whole 176-byte constant buffer written at once -> a patched copy (or NULL: unchanged)
static const void* bike_lf_update(ID3D11Resource* res, const D3D11_BOX* box, const void* data, float* scratch)
{
    if (!bike_armed() || !g_bikeLightsFollow || box != NULL || data == NULL || !g_bike.valid)
    {
        return NULL;
    }
    D3D11_RESOURCE_DIMENSION kind = D3D11_RESOURCE_DIMENSION_UNKNOWN;
    res->GetType(&kind);
    if (kind != D3D11_RESOURCE_DIMENSION_BUFFER)
    {
        return NULL;
    }
    D3D11_BUFFER_DESC bd = {};
    static_cast<ID3D11Buffer*>(res)->GetDesc(&bd);
    if ((bd.BindFlags & D3D11_BIND_CONSTANT_BUFFER) == 0 || bd.ByteWidth != kBikeLightBytes)
    {
        return NULL;
    }
    memcpy(scratch, data, kBikeLightBytes);
    LONG before = g_lfLightSeen;
    bike_lf_light(scratch);
    if (g_lfLightSeen != before)
    {
        InterlockedIncrement(&g_lfVia[1]);
    }
    return scratch;
}

// from bike_note_draw: every 2 s while lights_follow is on
static void bike_lf_frame(double now)
{
    static double logT = 0.0;
    if (!g_bikeLightsFollow || now - logT < 2.0)
    {
        return;
    }
    logT = now;
    double vt;
    AcquireSRWLockShared(&g_lfLock);
    vt = g_lfVT;
    ReleaseSRWLockShared(&g_lfLock);
    char line[400];
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike lights follow: objects leaned %ld; view latch %.2f s old; light buffers seen %ld (176-byte maps %ld, via update %ld), "
                "turned %ld, skipped: no view %ld, no lean %ld, off the bike %ld; nearest light in the bike frame (%.2f, %.2f, %.2f)",
                (long)g_lfObjects, now - vt, (long)g_lfLightSeen, (long)g_lfViaMap, (long)g_lfVia[1], (long)g_lfLights,
                (long)g_lfSkip[0], (long)g_lfSkip[1], (long)g_lfSkip[2], g_lfNearQ[0], g_lfNearQ[1], g_lfNearQ[2]);
    log_core(line);
    g_lfNearD = 1e9f;
}
