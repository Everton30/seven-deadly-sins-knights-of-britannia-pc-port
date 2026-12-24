/* Knights of Britannia runtime (runtime_kob*.c and the KoB pieces of runtime_thread.c,
 * runtime_mutex.c, runtime_memory.c): every function is reached the way the game reaches it,
 * by NID through runtime_resolve. Linux only (signals, futexes). */
#define _GNU_SOURCE
#include "runtime.h"
#include "runtime_kob.h"
#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

/* probe.c provides it in the game. */
void runtime_restart(void) { abort(); }

static uintptr_t get(const char *symbol, const char *library) {
    char nid[12], key[128];
    kob_nid(symbol, nid);
    snprintf(key, sizeof(key), "%s#%s", nid, library);
    uintptr_t f = runtime_resolve(key, 0);
    if (!f) { fprintf(stderr, "FAIL: %s (%s) does not resolve\n", symbol, key); abort(); }
    return f;
}
#define FN(type, symbol, library) ((type)get(symbol, library))
#define K "libkernel"
#define KERR_(n) ((int32_t)(0x80020000u | (n)))
static int checks;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); abort(); } ++checks; } while (0)

/* ---- NIDs ---- */
static void test_nids(void) {
    static const char *pairs[][2] = {
        {"pthread_detach", "+U1R4WtXvoc"}, {"sceKernelDlsym", "LwG8g3niqwA"},
        {"criAtom_GetPerformanceInfo", "eSbhJnH3Qzw"}, {"UnityPluginLoad", "aTSatRaLY0g"},
        {"sceKernelLoadStartModule", "wzvqT4UqKX8"},
    };
    for (size_t i = 0; i < sizeof(pairs) / sizeof(*pairs); ++i) {
        char nid[12];
        kob_nid(pairs[i][0], nid);
        CHECK(!strcmp(nid, pairs[i][1]));
    }
}

/* ---- Render resolution (the Unity player's two video out widths) ---- */
static void test_render_resolution(void) {
    CHECK(kob_render_width("720p") == 1280 && kob_render_width("900p") == 1600);
    CHECK(kob_render_width("1440p") == 2560 && kob_render_width("1800p") == 3200 && kob_render_width("4K") == 3840);
    CHECK(kob_render_width("native") == 0 && kob_render_width("480p") == 0 && kob_render_width("8K") == 0);
    CHECK(kob_render_width("") == 0 && kob_render_width(NULL) == 0);
    int32_t initial = 1920, base = 1920;
    CHECK(kob_set_render_width(&initial, &base, 1600) && initial == 1600 && base == 1600);
    /* Not this game's settings any more (or another build): left alone. */
    CHECK(!kob_set_render_width(&initial, &base, 2560) && initial == 1600 && base == 1600);
    initial = 3840, base = 1920; /* a PS4 Pro enhanced build */
    CHECK(!kob_set_render_width(&initial, &base, 1280) && initial == 3840 && base == 1920);
    initial = 1920, base = 1920;
    CHECK(!kob_set_render_width(&initial, &base, 1024) && !kob_set_render_width(&initial, &base, 1000));
    CHECK(!kob_set_render_width(&initial, &base, 7680) && !kob_set_render_width(NULL, &base, 1280));
    CHECK(initial == 1920 && base == 1920);
    /* The display setup's height: 9/16 of the width, exact for every offered one. */
    for (const char *const *r = (const char *const[]){"720p", "900p", "1440p", "1800p", "4K", NULL}; *r; ++r)
        CHECK(kob_render_width(*r) * 9 % 16 == 0);
}

