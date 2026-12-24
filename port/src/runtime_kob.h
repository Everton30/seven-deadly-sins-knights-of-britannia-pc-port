/* Shared by the KoB runtime files (runtime_kob*.c). */
#ifndef KOB_RUNTIME_H
#define KOB_RUNTIME_H
#include "runtime.h"
#include <stdint.h>
#include <stdio.h>

/* First call of something is logged once ("Runtime: <what> (KoB)"). */
#define KOB_LOG_ONCE(what) do { static int seen_; \
    if (!__atomic_exchange_n(&seen_,1,__ATOMIC_RELAXED)) printf("Runtime: %s (KoB)\n",what); } while (0)
/* libkernel errors: 0x80020000 | FreeBSD errno. */
#define KERR(n) ((int32_t)(UINT32_C(0x80020000)|(uint32_t)(n)))

/* Sleeps the calling thread, resuming after interruptions. */
void kob_sleep_ns(uint64_t ns);
/* NID of a symbol name as the PS4 dynamic linker computes it (11 characters and NUL). */
void kob_nid(const char *name, char out[12]);
/* 1 when address is inside the guest image (any registered module). */
int kob_guest_address(uintptr_t address);
/* Render resolution (tlg.ini render_resolution, the port menu): the back buffer width of a
 * resolution name ("720p" 1280, "900p" 1600, "1440p" 2560, "1800p" 3200, "4K" 3840), 0 for
 * native (1920x1080) and the names this game does not take. The height is 9/16 of it. */
int kob_render_width(const char *resolution);
/* Writes `width` into the Unity player's two video out widths (MonoAssembliesPS4.prx exports
 * QBbo2kzANmQ and iEfUiWkJ3PI): 1 done, 0 when they do not hold this game's 1920 (left as they
 * are). */
int kob_set_render_width(int32_t *initial_width, int32_t *base_mode_width, int width);

uintptr_t runtime_kob_resolve(const char *name);
uintptr_t runtime_kob_kernel_resolve(const char *name);
uintptr_t runtime_kob_loader_resolve(const char *name);
uintptr_t runtime_kob_signal_resolve(const char *name);
#endif
