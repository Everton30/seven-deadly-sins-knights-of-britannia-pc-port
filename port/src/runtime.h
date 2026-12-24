#ifndef TLG_RUNTIME_H
#define TLG_RUNTIME_H
#include <stdint.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
/* Detailed log mode (ISS_VERBOSE_LOG=1/2 -> TLG_VERBOSE_LOG): 0 off, else the level. Read once per
 * file; the extra logging of the runtime files is guarded by it, so it costs one test when off. */
static inline int runtime_verbose(void) {
    static int level=-1;
    if (level<0) { const char *e=getenv("TLG_VERBOSE_LOG"); level=e ? atoi(e) : 0; if (level<0) level=0; }
    return level;
}
#ifdef _WIN32
#include "compat_win.h"
/* No signals on Windows: the exception handler resumes the thread in tlg_longjmp
 * (gpu/shim/tlg_toggles.h uses the same buffer type). */
typedef tlg_jmp_buf sigjmp_buf;
#define sigsetjmp(buffer, save) tlg_setjmp(buffer)
#else
#include <setjmp.h>
#endif
/* Recovery point for speculative guest memory reads on this thread (probe.c fault handler). */
extern __thread sigjmp_buf *runtime_fault_recover;
/* Restarts the game (in-game settings menu, render resolution change). */
void runtime_restart(void);
#define ABI __attribute__((sysv_abi))
typedef void (ABI *GuestCallback)(void);
void runtime_start(uint64_t capabilities);
uintptr_t runtime_resolve(const char *name, int is_data);
void runtime_report(void);
/* Called at the end of runtime_report (the loader adds its own counters). */
void runtime_set_report_hook(void (*hook)(void));
/* Called by every guest thread the runtime creates, before its entry (test hooks). */
void runtime_set_thread_start_hook(void (*hook)(void));
void runtime_finalize(void *dso);
uintptr_t runtime_mutex_resolve(const char *name);
void runtime_mutex_report(void);
uintptr_t runtime_memory_resolve(const char *name);
void runtime_memory_report(void);
int runtime_memory_is_mapped(uintptr_t address, uint64_t size);
const char *runtime_import_name(const char *name);
uintptr_t runtime_rwlock_resolve(const char *name);
void runtime_rwlock_report(void);
void runtime_set_libc_tls(const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_module_tls(uint64_t module, const void *data, uint64_t filesz, uint64_t memsz);
void runtime_set_procparam(void *param);
void **runtime_application_heap_api(void);
uintptr_t runtime_thread_resolve(const char *name);
void runtime_thread_report(void);
void runtime_set_main_tls(const void *data, uint64_t filesz, uint64_t memsz, uint64_t align);
void runtime_thread_attach_main(void);
int32_t *runtime_errno(void);
uintptr_t runtime_sema_resolve(const char *name);
void runtime_sema_report(void);
unsigned runtime_sema_waiters(uint32_t id);
uintptr_t runtime_time_resolve(const char *name);
void runtime_content_configure(const uint32_t values[5]);
uintptr_t runtime_content_resolve(const char *name);
void runtime_content_report(void);
typedef struct { const char *name; void *function; } RuntimeExport;
#define RUNTIME_LOOKUP(table, nid) runtime_lookup(table, sizeof(table)/sizeof(*(table)), nid)
const char *runtime_symbol(const char *nid);
uintptr_t runtime_ngs2_trace_bind(const char *nid, uintptr_t address);
/* libSceNgs2 (runtime_ngs2.c): the built-in mixer, unless TLG_NGS2=native links the firmware module. */
int runtime_ngs2_native(void);
uintptr_t runtime_ngs2_resolve(const char *name);
void *runtime_ngs2_function(const char *symbol);
uintptr_t runtime_lookup(const RuntimeExport *table, size_t count, const char *nid);
uintptr_t runtime_kernel_resolve(const char *name);
uintptr_t runtime_file_resolve(const char *name);
uintptr_t runtime_services_resolve(const char *name);
uintptr_t runtime_tlg_resolve(const char *name);
uintptr_t runtime_gr2_resolve(const char *name);
uintptr_t runtime_gr2_np_resolve(const char *name);
uintptr_t runtime_gr2_font_resolve(const char *name);
uintptr_t runtime_gr2_json_resolve(const char *name);
uintptr_t runtime_infamous_resolve(const char *name);
uintptr_t runtime_gr2_audio3d_resolve(const char *name);
/* Knights of Britannia (runtime_kob*.c). */
uintptr_t runtime_kob_resolve(const char *name);
void runtime_gr2_audio3d_report(void);
void runtime_file_report(void);
void runtime_file_configure(const char *app0, const char *user);
int runtime_file_mount(const char *guest, const char *host);
void runtime_file_unmount(const char *guest);
int runtime_file_translate(const char *guest, char *out, size_t size);
int64_t runtime_file_open(const char *path, int flags, int mode);
int64_t runtime_file_close(int fd);
int64_t runtime_file_read(int fd, void *buffer, uint64_t size);
int64_t runtime_file_pread(int fd, void *buffer, uint64_t size, int64_t offset);
int64_t runtime_file_write(int fd, const void *buffer, uint64_t size);
int64_t runtime_file_lseek(int fd, int64_t offset, int whence);
int64_t runtime_file_stat(const char *path, void *guest_stat);
int64_t runtime_file_fstat(int fd, void *guest_stat);
int64_t runtime_file_getdents(int fd, char *buffer, uint64_t size, int64_t *base);
void runtime_thread_keys_cleanup(void);
/* Guest-visible errno values are FreeBSD's. */
int32_t runtime_guest_errno(int host_errno);
void *runtime_low_map(size_t size, int prot);
/* Windows: reserves the PS4 user address range as a placeholder (no-op elsewhere). */
void runtime_memory_reserve(void);
uintptr_t runtime_ajm_resolve(const char *name);
void runtime_ajm_report(void);
/* AjmDecMp3ParseFrame (guest layout). */
typedef struct {
    uint64_t frame_size;
    uint32_t num_channels, samples_per_channel, bitrate, sample_rate, encoder_delay, num_frames, total_samples, ofl_type;
} Mp3Frame;
typedef struct Mp3Decoder Mp3Decoder;
int runtime_mp3_parse(const unsigned char *data, uint32_t size, int parse_ofl, int layer3_only, Mp3Frame *frame);
Mp3Decoder *runtime_mp3_open(void);
void runtime_mp3_close(Mp3Decoder *decoder);
void runtime_mp3_reset(Mp3Decoder *decoder);
int runtime_mp3_decode(Mp3Decoder *decoder, const unsigned char *data, int size, float *pcm, int max_samples, int *channels);
uintptr_t runtime_videodec_resolve(const char *name);
uintptr_t runtime_audio_resolve(const char *name);
void runtime_audio_report(void);
/* Host-side AudioOut ports (48 kHz; format as sceAudioOutOpen's param): handle or error. */
int32_t runtime_audio_host_open(int32_t type, uint32_t frames, uint32_t format);
int32_t runtime_audio_host_output(int32_t handle, const void *data, int pace);
int32_t runtime_audio_host_close(int32_t handle);
uintptr_t runtime_pad_resolve(const char *name);
void runtime_pad_report(void);
/* probe --gamepad: prints one "Gamepad:" line for the first pad found (returns 1) or none (0). */
int runtime_pad_describe(void);
uintptr_t runtime_rtc_resolve(const char *name);
const char *runtime_file_user_dir(void);
void runtime_savedata_configure(const char *title);
uintptr_t runtime_savedata_resolve(const char *name);
void runtime_savedata_report(void);
/* OrbisSaveDataParam (1328 bytes) of a save directory of the current title. */
#define RUNTIME_SAVE_PARAM_SIZE 1328
int runtime_savedata_param(int32_t user, const char *dir, void *param);
int runtime_savedata_icon(int32_t user, const char *dir, char *out, size_t size);
uint64_t runtime_savedata_size(int32_t user, const char *dir); /* bytes on disk, 0 unknown */
void runtime_thread_attach_host(const char *name);

/* Freeze report (runtime_freeze.c). Each thread keeps what it is blocked on in a wait slot:
 * the runtime's blocking calls mark it before they block and clear it after (a few stores).
 * Two levels are kept, so a GPU readback inside a file read shows both. */
#define RUNTIME_WAIT_LEVELS 2
typedef struct RuntimeWaitLevel {
    const char *kind;           /* static text ("mutex", "semaphore", ...); NULL: none */
    const void *object;         /* handle or address of what is waited on */
    const void *const *owner;   /* where the holder's thread record is kept (mutexes), or NULL */
    uintptr_t frame;            /* frame of the guest-called import: [frame] guest rbp, [frame+8] return */
    uint64_t since_ms;          /* runtime_wait_now_ms() when the wait started */
    char name[48];              /* object name (tail of long ones) */
} RuntimeWaitLevel;
typedef struct RuntimeWait {
    unsigned depth;             /* nesting; levels past RUNTIME_WAIT_LEVELS are only counted */
    uint32_t generation;        /* changes on every begin/end: readers detect a torn copy */
    /* TLG_WAIT_STATS=1 only (0 otherwise): what this thread spent blocked in marked waits, so a
     * stutter can be attributed to a thread and to the object it waited for. The outermost wait
     * is the one that counts (nested ones are inside it). */
    uint64_t wait_start_ns;     /* start of the outermost wait in progress (0: none counted) */
    uint64_t wait_ns;           /* summed time blocked */
    uint64_t wait_max_ns;       /* the longest single wait */
    uint64_t wait_max_end_ms;   /* runtime_wait_now_ms() when that wait ended */
    uint32_t wait_count;        /* marked waits counted */
    const char *wait_max_kind;  /* static text of the longest wait (NULL: none yet) */
    char wait_max_name[48];     /* its object name, if any */
    RuntimeWaitLevel level[RUNTIME_WAIT_LEVELS];
} RuntimeWait;
/* Frame of the calling (guest-called) function, for runtime_wait_begin. Use it in the ABI
 * entry itself: there [frame+8] is the guest call site and [frame] the guest frame chain. */
#define RUNTIME_GUEST_FRAME() ((uintptr_t)__builtin_frame_address(0))
uint64_t runtime_wait_now_ms(void);
/* The calling thread's slot: its guest thread record, else a host slot (NULL when all are taken). */
RuntimeWait *runtime_wait_slot(void);
void runtime_wait_slot_begin(RuntimeWait *w, const char *kind, const void *object, const char *name,
                             const void *const *owner, uintptr_t frame, uint64_t now_ms);
void runtime_wait_slot_end(RuntimeWait *w);
void runtime_wait_begin(const char *kind, const void *object, const char *name,
                        const void *const *owner, uintptr_t frame);
void runtime_wait_end(void);
/* Consistent copy of a slot another thread may be changing (0: it kept changing). */
int runtime_wait_copy(const RuntimeWait *from, RuntimeWait *to);
/* Thread record of the calling guest (or attached host) thread, NULL on other threads. */
void *runtime_thread_self(void);
typedef struct RuntimeThreadInfo {
    const void *record;         /* guest thread record (compare with a mutex owner); NULL: host slot */
    uint64_t os_tid;            /* gettid() / GetCurrentThreadId() */
    char name[32];
    int finished;
    RuntimeWait wait;
} RuntimeThreadInfo;
/* Guest threads and host wait slots; returns how many were written (at most max). */
size_t runtime_thread_snapshot(RuntimeThreadInfo *out, size_t max);
/* One line: "waiting on mutex 'name' 0x... for 1234 ms, held by 'Main'" ("running" without a
 * wait). threads/count resolve owners to names. */
void runtime_freeze_describe_wait(char *out, size_t size, const RuntimeWait *wait, uint64_t now_ms,
                                  const RuntimeThreadInfo *threads, size_t count);
/* Monitor state machine: called with the frames shown so far; returns 1 when a report is due
 * (once per freeze), 2 when frames resumed after a report, else 0. */
typedef struct FreezeMonitor {
    uint64_t seconds;           /* report after this long without a new frame (0: never) */
    uint64_t last_frames, last_change_ms;
    uint64_t freeze_ms;         /* after a 2: how long the frames had stopped */
    int reported;
} FreezeMonitor;
int runtime_freeze_step(FreezeMonitor *m, uint64_t frames, uint64_t now_ms);
/* Guest image range (guest offsets in the report) and the monitor thread (seconds 0: none). */
void runtime_freeze_start(uintptr_t image, uint64_t image_size, unsigned seconds);
/* Writes a report now (every thread: name, wait, RIP and frame chain) to out. */
void runtime_freeze_report(FILE *out, const char *head);

/* ---- Game modules loaded at run time (KoB: Mono plugins; link_modules.py G3PROBE6) ----
 * Entry 0 is the eboot, entry i+1 the linked module i of the image. Addresses are absolute. */
typedef struct RuntimeModule {
    char name[64];              /* path in the game folder: "eboot.bin", "Media/Plugins/x.prx" */
    uintptr_t base;
    uint64_t size;
    uintptr_t init;             /* module entry (DT_INIT), called as init(args, argp, NULL); 0: none */
    uintptr_t eh_frame_hdr, eh_frame;
    uint64_t eh_frame_size;
    uintptr_t seg0;             /* first loadable segment */
    uint64_t seg0_size;
    uint64_t deps;              /* bit i: entry i is started first */
    int lazy;                   /* started by sceKernelLoadStartModule, not at boot */
} RuntimeModule;
typedef struct RuntimeModuleExport {
    uintptr_t address;
    uint32_t module;            /* registry entry */
    uint32_t kind;              /* 1 function, 2 data (link_modules.py) */
    char nid[16];               /* 11 characters and NUL */
} RuntimeModuleExport;
/* Copies the tables; called by the probe before any module starts. */
void runtime_modules_register(const RuntimeModule *modules, size_t count,
                              const RuntimeModuleExport *exports, size_t export_count);
/* The probe started entry `index` at boot; `result` is what its entry returned. */
void runtime_module_started(size_t index, int result);
/* Starts on-demand modules now: "1" all, else a list of file names (TLG_PRELOAD_MODULES). */
void runtime_modules_preload(const char *list);
/* Name of the registry entry holding address (NULL: none) and the offset in it. */
const char *runtime_module_of(uintptr_t address, uint64_t *offset);

/* ---- Guest exception handlers (sceKernelInstallExceptionHandler; runtime_kob_signal.c) ----
 * A fault in guest code that the runtime did not resolve itself (GPU page tracking, recovery
 * points, ISA sites) is offered to the game's handler. Returns 1 when the handler ran: the
 * context may have been changed and execution continues from it. */
#ifdef _WIN32
int runtime_guest_exception(void *exception_pointers);
#else
int runtime_guest_fault(int host_signal, void *siginfo, void *ucontext);
#endif

/* ---- Thread pieces the game's Mono needs (runtime_thread.c) ---- */
/* Bounds of the calling thread's guest stack (the probe runs the guest main thread on its own). */
void runtime_thread_set_stack(void *low, uint64_t size);
/* Called on the guest thread by pthread_exit before its frames are dropped (cleanup handlers). */
void runtime_set_thread_exit_hook(void (*hook)(void));
/* OS thread id and host pthread_t (copied to host_pthread) of a live guest thread; 0: none. */
int runtime_thread_host(const void *guest_thread, uint64_t *os_tid, void *host_pthread);
/* Signals raised at another thread (Mono's GC stopping the world, runtime_kob_signal.c). Windows
 * cannot interrupt a thread blocked in a wait: the raise is left in the thread's record instead,
 * and while a runner is set the runtime's blocking waits wake up every RUNTIME_RAISE_SLICE_MS to
 * run it (runtime_raise_poll) with their own locks released. Without a runner (Linux, where a
 * host signal interrupts the wait, and the other games) the waits block as before. */
#define RUNTIME_RAISE_SLICE_MS 10
struct timespec;
void runtime_raise_set_runner(void (*runner)(void));
int runtime_raise_sliced(void);
/* Runs this thread's pending raise, if any: 1 when it ran. Call it holding no runtime lock. */
int runtime_raise_poll(void);
/* 1 when this thread has a raise waiting (so a wait releases its locks only when needed). */
int runtime_raise_pending(void);
/* The pending flag of a guest thread (records are never freed); NULL: not a live guest thread. */
int32_t *runtime_raise_flag(const void *guest_thread);
/* Deadline of the next slice on CLOCK_REALTIME (the clock of the runtime's timed waits): now plus
 * the slice, or `end` when that comes first (then 1 is returned: a timeout there is the caller's). */
int runtime_raise_slice(struct timespec *slice, const struct timespec *end);
/* Sleeps ns nanoseconds in slices, running pending raises in between (one sleep without a runner). */
void runtime_raise_sleep_ns(uint64_t ns);
#endif