/* ---- Module loader ---- */
static int order[8], order_count;
static ABI int toolkit_entry(uint64_t args, const void *argp, void *unused) {
    (void)args; (void)argp; (void)unused; order[order_count++] = 1; return 0;
}
static ABI int plugin_entry(uint64_t args, const void *argp, void *unused) {
    (void)unused; CHECK(args == 5 && argp == (const void *)0x1234); order[order_count++] = 2; return 7;
}
static ABI int plugin_function(void) { return 1234; }
static unsigned char eboot_area[4096], toolkit_area[4096], plugin_area[4096];
static unsigned char *guest_code; /* executable page, registered as a module (fault tests) */
typedef int32_t (ABI *LoadStart)(const char *, uint64_t, const void *, uint32_t, const void *, int32_t *);
typedef int32_t (ABI *Dlsym)(int32_t, const char *, void **);
typedef int32_t (ABI *ModuleList)(int32_t *, uint64_t, uint64_t *);
typedef struct { uint64_t st_size; char name[256]; uint64_t hdr, frame, frame_size, seg0, seg0_size; } UnwindInfo;
typedef int32_t (ABI *UnwindQuery)(uintptr_t, int32_t, UnwindInfo *);
static void register_modules(void) {
    guest_code = mmap(NULL, 4096, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    CHECK(guest_code != MAP_FAILED);
    RuntimeModule m[4];
    memset(m, 0, sizeof(m));
    snprintf(m[0].name, sizeof(m[0].name), "eboot.bin");
    m[0].base = (uintptr_t)eboot_area; m[0].size = sizeof(eboot_area);
    snprintf(m[1].name, sizeof(m[1].name), "sce_module/libSceNpToolkit2.prx");
    m[1].base = (uintptr_t)toolkit_area; m[1].size = sizeof(toolkit_area);
    m[1].init = (uintptr_t)toolkit_entry; m[1].lazy = 1;
    snprintf(m[2].name, sizeof(m[2].name), "Media/Plugins/UnityNpToolkit2.prx");
    m[2].base = (uintptr_t)plugin_area; m[2].size = sizeof(plugin_area);
    m[2].init = (uintptr_t)plugin_entry; m[2].lazy = 1; m[2].deps = 1u << 1;
    m[2].eh_frame_hdr = (uintptr_t)plugin_area + 64; m[2].eh_frame = (uintptr_t)plugin_area + 16;
    m[2].eh_frame_size = 48; m[2].seg0 = (uintptr_t)plugin_area; m[2].seg0_size = 4096;
    snprintf(m[3].name, sizeof(m[3].name), "Media/Modules/test-code.prx");
    m[3].base = (uintptr_t)guest_code; m[3].size = 4096;
    RuntimeModuleExport e[2];
    memset(e, 0, sizeof(e));
    e[0].address = (uintptr_t)plugin_function; e[0].module = 2; e[0].kind = 1;
    kob_nid("PrxNpToolkitInitialize", e[0].nid);
    e[1].address = (uintptr_t)toolkit_area + 8; e[1].module = 1; e[1].kind = 2;
    kob_nid("sceNpToolkitSomething", e[1].nid);
    runtime_modules_register(m, 4, e, 2);
    runtime_module_started(3, 0);
}
static void test_loader(void) {
    LoadStart load = FN(LoadStart, "sceKernelLoadStartModule", K);
    Dlsym dlsym = FN(Dlsym, "sceKernelDlsym", K);
    void *address = NULL;
    CHECK(dlsym(2, "PrxNpToolkitInitialize", &address) == KERR_(3)); /* not started yet */
    int32_t result = -1;
    CHECK(load("/app0/Media/Plugins/UnityNpToolkit2.prx", 5, (const void *)0x1234, 0, NULL, &result) == 2);
    CHECK(result == 7 && order_count == 2 && order[0] == 1 && order[1] == 2); /* its dependency first */
    CHECK(load("app0/Media//Plugins/unitynptoolkit2.PRX", 0, NULL, 0, NULL, &result) == 2 && order_count == 2);
    CHECK(load("/app0/sce_module/libSceNpToolkit2.prx", 0, NULL, 0, NULL, NULL) == 1 && order_count == 2);
    CHECK(load("/app0/Media/Plugins/libc.prx", 0, NULL, 0, NULL, NULL) == KERR_(2));      /* Mono's "libc" */
    CHECK(load("/app0/Media/Plugins/MonoPosixHelper.prx", 0, NULL, 0, NULL, NULL) == KERR_(2));
    CHECK(dlsym(2, "PrxNpToolkitInitialize", &address) == 0 && address == (void *)plugin_function);
    CHECK(((int (ABI *)(void))address)() == 1234);
    CHECK(dlsym(1, "sceNpToolkitSomething", &address) == 0 && address == toolkit_area + 8);
    CHECK(dlsym(2, "UnityPluginLoad", &address) == KERR_(3));
    CHECK(dlsym(2, "sceNpToolkitSomething", &address) == KERR_(3)); /* another module's export */
    CHECK(dlsym(9, "x", &address) == KERR_(3));
    int32_t handles[8];
    uint64_t count = 0;
    CHECK(FN(ModuleList, "sceKernelGetModuleList", K)(handles, 8, &count) == 0 && count == 4);
    CHECK(FN(ModuleList, "sceKernelGetModuleList", K)(handles, 2, &count) == KERR_(12) && count == 2);
    UnwindInfo info;
    memset(&info, 0, sizeof(info));
    info.st_size = sizeof(info);
    CHECK(FN(UnwindQuery, "sceKernelGetModuleInfoForUnwind", K)((uintptr_t)plugin_area + 100, 0, &info) == 0);
    CHECK(!strcmp(info.name, "UnityNpToolkit2.prx") && info.hdr == (uintptr_t)plugin_area + 64 &&
          info.frame_size == 48 && info.st_size == sizeof(info));
    CHECK(FN(UnwindQuery, "sceKernelGetModuleInfoForUnwind", K)(16, 0, &info) == KERR_(3));
    uint64_t offset = 0;
    CHECK(!strcmp(runtime_module_of((uintptr_t)plugin_area + 5, &offset), "Media/Plugins/UnityNpToolkit2.prx") && offset == 5);
}

/* ---- Guest exception handlers ---- */
typedef int32_t (ABI *Install)(int32_t, void *);
typedef int32_t (ABI *Remove)(int32_t);
typedef int32_t (ABI *Raise)(void *, int32_t);
#define UC_RAX (0x40 + 56)
#define UC_RIP (0x40 + 160)
#define UC_RSP (0x40 + 184)
#define UC_ADDR (0x40 + 136)
#define UC_TRAPNO (0x40 + 128)
static uint64_t read_uc(void *uc, size_t offset) { uint64_t v; memcpy(&v, (char *)uc + offset, 8); return v; }
static void write_uc(void *uc, size_t offset, uint64_t v) { memcpy((char *)uc + offset, &v, 8); }
static atomic_int segv_seen;
static ABI void guest_segv(int32_t signal, void *uc) {
    CHECK(signal == 11);
    CHECK(read_uc(uc, UC_RIP) == (uintptr_t)guest_code && read_uc(uc, UC_ADDR) == 8);
    CHECK((int32_t)read_uc(uc, UC_TRAPNO) == 12);
    write_uc(uc, UC_RIP, read_uc(uc, UC_RIP) + 8); /* skip `mov rax, [8]` */
    write_uc(uc, UC_RAX, 0x55);
    atomic_fetch_add(&segv_seen, 1);
}
static void host_fault(int sig, siginfo_t *info, void *context) {
    if (runtime_guest_fault(sig, info, context)) return;
    static const char line[] = "FAIL: fault not passed to the guest handler\n";
    ssize_t w = write(2, line, sizeof(line) - 1); (void)w;
    _exit(3);
}
static void test_faults(void) {
    struct sigaction action;
    memset(&action, 0, sizeof(action));
    action.sa_sigaction = host_fault; action.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &action, NULL);
    /* mov rax, [8]; ret */
    static const unsigned char code[] = {0x48, 0x8b, 0x04, 0x25, 0x08, 0x00, 0x00, 0x00, 0xc3};
    memcpy(guest_code, code, sizeof(code));
    Install install = FN(Install, "sceKernelInstallExceptionHandler", "libkernel_unity");
    CHECK(install(11, (void *)guest_segv) == 0);
    CHECK(install(11, (void *)guest_segv) == KERR_(35)); /* one handler per signal */
    CHECK(install(12, (void *)guest_segv) == KERR_(22));
    uint64_t (*function)(void) = (uint64_t (*)(void))guest_code;
    CHECK(function() == 0x55 && segv_seen == 1);
    CHECK(function() == 0x55 && segv_seen == 2); /* the signal stays open after a handled fault */
    CHECK(FN(Remove, "sceKernelRemoveExceptionHandler", "libkernel_unity")(11) == 0);
}

