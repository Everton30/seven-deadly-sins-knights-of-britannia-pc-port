/* The core's runtime.c still calls the resolvers of the first three ports by name
 * (ps4_core KNOWN_ISSUES #7: the RuntimeGame table is not wired yet). This port does not carry
 * their game files, so their resolvers answer nothing; what Knights of Britannia reuses from them
 * lives in runtime_kob*.c (with the origin noted) and runtime_gr2_audio3d.c (Audio3d). */
#include "runtime.h"

uintptr_t runtime_tlg_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_gr2_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_gr2_np_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_gr2_font_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_gr2_json_resolve(const char *name) { (void)name; return 0; }
uintptr_t runtime_infamous_resolve(const char *name) { (void)name; return 0; }
