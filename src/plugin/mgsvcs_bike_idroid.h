// Motorcycle side project: the iDroid delivers the motorcycle ([bike] idroid_bike; human 2026-10-29: "do the iDroid
// delivery"). Recon (Ghidra bike_idroid_1..4, game Lua):
//  - the vehicle you bring (sortie / iDroid) is the "relief vehicle", a buddy of EntryBuddyType.VEHICLE; light vehicles
//    are no Mother Base resource (always available), the others are captured resources (TruckWest, TankEast ...);
//  - the exe holds the 10 relief packs in one list, built at start-up by FUN_140b3a1e0: /Assets/tpp/pack/vehicle/
//    veh_rl_west_lv, veh_rl_east_lv, _west_trc, _east_trc, _west_wav_machinegun, _west_wav_cannon, _east_wav,
//    _east_wav_rocket, _west_tnk, _east_tnk (.fpk), each stored as Fox's 64-bit path hash (FUN_1400858d0 ->
//    FUN_14003db30(path)) at *(u64**)(exe + 0x2c36a00), count at exe + 0x2c369f8;
//  - the relief block loads list[type - 1] (FUN_140b39340 / FUN_140b3abf0, type = the request's byte +0x2b) every time a
//    relief vehicle is loaded - type 1 = western 4WD, 2 = eastern 4WD (the vehicleTypeIndex numbers our packs use).
// So with the switch on, entries 0 and 1 hold our packs' hashes (mgsvcs_bike_afgh = type 1, mgsvcs_bike_mafr = type 2):
// the 4WD the iDroid brings is the bike, from the next delivery; off puts the game's own hashes back. Nothing is written
// unless the game's own hash of the two 4WD paths equals the stored entries (other exe builds: refused, logged).

static const unsigned long long kBikeIdListRva = 0x2c36a00, kBikeIdCountRva = 0x2c369f8, kBikeIdHashRva = 0x3db30;
typedef unsigned long long (*BikeFoxPathHashFn)(const char*);
static volatile LONG g_idState = 0;   // 0 not checked, 1 verified, 2 refused
static unsigned long long g_idOrig[2] = { 0, 0 }, g_idBike[2] = { 0, 0 };
static int g_idApplied = 0;
static SRWLOCK g_idLock = SRWLOCK_INIT;

static int bike_idroid_hash(BikeFoxPathHashFn fn, const char* path, unsigned long long* out)
{
    __try
    {
        *out = fn(path);
        return 1;
    }
    __except (EXCEPTION_EXECUTE_HANDLER)
    {
        return 0;
    }
}

static void bike_idroid_verify(void)
{
    char line[400];
    unsigned char* exe = (unsigned char*)GetModuleHandleA(NULL);
    unsigned int count = *(unsigned int*)(exe + kBikeIdCountRva);
    unsigned long long* list = *(unsigned long long**)(exe + kBikeIdListRva);
    BikeFoxPathHashFn fn = (BikeFoxPathHashFn)(exe + kBikeIdHashRva);
    unsigned long long w = 0, e = 0, a = 0, m = 0;
    int ok = count >= 2 && count <= 32 && list != NULL &&
             bike_idroid_hash(fn, "/Assets/tpp/pack/vehicle/veh_rl_west_lv.fpk", &w) &&
             bike_idroid_hash(fn, "/Assets/tpp/pack/vehicle/veh_rl_east_lv.fpk", &e) &&
             bike_idroid_hash(fn, kBikeExtraPack[0], &a) && bike_idroid_hash(fn, kBikeExtraPack[1], &m);
    if (!ok || list[0] != w || list[1] != e)
    {
        _snprintf_s(line, sizeof(line), _TRUNCATE,
                    "mgsvcs_core: bike iDroid delivery: REFUSED - the relief-vehicle list is not as expected (count %u, entries "
                    "%016llx %016llx, game hashes of the 4WD packs %016llx %016llx): another game build? (the 4WD stays)",
                    count, list != NULL ? list[0] : 0ull, list != NULL ? list[1] : 0ull, w, e);
        log_core(line);
        InterlockedExchange(&g_idState, 2);
        return;
    }
    g_idOrig[0] = w;
    g_idOrig[1] = e;
    g_idBike[0] = a;
    g_idBike[1] = m;
    _snprintf_s(line, sizeof(line), _TRUNCATE,
                "mgsvcs_core: bike iDroid delivery: relief list verified (%u packs; 4WD west %016llx east %016llx; bike afgh "
                "%016llx mafr %016llx)", count, w, e, a, m);
    log_core(line);
    InterlockedExchange(&g_idState, 1);
}

// from the bike spawn module's Lua tick and the menu: the list follows the switch
static void bike_idroid_apply(void)
{
    if (g_idState == 0)
    {
        AcquireSRWLockExclusive(&g_idLock);
        if (g_idState == 0)
        {
            bike_idroid_verify();
        }
        ReleaseSRWLockExclusive(&g_idLock);
    }
    if (g_idState != 1)
    {
        return;
    }
    int want = g_bikeIdroid && bs_pack_installed(0, 0) && bs_pack_installed(1, 0);
    if (want == g_idApplied)
    {
        return;
    }
    AcquireSRWLockExclusive(&g_idLock);
    unsigned char* exe = (unsigned char*)GetModuleHandleA(NULL);
    unsigned long long* list = *(unsigned long long**)(exe + kBikeIdListRva);
    list[0] = want ? g_idBike[0] : g_idOrig[0];
    list[1] = want ? g_idBike[1] : g_idOrig[1];
    g_idApplied = want;
    ReleaseSRWLockExclusive(&g_idLock);
    log_core(want ? "mgsvcs_core: bike iDroid delivery: ON - the 4WD the iDroid brings is the motorcycle (from the next delivery)"
                  : "mgsvcs_core: bike iDroid delivery: off - the iDroid brings the game's own 4WD again");
}

static void bike_idroid_menu(void)
{
    if (bike_check("iDroid: the 4WD you call in is the motorcycle##bike", "idroid_bike", &g_bikeIdroid))
    {
        bike_idroid_apply();
    }
    if (g_bikeIdroid)
    {
        ImGui::TextDisabled("%s", g_idState == 2 ? "refused: this game build's vehicle list is different (see the log)"
                                  : (g_idApplied ? "on: choose the 4WD in the iDroid (sortie or vehicle delivery)"
                                                 : (bs_pack_installed(0, 0) && bs_pack_installed(1, 0) ? "waiting for the game"
                                                                                                     : "bike packs not installed (SnakeBite)")));
    }
}