/* ---- Threads: raise, stack bounds, cleanup handlers ---- */
typedef int32_t (ABI *ThreadCreate)(void **, void **, void *(ABI *)(void *), void *, const char *);
typedef int32_t (ABI *ThreadJoin)(void *, void **);
typedef void *(ABI *ThreadSelf)(void);
typedef int32_t (ABI *AttrInit)(void **);
typedef int32_t (ABI *AttrGet)(void *, void **);
typedef int32_t (ABI *AttrGetstack)(void **, void **, uint64_t *);
typedef int32_t (ABI *AttrGetstackaddr)(void **, void **);
typedef int32_t (ABI *Schedparam)(void *, int *, int *);
typedef int32_t (ABI *SetSchedparam)(void *, int, const int *);
typedef void (ABI *CleanupPush)(void (ABI *)(void *), void *, void *);
typedef void (ABI *CleanupPop)(int32_t);
typedef void (ABI *ThreadExit)(void *);
typedef int32_t (ABI *SemOp)(void **);
typedef int32_t (ABI *SemInit)(void **, int32_t, uint32_t);
static atomic_int target_ready, target_release, usr1_seen;
static atomic_long target_tid, usr1_tid;
static uintptr_t stack_low, stack_high;
static atomic_uintptr_t usr1_rsp;
static void *semaphore;
static ABI void guest_usr1(int32_t signal, void *uc) {
    CHECK(signal == 30);
    atomic_store(&usr1_tid, (long)syscall(SYS_gettid));
    atomic_store(&usr1_rsp, (uintptr_t)read_uc(uc, UC_RSP));
    atomic_fetch_add(&usr1_seen, 1);
    /* What Mono's collector does in its suspend handler: tell the collector, from the handler. */
    CHECK(FN(SemOp, "sem_post", K)(&semaphore) == 0);
}
static atomic_int cleanup_ran, popped_ran;
static ABI void cleanup_routine(void *argument) { CHECK(argument == (void *)0xc1ea); atomic_fetch_add(&cleanup_ran, 1); }
static ABI void popped_routine(void *argument) { (void)argument; atomic_fetch_add(&popped_ran, 1); }
static ABI void *raise_target(void *argument) {
    CHECK(argument == (void *)0x77);
    void *attr = NULL;
    CHECK(FN(AttrInit, "scePthreadAttrInit", K)(&attr) == 0);
    CHECK(FN(AttrGet, "scePthreadAttrGet", K)(FN(ThreadSelf, "scePthreadSelf", K)(), &attr) == 0);
    void *low = NULL, *low2 = NULL; uint64_t size = 0;
    CHECK(FN(AttrGetstack, "scePthreadAttrGetstack", K)(&attr, &low, &size) == 0);
    CHECK(FN(AttrGetstackaddr, "scePthreadAttrGetstackaddr", K)(&attr, &low2) == 0 && low2 == low);
    int local = 0;
    stack_low = (uintptr_t)low; stack_high = (uintptr_t)low + size;
    CHECK((uintptr_t)&local > stack_low && (uintptr_t)&local < stack_high);
    int policy = 0, priority = 0, wanted = 600;
    void *self = FN(ThreadSelf, "scePthreadSelf", K)();
    CHECK(FN(SetSchedparam, "scePthreadSetschedparam", K)(self, 1, &wanted) == 0);
    CHECK(FN(Schedparam, "pthread_getschedparam", K)(self, &policy, &priority) == 0 && policy == 1 && priority == 600);
    atomic_store(&target_tid, (long)syscall(SYS_gettid));
    unsigned char info[64], info2[64];
    FN(CleanupPush, "__pthread_cleanup_push_imp", K)(cleanup_routine, (void *)0xc1ea, info);
    FN(CleanupPush, "__pthread_cleanup_push_imp", K)(popped_routine, NULL, info2);
    FN(CleanupPop, "__pthread_cleanup_pop_imp", K)(1); /* runs popped_routine */
    atomic_store(&target_ready, 1);
    while (!atomic_load(&target_release)) { volatile int spin = 0; for (int i = 0; i < 1000; ++i) spin += i; }
    FN(ThreadExit, "scePthreadExit", K)((void *)0x99); /* runs cleanup_routine */
    return NULL;
}
static void test_threads(void) {
    CHECK(FN(SemInit, "sem_init", K)(&semaphore, 0, 0) == 0);
    Install install = FN(Install, "sceKernelInstallExceptionHandler", "libkernel_unity");
    CHECK(install(30, (void *)guest_usr1) == 0);
    void *thread = NULL;
    CHECK(FN(ThreadCreate, "scePthreadCreate", K)(&thread, NULL, raise_target, (void *)0x77, "raise-target") == 0);
    while (!atomic_load(&target_ready)) usleep(1000);
    CHECK(popped_ran == 1 && cleanup_ran == 0);
    Raise raise_exception = FN(Raise, "sceKernelRaiseException", "libkernel_unity");
    CHECK(raise_exception(thread, 11) == KERR_(22));
    for (int round = 1; round <= 3; ++round) {
        CHECK(raise_exception(thread, 30) == 0);
        CHECK(FN(SemOp, "sem_wait", K)(&semaphore) == 0); /* posted by the handler on the target */
        CHECK(usr1_seen == round && usr1_tid == target_tid);
        CHECK(usr1_rsp > stack_low && usr1_rsp < stack_high); /* the GC scans from here: inside the bounds */
    }
    atomic_store(&target_release, 1);
    void *value = NULL;
    CHECK(FN(ThreadJoin, "scePthreadJoin", K)(thread, &value) == 0 && value == (void *)0x99);
    CHECK(cleanup_ran == 1 && popped_ran == 1);
    CHECK(raise_exception(thread, 30) == KERR_(3)); /* finished */
    CHECK(FN(SemOp, "sem_destroy", K)(&semaphore) == 0 && semaphore == NULL);
    CHECK(FN(SemOp, "sem_post", K)(&semaphore) == -1 && *runtime_errno() == 22);
}

