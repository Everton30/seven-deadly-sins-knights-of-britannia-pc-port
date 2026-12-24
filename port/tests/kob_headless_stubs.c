/* Headless diagnostics (scripts/kob_headless.sh): the GPU library and the Vulkan check replaced by
 * "absent", so tlg-probe --cpu-only runs the game's CPU side on a machine without the GPU build.
 * The GPU's imports (VideoOut, GnmDriver, event queues) stay unresolved: the game stops at the
 * first one with "STOP: first unsupported PS4 import". Never part of the real build. */
#include "runtime.h"
#include "gpu/tlggpu.h"
#include <string.h>

void tlggpu_register_kernel(void) {}
int tlggpu_init(const TlgGpuConfig *c) { (void)c; return 1; }
void tlggpu_init_headless(const TlgGpuConfig *c) { (void)c; }
uintptr_t tlggpu_resolve(const char *n) { (void)n; return 0; }
int tlggpu_handle_fault(void *u, void *a) { (void)u; (void)a; return 0; }
void tlggpu_dump_guest_writes(void *u) { (void)u; }
int tlggpu_text_input_begin(const char *a, const char *b) { (void)a; (void)b; return 0; }
int tlggpu_text_input_poll(char *o, uint64_t s) { (void)o; (void)s; return 2; }
int tlggpu_save_list_begin(int k, const TlgSaveEntry *e, int c, int f) { (void)k; (void)e; (void)c; (void)f; return 0; }
int tlggpu_save_list_poll(void) { return -2; }
int tlggpu_save_message_begin(int k, int c, uint64_t v, const char *t, int b, const TlgSaveEntry *e) {
    (void)k; (void)c; (void)v; (void)t; (void)b; (void)e; return 0;
}
int tlggpu_save_message_poll(void) { return 2; }
void tlggpu_save_dialog_close(void) {}
void tlggpu_save_progress(int k, int a, int p, const char *t) { (void)k; (void)a; (void)p; (void)t; }
void tlggpu_save_toast(int k) { (void)k; }
int tlggpu_overlay_captures_input(void) { return 0; }
void tlggpu_overlay_notice(const char *t, float s) { (void)t; (void)s; }
int tlggpu_cpu_write(void *d, const void *s, int f, uint64_t n) { (void)d; (void)s; (void)f; (void)n; return 0; }
void tlggpu_mouse_take(TlgGpuMouse *m) { memset(m, 0, sizeof(*m)); }
void tlggpu_input_settings(TlgGpuInputSettings *s) { memset(s, 0, sizeof(*s)); }
void tlggpu_set_wait_hooks(TlgGpuWaitBegin b, TlgGpuWaitEnd e) { (void)b; (void)e; }
void tlggpu_frame_counters(TlgGpuFrameCounters *o) { memset(o, 0, sizeof(*o)); }
void tlggpu_note_open(const char *p) { (void)p; }
const char *tlggpu_render_resolution(void) { return "native"; }
void tlggpu_render_resolution_offered(int o) { (void)o; }
void tlggpu_mouse_pad_hud(int a, float x, float y, int t, int c) { (void)a; (void)x; (void)y; (void)t; (void)c; }
unsigned tlggpu_symbol_count(void) { return 0; }
int vulkan_smoke(void) { return 1; }
/* inFAMOUS menu hooks of the GPU library (probe.c installs them only for that game). */
ABI float tlg_orbs_gain(void *player, float requested) { (void)player; return requested; }
void tlg_orbs_status(int supported) { (void)supported; }
uintptr_t tlg_cheat_flag(unsigned id) { (void)id; return 0; }
uintptr_t tlg_actor_slots_address(void) { return 0; }
void tlg_actor_status(int supported) { (void)supported; }
void tlg_cheat_status(unsigned id) { (void)id; }
uintptr_t tlg_damage_multiplier(int taken) { (void)taken; return 0; }
uintptr_t tlg_orb_pickup_multiplier(unsigned kind) { (void)kind; return 0; }
void tlg_stat_multipliers_status(int damage, int orb_pickup) { (void)damage; (void)orb_pickup; }
