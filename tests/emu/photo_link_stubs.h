// Stand-ins for the functions mgsvcs_photo.h declares but the plugin defines elsewhere (mgsvcs_core.cpp after
// mgsvcs_film.h, mgsvcs_photolua.h). Offline photo tests include this right after mgsvcs_photo.h. When photo mode
// gains a new forward declaration, add its stand-in here once.
static int photo_lua_alive(void) { return 0; }
static int photo_lua_paused(void) { return 0; }
static int photo_lua_hud_hidden(void) { return 0; }
static int photo_filter_get(void) { return 0; }
static void photo_filter_set(int) {}
static int photo_intensity_get(void) { return 0; }
static void photo_intensity_set(int) {}
static void photo_film_save(void) {}
static void photo_film_restore(void) {}