/* ---- Event flags, semaphores across threads ---- */
typedef int32_t (ABI *EfCreate)(void **, const char *, uint32_t, uint64_t, const void *);
typedef int32_t (ABI *EfSet)(void *, uint64_t);
typedef int32_t (ABI *EfWait)(void *, uint64_t, uint32_t, uint64_t *, uint32_t *);
static void *flag;
static void *set_later(void *unused) {
    (void)unused; usleep(20000);
    FN(EfSet, "sceKernelSetEventFlag", K)(flag, 0x6);
    return NULL;
}
static void test_event_flags(void) {
    CHECK(FN(EfCreate, "sceKernelCreateEventFlag", K)(&flag, "kob", 0x20, 0, NULL) == 0);
    pthread_t setter;
    pthread_create(&setter, NULL, set_later, NULL);
    uint64_t bits = 0;
    CHECK(FN(EfWait, "sceKernelWaitEventFlag", K)(flag, 0x6, 1 | 0x20, &bits, NULL) == 0 && bits == 0x6);
    pthread_join(setter, NULL);
    uint32_t timeout = 1000;
    CHECK(FN(EfWait, "sceKernelWaitEventFlag", K)(flag, 0x6, 2, &bits, &timeout) == KERR_(60) && timeout == 0);
}

/* ---- Raises left for blocked threads (runtime.h; the Windows path, driven here by hand) ----
 * A guest thread blocks in each kind of runtime wait; its pending flag is set as raise_on does on
 * Windows, and the wait must run the runner within a few slices, on that thread, holding none of
 * its locks: the runner acknowledges through a kernel semaphore and a sem_t, as Mono's handler
 * posts its suspend semaphore. Then the wait must still end normally. */
typedef int32_t (ABI *SemaCreate)(uint32_t *, const char *, uint32_t, int32_t, int32_t, const void *);
typedef int32_t (ABI *SemaWait)(uint32_t, int32_t, uint32_t *);
typedef int32_t (ABI *SemaSignal)(uint32_t, int32_t);
typedef int32_t (ABI *ObjInit)(void **, void **, const char *);
typedef int32_t (ABI *ObjOp)(void **);
typedef int32_t (ABI *CondWait)(void **, void **);
enum { W_SEMA, W_MUTEX, W_COND, W_SEM_T, W_EVENT_FLAG, W_RWLOCK, W_SLEEP, W_KINDS };
static uint32_t slice_sema, slice_ack;
static void *slice_mutex, *slice_cond, *slice_flag, *slice_rwlock, *slice_sem, *slice_ack_sem;
static atomic_int runner_calls, blocked_ready, blocked_release, blocked_done;
static atomic_long runner_tid, blocked_tid;
static void test_runner(void) {
    atomic_store(&runner_tid, (long)syscall(SYS_gettid));
    atomic_fetch_add(&runner_calls, 1);
    CHECK(FN(SemaSignal, "sceKernelSignalSema", K)(slice_ack, 1) == 0); /* the runtime semaphores' lock is free */
    CHECK(FN(SemOp, "sem_post", K)(&slice_ack_sem) == 0);
}
static ABI void *blocked_thread(void *argument) {
    int kind = (int)(intptr_t)argument;
    atomic_store(&blocked_tid, (long)syscall(SYS_gettid));
    atomic_store(&blocked_ready, 1);
    uint64_t bits = 0;
    switch (kind) {
    case W_SEMA: CHECK(FN(SemaWait, "sceKernelWaitSema", K)(slice_sema, 1, NULL) == 0); break;
    case W_MUTEX:
        CHECK(FN(ObjOp, "scePthreadMutexLock", K)(&slice_mutex) == 0);
        CHECK(FN(ObjOp, "scePthreadMutexUnlock", K)(&slice_mutex) == 0);
        break;
    case W_COND: /* returns at slice ends (spurious wakeups): the loop is the caller's duty */
        CHECK(FN(ObjOp, "scePthreadMutexLock", K)(&slice_mutex) == 0);
        while (!atomic_load(&blocked_release)) CHECK(FN(CondWait, "scePthreadCondWait", K)(&slice_cond, &slice_mutex) == 0);
        CHECK(FN(ObjOp, "scePthreadMutexUnlock", K)(&slice_mutex) == 0);
        break;
    case W_SEM_T: CHECK(FN(SemOp, "sem_wait", K)(&slice_sem) == 0); break;
    case W_EVENT_FLAG: CHECK(FN(EfWait, "sceKernelWaitEventFlag", K)(slice_flag, 0x1, 2, &bits, NULL) == 0 && bits == 0x1); break;
    case W_RWLOCK:
        CHECK(FN(ObjOp, "scePthreadRwlockWrlock", K)(&slice_rwlock) == 0);
        CHECK(FN(ObjOp, "scePthreadRwlockUnlock", K)(&slice_rwlock) == 0);
        break;
    case W_SLEEP: runtime_raise_sleep_ns(300000000); break;
    }
    atomic_store(&blocked_done, 1);
    return NULL;
}
static void raise_while_blocked(int kind) {
    atomic_store(&blocked_ready, 0); atomic_store(&blocked_release, 0); atomic_store(&blocked_done, 0);
    if (kind == W_MUTEX || kind == W_COND) CHECK(FN(ObjOp, "scePthreadMutexLock", K)(&slice_mutex) == 0);
    if (kind == W_RWLOCK) CHECK(FN(ObjOp, "scePthreadRwlockRdlock", K)(&slice_rwlock) == 0);
    int before = atomic_load(&runner_calls);
    void *thread = NULL;
    CHECK(FN(ThreadCreate, "scePthreadCreate", K)(&thread, NULL, blocked_thread, (void *)(intptr_t)kind, "blocked") == 0);
    while (!atomic_load(&blocked_ready)) usleep(1000);
    if (kind == W_COND) CHECK(FN(ObjOp, "scePthreadMutexUnlock", K)(&slice_mutex) == 0); /* it waits on the condition */
    usleep(30000); /* blocked by now */
    CHECK(!atomic_load(&blocked_done));
    int32_t *pending = runtime_raise_flag(thread);
    CHECK(pending != NULL);
    __atomic_store_n(pending, 1, __ATOMIC_RELEASE);
    CHECK(FN(SemaWait, "sceKernelWaitSema", K)(slice_ack, 1, NULL) == 0); /* the runner's acknowledgement */
    CHECK(FN(SemOp, "sem_wait", K)(&slice_ack_sem) == 0);
    CHECK(!__atomic_load_n(pending, __ATOMIC_ACQUIRE));
    CHECK(atomic_load(&runner_calls) == before + 1 && atomic_load(&runner_tid) == atomic_load(&blocked_tid));
    if (kind != W_SLEEP) CHECK(!atomic_load(&blocked_done)); /* still waiting after the raise */
    atomic_store(&blocked_release, 1);
    switch (kind) {
    case W_SEMA: CHECK(FN(SemaSignal, "sceKernelSignalSema", K)(slice_sema, 1) == 0); break;
    case W_MUTEX: CHECK(FN(ObjOp, "scePthreadMutexUnlock", K)(&slice_mutex) == 0); break;
    case W_COND:
        CHECK(FN(ObjOp, "scePthreadMutexLock", K)(&slice_mutex) == 0);
        CHECK(FN(ObjOp, "scePthreadCondSignal", K)(&slice_cond) == 0);
        CHECK(FN(ObjOp, "scePthreadMutexUnlock", K)(&slice_mutex) == 0);
        break;
    case W_SEM_T: CHECK(FN(SemOp, "sem_post", K)(&slice_sem) == 0); break;
    case W_EVENT_FLAG: CHECK(FN(EfSet, "sceKernelSetEventFlag", K)(slice_flag, 0x1) == 0); break;
    case W_RWLOCK: CHECK(FN(ObjOp, "scePthreadRwlockUnlock", K)(&slice_rwlock) == 0); break;
    case W_SLEEP: break;
    }
    void *value = NULL;
    CHECK(FN(ThreadJoin, "scePthreadJoin", K)(thread, &value) == 0 && atomic_load(&blocked_done));
}
static void test_raise_slices(void) {
    CHECK(!runtime_raise_sliced());
    CHECK(FN(SemaCreate, "sceKernelCreateSema", K)(&slice_sema, "slice", 1, 0, 8, NULL) == 0);
    CHECK(FN(SemaCreate, "sceKernelCreateSema", K)(&slice_ack, "slice ack", 1, 0, 8, NULL) == 0);
    CHECK(FN(ObjInit, "scePthreadMutexInit", K)(&slice_mutex, NULL, "slice") == 0);
    CHECK(FN(ObjInit, "scePthreadCondInit", K)(&slice_cond, NULL, "slice") == 0);
    CHECK(FN(ObjInit, "scePthreadRwlockInit", K)(&slice_rwlock, NULL, "slice") == 0);
    CHECK(FN(EfCreate, "sceKernelCreateEventFlag", K)(&slice_flag, "slice", 0x20, 0, NULL) == 0);
    CHECK(FN(SemInit, "sem_init", K)(&slice_sem, 0, 0) == 0);
    CHECK(FN(SemInit, "sem_init", K)(&slice_ack_sem, 0, 0) == 0);
    runtime_raise_set_runner(test_runner);
    CHECK(runtime_raise_sliced());
    for (int kind = 0; kind < W_KINDS; ++kind) raise_while_blocked(kind);
    CHECK(runtime_raise_poll() == 0); /* the main thread has nothing pending */
    runtime_raise_set_runner(NULL);
}

/* ---- Small contracts ---- */
typedef struct {
    uint8_t opaque, pad[7];
    char *scheme, *username, *password, *hostname, *path, *query, *fragment;
    uint16_t port; uint8_t reserved[10];
} UriElement;
typedef int32_t (ABI *UriParse)(UriElement *, const char *, void *, uint64_t *, uint64_t);
typedef int32_t (ABI *RtcParse)(uint64_t *, const char *);
typedef int32_t (ABI *Pton)(int, const char *, void *);
typedef const char *(ABI *Ntop)(int, const void *, char *, uint32_t);
typedef int64_t (ABI *Socket)(int, int, int);
typedef int32_t (ABI *Fcntl)(int32_t, int32_t, int64_t);
typedef int32_t (ABI *NoArgs)(void);
typedef int32_t (ABI *OneArg)(void *);
typedef int32_t (ABI *Mprotect)(const void *, uint64_t, int);
typedef int32_t (ABI *Allocate)(int64_t, int64_t, uint64_t, uint64_t, int, int64_t *);
typedef struct { uint64_t start, end; int32_t type, pad; } DirectInfo;
typedef int32_t (ABI *DirectQuery)(int64_t, int, DirectInfo *, uint64_t);
typedef int32_t (ABI *SchedPriority)(int32_t);
static void test_contracts(void) {
    uint64_t need = 0;
    const char *uri = "http://user:pw@host.example.com:8080/a/b?q=1#frag";
    UriParse parse = FN(UriParse, "sceHttpUriParse", "libSceHttp");
    CHECK(parse(NULL, uri, NULL, &need, 0) == 0 && need > 0);
    char pool[256]; UriElement e;
    CHECK(parse(&e, uri, pool, NULL, sizeof(pool)) == 0);
    CHECK(!strcmp(e.scheme, "http") && !strcmp(e.username, "user") && !strcmp(e.password, "pw") &&
          !strcmp(e.hostname, "host.example.com") && e.port == 8080 && !strcmp(e.path, "/a/b") &&
          !strcmp(e.query, "q=1") && !strcmp(e.fragment, "frag") && !e.opaque);
    CHECK(parse(&e, "not a uri", pool, NULL, sizeof(pool)) != 0);
    uint64_t tick = 0;
    RtcParse rtc = FN(RtcParse, "sceRtcParseDateTime", "libSceRtc");
    CHECK(rtc(&tick, "1970-01-01T00:00:00Z") == 0 && tick == UINT64_C(62135596800000000));
    CHECK(rtc(&tick, "2018-03-01T12:34:56.5+09:00") == 0 &&
          tick == UINT64_C(62135596800000000) + (UINT64_C(1519875296) * 1000000 + 500000));
    unsigned char address[16]; char text[64];
    CHECK(FN(Pton, "inet_pton", K)(2, "192.168.0.10", address) == 1 && address[0] == 192 && address[3] == 10);
    CHECK(!strcmp(FN(Ntop, "inet_ntop", K)(2, address, text, sizeof(text)), "192.168.0.10"));
    CHECK(FN(Pton, "inet_pton", K)(28, "::1", address) == 1 && address[15] == 1);
    CHECK(FN(Socket, "socket", K)(2, 2, 0) == -1 && *runtime_errno() == 50);       /* ENETDOWN */
    CHECK(FN(Fcntl, "fcntl", K)(1, 3, 0) == 1 && FN(Fcntl, "fcntl", K)(-3, 3, 0) == -1 && *runtime_errno() == 9);
    /* Dialogs close as canceled; NP is signed out. */
    CHECK(FN(NoArgs, "sceSigninDialogInitialize", "libSceSigninDialog")() == 0);
    CHECK(FN(OneArg, "sceSigninDialogOpen", "libSceSigninDialog")(NULL) == 0);
    CHECK(FN(NoArgs, "sceSigninDialogUpdateStatus", "libSceSigninDialog")() == 3);
    int32_t dialog_result[9] = {-1};
    CHECK(FN(OneArg, "sceSigninDialogGetResult", "libSceSigninDialog")(dialog_result) == 0 && dialog_result[0] == 1);
    CHECK(FN(NoArgs, "sceNpCheckNpAvailabilityA", "libSceNpManager")() == (int32_t)0x80550006);
    CHECK(FN(SchedPriority, "sched_get_priority_max", K)(1) == 767 && FN(SchedPriority, "sched_get_priority_min", K)(1) == 256);
    /* Mono's stack guard outside guest mappings: accepted, nothing changes. */
    static char outside[8192] __attribute__((aligned(16384)));
    CHECK(FN(Mprotect, "mprotect", K)(outside, 4096, 0) == 0);
    outside[0] = 1;
    /* sceKernelDirectMemoryQuery over the core's allocator. */
    int64_t start = -1;
    CHECK(FN(Allocate, "sceKernelAllocateDirectMemory", K)(0, 0x40000000, 0x100000, 0x10000, 3, &start) == 0);
    DirectInfo info;
    DirectQuery query = FN(DirectQuery, "sceKernelDirectMemoryQuery", K);
    CHECK(query(start + 0x1000, 0, &info, sizeof(info)) == 0 && info.start == (uint64_t)start &&
          info.end == (uint64_t)start + 0x100000 && info.type == 3);
    CHECK(query(start + 0x100000, 0, &info, sizeof(info)) == KERR_(13));
    if (start > 0) CHECK(query(0, 1, &info, sizeof(info)) == 0 && info.start <= (uint64_t)start);
}

/* ---- Save data readers (SavedGames.prx shows a save's title, date and icon) ---- */
typedef struct { char data[32]; } DirName;
typedef struct { char data[16]; } MountPoint;
typedef struct { int32_t user, pad; const DirName *dir; uint64_t blocks; uint32_t mode; uint8_t reserved[32]; int32_t pad2; } Mount2;
typedef struct { MountPoint point; uint64_t required_blocks; uint32_t unused, status; uint8_t reserved[28]; int32_t pad; } MountResult;
typedef struct { const void *buffer; uint64_t buffer_size, data_size; uint8_t reserved[32]; } Icon;
typedef int32_t (ABI *SaveMount)(const Mount2 *, MountResult *);
typedef int32_t (ABI *SaveSetParam)(const MountPoint *, uint32_t, const void *, uint64_t);
typedef int32_t (ABI *SaveGetParam)(const MountPoint *, uint32_t, void *, uint64_t, uint64_t *);
typedef int32_t (ABI *SaveIcon)(const MountPoint *, Icon *);
typedef int32_t (ABI *SaveUmount)(const MountPoint *);
static void test_save_data(void) {
    char user[] = "/tmp/kob-test-XXXXXX";
    CHECK(mkdtemp(user) != NULL);
    runtime_file_configure("/tmp", user);
    runtime_savedata_configure("CUSA08054");
    CHECK(FN(OneArg, "sceSaveDataInitialize3", "libSceSaveData")(NULL) == 0);
    DirName dir; memset(&dir, 0, sizeof(dir)); snprintf(dir.data, sizeof(dir.data), "SAVE00");
    Mount2 m; memset(&m, 0, sizeof(m)); m.user = 1; m.dir = &dir; m.blocks = 96; m.mode = 2 | 4; /* RDWR|CREATE */
    MountResult r;
    CHECK(FN(SaveMount, "sceSaveDataMount2", "libSceSaveData")(&m, &r) == 0);
    CHECK(FN(SaveSetParam, "sceSaveDataSetParam", "libSceSaveData")(&r.point, 1, "Chapter 3", 10) == 0);
    char title[8]; uint64_t got = 0;
    SaveGetParam getp = FN(SaveGetParam, "sceSaveDataGetParam", "libSceSaveData");
    CHECK(getp(&r.point, 1, title, sizeof(title), &got) == 0 && got == 8);
    CHECK(!strcmp(title, "Chapter"));                   /* cut to the buffer, terminated */
    unsigned char all[1328]; uint32_t tiny; int64_t mtime = -1;
    CHECK(getp(&r.point, 0, all, sizeof(all), &got) == 0 && got == 1328 && !strcmp((char *)all, "Chapter 3"));
    CHECK(getp(&r.point, 5, &tiny, sizeof(tiny), &got) != 0);  /* a time does not fit in 4 bytes */
    CHECK(getp(&r.point, 5, &mtime, sizeof(mtime), &got) == 0 && got == 8);
    unsigned char png[64]; Icon icon; memset(&icon, 0, sizeof(icon)); icon.buffer = png; icon.buffer_size = sizeof(png);
    CHECK(FN(SaveIcon, "sceSaveDataLoadIcon", "libSceSaveData")(&r.point, &icon) == (int32_t)0x809F0008);
    CHECK(FN(SaveUmount, "sceSaveDataUmount", "libSceSaveData")(&r.point) == 0);
    CHECK(getp(&r.point, 1, title, sizeof(title), &got) != 0); /* not mounted any more */
    char command[96]; snprintf(command, sizeof(command), "rm -rf '%s'", user);
    CHECK(system(command) == 0);
}

int main(void) {
    runtime_start(1);
    test_nids();
    test_render_resolution();
    register_modules();
    test_loader();
    test_faults();
    test_threads();
    test_event_flags();
    test_raise_slices();
    test_contracts();
    test_save_data();
    printf("kob runtime: %d checks passed\n", checks);
    return 0;
}
