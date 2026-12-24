/* libkernel functions Knights of Britannia needs beyond the core: what its Mono (mono-ps4.prx),
 * the Unity player and the game's libc.prx call.
 *
 * Event flags, time-zone conversion and the kernel queries are tlg_pc's (runtime_tlg.c), copied
 * here so this port does not link another game's file. POSIX semaphores are counted with atomics
 * and a futex (Windows: WaitOnAddress): sem_post is then safe inside an exception handler, where
 * the game's garbage collector posts while other threads are stopped. pthread cleanup handlers
 * keep FreeBSD's layout and run on pthread_exit. Thread scheduling pieces, stack bounds and the
 * mutex/cond attributes are next to their objects (runtime_thread.c, runtime_mutex.c);
 * sceKernelDirectMemoryQuery and mprotect are in runtime_memory.c. */
#define _GNU_SOURCE
#include "runtime_kob.h"
#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <linux/futex.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#define KERR_ESRCH KERR(3)
#define KERR_EPERM KERR(1)
#define KERR_EBUSY KERR(16)
#define KERR_EINVAL KERR(22)
#define KERR_ENOMEM KERR(12)
#define KERR_ETIMEDOUT KERR(60)
#define KERR_ECANCELED KERR(85)
/* FreeBSD errno values (guest errno). */
#define G_EBADF 9
#define G_EBUSY 16
#define G_EFAULT 14
#define G_EINVAL 22
#define G_ENOSPC 28
#define G_EROFS 30
#define G_EOVERFLOW 84

/* Guest sleeps (_nanosleep, select without descriptors): they hold no runtime lock, so a raise
 * left for this thread runs between slices (runtime.h). */
void kob_sleep_ns(uint64_t ns) {
#ifdef _WIN32
    runtime_raise_sleep_ns(ns);
#else
    struct timespec t={(time_t)(ns/1000000000u),(long)(ns%1000000000u)};
    while (nanosleep(&t,&t) && errno==EINTR) {}
#endif
}

/* ---- Event flags (tlg_pc) ---- */
#define EF_MAGIC UINT32_C(0x45564654)
#define EF_ATTR_MULTI 0x20
#define EF_WAIT_AND 1
#define EF_WAIT_OR 2
#define EF_CLEAR_ALL 0x10
#define EF_CLEAR_PAT 0x20
typedef struct {
    uint32_t magic, attr;
    uint64_t bits;
    int waiters, deleted, cancel_generation;
    pthread_mutex_t lock;
    pthread_cond_t cond;
    char name[32];
} EventFlag;

static ABI int32_t ef_create(EventFlag **out,const char *name,uint32_t attr,uint64_t init,const void *param) {
    (void)param;
    if (!out || (attr & ~UINT32_C(0x33))) return KERR_EINVAL;
    EventFlag *ef=calloc(1,sizeof(*ef));
    if (!ef) return KERR_ENOMEM;
    ef->magic=EF_MAGIC; ef->attr=attr; ef->bits=init;
    pthread_mutex_init(&ef->lock,NULL);
    pthread_cond_init(&ef->cond,NULL);
    snprintf(ef->name,sizeof(ef->name),"%s",name ? name : "");
    *out=ef; return 0;
}
static int ef_valid(const EventFlag *ef) { return ef && ef->magic==EF_MAGIC && !ef->deleted; }
static ABI int32_t ef_delete(EventFlag *ef) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    pthread_mutex_lock(&ef->lock);
    ef->deleted=1;
    pthread_cond_broadcast(&ef->cond);
    int busy=ef->waiters;
    pthread_mutex_unlock(&ef->lock);
    /* Waiters return ESRCH; the object is leaked if any were blocked, since they still read it. */
    if (!busy) { ef->magic=0; pthread_cond_destroy(&ef->cond); pthread_mutex_destroy(&ef->lock); free(ef); }
    return 0;
}
static ABI int32_t ef_set(EventFlag *ef,uint64_t bits) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    pthread_mutex_lock(&ef->lock);
    ef->bits|=bits;
    pthread_cond_broadcast(&ef->cond);
    pthread_mutex_unlock(&ef->lock);
    return 0;
}
static ABI int32_t ef_clear(EventFlag *ef,uint64_t mask) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    pthread_mutex_lock(&ef->lock);
    ef->bits&=mask;
    pthread_mutex_unlock(&ef->lock);
    return 0;
}
/* sceKernelCancelEventFlag: the waiters return ECANCELED, the bits become `pattern`. */
static ABI int32_t ef_cancel(EventFlag *ef,uint64_t pattern,int32_t *waiters) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    pthread_mutex_lock(&ef->lock);
    if (waiters) *waiters=ef->waiters;
    ef->bits=pattern;
    ++ef->cancel_generation;
    pthread_cond_broadcast(&ef->cond);
    pthread_mutex_unlock(&ef->lock);
    return 0;
}
static int ef_match(uint64_t bits,uint64_t pattern,uint32_t mode) {
    return (mode & EF_WAIT_AND) ? (bits & pattern)==pattern : (bits & pattern)!=0;
}
static void ef_consume(EventFlag *ef,uint64_t pattern,uint32_t mode,uint64_t *result) {
    if (result) *result=ef->bits;
    if (mode & EF_CLEAR_ALL) ef->bits=0;
    else if (mode & EF_CLEAR_PAT) ef->bits&=~pattern;
}
static int ef_mode_ok(uint32_t mode) {
    uint32_t wait=mode & 3, clear=mode & 0x30;
    return (wait==EF_WAIT_AND || wait==EF_WAIT_OR) && clear!=0x30 && !(mode & ~UINT32_C(0x33));
}
static ABI int32_t ef_poll(EventFlag *ef,uint64_t pattern,uint32_t mode,uint64_t *result) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    if (!pattern || !ef_mode_ok(mode)) return KERR_EINVAL;
    pthread_mutex_lock(&ef->lock);
    int32_t r=KERR_EBUSY;
    if (!(ef->waiters && !(ef->attr & EF_ATTR_MULTI)) && ef_match(ef->bits,pattern,mode)) {
        ef_consume(ef,pattern,mode,result); r=0;
    } else if (result) *result=ef->bits;
    pthread_mutex_unlock(&ef->lock);
    return r;
}
static ABI int32_t ef_wait(EventFlag *ef,uint64_t pattern,uint32_t mode,uint64_t *result,uint32_t *timeout_us) {
    if (!ef_valid(ef)) return KERR_ESRCH;
    if (!pattern || !ef_mode_ok(mode)) return KERR_EINVAL;
    pthread_mutex_lock(&ef->lock);
    if (ef->waiters && !(ef->attr & EF_ATTR_MULTI)) { pthread_mutex_unlock(&ef->lock); return KERR_EPERM; }
    struct timespec start, deadline;
    clock_gettime(CLOCK_REALTIME,&start);
    if (timeout_us) {
        uint64_t ns=(uint64_t)start.tv_nsec+(uint64_t)*timeout_us*1000;
        deadline.tv_sec=start.tv_sec+(time_t)(ns/1000000000); deadline.tv_nsec=(long)(ns%1000000000);
    }
    int32_t r=0;
    const int generation=ef->cancel_generation;
    ++ef->waiters;
    runtime_wait_begin(timeout_us ? "event flag (timed)" : "event flag",ef,ef->name,NULL,RUNTIME_GUEST_FRAME());
    while (!ef->deleted && ef->cancel_generation==generation && !ef_match(ef->bits,pattern,mode)) {
        int e;
        if (runtime_raise_sliced()) {
            /* A raise left for this thread (runtime.h) runs between slices, without the lock. */
            struct timespec slice;
            int last=runtime_raise_slice(&slice,timeout_us ? &deadline : NULL);
            e=pthread_cond_timedwait(&ef->cond,&ef->lock,&slice);
            if (e==ETIMEDOUT && !last) e=0;
            if (runtime_raise_pending()) {
                pthread_mutex_unlock(&ef->lock);
                runtime_raise_poll();
                pthread_mutex_lock(&ef->lock);
            }
        } else e=timeout_us ? pthread_cond_timedwait(&ef->cond,&ef->lock,&deadline) : pthread_cond_wait(&ef->cond,&ef->lock);
        if (e==ETIMEDOUT) { r=KERR_ETIMEDOUT; break; }
    }
    runtime_wait_end();
    --ef->waiters;
    if (ef->deleted) r=KERR_ESRCH;
    else if (ef->cancel_generation!=generation) { r=KERR_ECANCELED; if (result) *result=ef->bits; }
    else if (!r) ef_consume(ef,pattern,mode,result);
    else if (result) *result=ef->bits;
    pthread_mutex_unlock(&ef->lock);
    if (timeout_us) {
        if (r==KERR_ETIMEDOUT) *timeout_us=0;
        else {
            struct timespec now; clock_gettime(CLOCK_REALTIME,&now);
            int64_t spent=(int64_t)(now.tv_sec-start.tv_sec)*1000000+(now.tv_nsec-start.tv_nsec)/1000;
            *timeout_us=spent>=(int64_t)*timeout_us ? 0 : (uint32_t)(*timeout_us-spent);
        }
    }
    return r;
}

/* ---- Time zone (tlg_pc) ---- */
/* Local time and its offset from UTC in seconds (Windows has no tm_gmtoff: the offset is the
 * local broken-down time read back as UTC, minus the instant). */
static int kob_localtime(time_t t,struct tm *out,int64_t *offset) {
#ifdef _WIN32
    if (localtime_s(out,&t)) return 0;
    struct tm copy=*out;
    *offset=(int64_t)_mkgmtime(&copy)-(int64_t)t;
#else
    if (!localtime_r(&t,out)) return 0;
    *offset=out->tm_gmtoff;
#endif
    return 1;
}
typedef struct { int64_t t; uint32_t west_sec, dst_sec; } Timesec;
typedef struct { int32_t minutes_west, dst_time; } Timezone;
static ABI int32_t utc_to_local(int64_t utc,int64_t *local,Timesec *ts,uint64_t *dst) {
    struct tm tm; int64_t offset;
    if (!kob_localtime((time_t)utc,&tm,&offset)) return KERR_EINVAL;
    int64_t dst_sec=tm.tm_isdst>0 ? 3600 : 0;
    if (local) *local=utc+offset;
    if (ts) { ts->t=utc; ts->west_sec=(uint32_t)(offset-dst_sec); ts->dst_sec=(uint32_t)dst_sec; }
    if (dst) *dst=(uint64_t)dst_sec;
    return 0;
}
static ABI int32_t local_to_utc(int64_t local,int64_t unused,int64_t *utc,Timezone *tz,int32_t *dst) {
    (void)unused;
    struct tm tm; int64_t offset;
    if (!kob_localtime((time_t)local,&tm,&offset)) return KERR_EINVAL;
    if (utc) *utc=local-offset;
    if (tz) { tz->minutes_west=(int32_t)(-offset/60); tz->dst_time=tm.tm_isdst>0; }
    if (dst) *dst=tm.tm_isdst>0 ? 3600 : 0;
    return 0;
}

/* ---- Kernel queries ---- */
/* Base PS4 (not Pro): the core's GPU memory layout and 1080p output path (as tlg_pc). */
static ABI int32_t is_neo_mode(void) { return 0; }
/* SCE_KERNEL_CPUMODE_6CPU: the player sizes its job workers for six cores. */
static ABI int32_t get_cpumode(void) { return 0; }
static ABI int32_t is_address_sanitizer_enabled(void) { return 0; }
/* A debugger label for a memory range: nothing to keep. */
static ABI int32_t set_virtual_range_name(const void *address,uint64_t size,const char *name) {
    if (runtime_verbose()) printf("Verbose: sceKernelSetVirtualRangeName(%p, %#llx, %s)\n",address,
                                  (unsigned long long)size,name ? name : "(null)");
    return 0;
}
/* libc.prx's heap statistics ask for the module segments; none are reported (as tlg_pc). */
static ABI int32_t module_segment_info(void *info) {
    (void)info; KOB_LOG_ONCE("sceKernelInternalMemoryGetModuleSegmentInfo: not reported (ESRCH)");
    return KERR_ESRCH;
}
/* PS4 priorities: 256 (highest) .. 767 (lowest) for every policy (shadPS4's values). */
static ABI int32_t sched_priority_max(int32_t policy) { (void)policy; return 767; }
static ABI int32_t sched_priority_min(int32_t policy) { (void)policy; return 256; }

/* _nanosleep: libc.prx's nanosleep/usleep go through it. */
typedef struct { int64_t sec, nsec; } GuestTimespec;
static ABI int32_t posix_nanosleep_raw(const GuestTimespec *request,GuestTimespec *remain) {
    if (!request) { *runtime_errno()=G_EFAULT; return -1; }
    if (request->sec<0 || request->nsec<0 || request->nsec>=1000000000) { *runtime_errno()=G_EINVAL; return -1; }
    runtime_wait_begin("sleep",NULL,NULL,NULL,RUNTIME_GUEST_FRAME());
    kob_sleep_ns((uint64_t)request->sec*1000000000u+(uint64_t)request->nsec);
    runtime_wait_end();
    if (remain) { remain->sec=0; remain->nsec=0; }
    return 0;
}

/* ---- POSIX semaphores ---- */
/* sem_t is a pointer on the PS4 (FreeBSD 9): it holds this object. */
#define SEM_MAGIC UINT32_C(0x4b4f4253)
#define SEM_VALUE_MAX UINT32_C(0x7fffffff)
typedef struct { uint32_t magic; uint32_t count; uint32_t waiters; char name[16]; } KobSem;
/* With raises left for blocked threads (runtime.h) the wait lasts one slice at most: the caller
 * checks the count again either way. */
static void futex_wait(uint32_t *word,uint32_t expected) {
    const int sliced=runtime_raise_sliced();
#ifdef _WIN32
    WaitOnAddress((volatile VOID *)word,&expected,sizeof(expected),sliced ? RUNTIME_RAISE_SLICE_MS : INFINITE);
#else
    struct timespec slice={0,(long)RUNTIME_RAISE_SLICE_MS*1000000};
    syscall(SYS_futex,word,FUTEX_WAIT_PRIVATE,expected,sliced ? &slice : NULL,NULL,0);
#endif
}
static void futex_wake(uint32_t *word) {
#ifdef _WIN32
    WakeByAddressSingle((PVOID)word);
#else
    syscall(SYS_futex,word,FUTEX_WAKE_PRIVATE,1,NULL,NULL,0);
#endif
}
static KobSem *sem_get(KobSem **sem) {
    KobSem *s=sem ? *sem : NULL;
    return s && s->magic==SEM_MAGIC ? s : NULL;
}
static ABI int32_t posix_sem_init(KobSem **sem,int32_t shared,uint32_t value) {
    (void)shared; /* one process */
    if (!sem || value>SEM_VALUE_MAX) { *runtime_errno()=G_EINVAL; return -1; }
    KobSem *s=calloc(1,sizeof(*s));
    if (!s) { *runtime_errno()=G_ENOSPC; return -1; }
    s->magic=SEM_MAGIC; s->count=value;
    snprintf(s->name,sizeof(s->name),"sem_t %p",(void *)sem);
    *sem=s;
    return 0;
}
static ABI int32_t posix_sem_destroy(KobSem **sem) {
    KobSem *s=sem_get(sem);
    if (!s) { *runtime_errno()=G_EINVAL; return -1; }
    if (__atomic_load_n(&s->waiters,__ATOMIC_ACQUIRE)) { *runtime_errno()=G_EBUSY; return -1; }
    s->magic=0; free(s); *sem=NULL;
    return 0;
}
static ABI int32_t posix_sem_wait(KobSem **sem) {
    KobSem *s=sem_get(sem);
    if (!s) { *runtime_errno()=G_EINVAL; return -1; }
    int marked=0;
    for (;;) {
        uint32_t c=__atomic_load_n(&s->count,__ATOMIC_ACQUIRE);
        while (c)
            if (__atomic_compare_exchange_n(&s->count,&c,c-1,1,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE)) {
                if (marked) runtime_wait_end();
                return 0;
            }
        if (!marked) { runtime_wait_begin("semaphore (sem_t)",s,s->name,NULL,RUNTIME_GUEST_FRAME()); marked=1; }
        __atomic_add_fetch(&s->waiters,1,__ATOMIC_ACQ_REL);
        futex_wait(&s->count,0); /* returns at once if a post came in between */
        __atomic_sub_fetch(&s->waiters,1,__ATOMIC_ACQ_REL);
        runtime_raise_poll(); /* a raise left for this thread (no lock is held here) */
    }
}
static ABI int32_t posix_sem_post(KobSem **sem) {
    KobSem *s=sem_get(sem);
    if (!s) { *runtime_errno()=G_EINVAL; return -1; }
    uint32_t c=__atomic_load_n(&s->count,__ATOMIC_ACQUIRE);
    do {
        if (c>=SEM_VALUE_MAX) { *runtime_errno()=G_EOVERFLOW; return -1; }
    } while (!__atomic_compare_exchange_n(&s->count,&c,c+1,1,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE));
    if (__atomic_load_n(&s->waiters,__ATOMIC_ACQUIRE)) futex_wake(&s->count);
    return 0;
}

/* ---- fcntl, chmod ---- */
/* Descriptors are runtime_file's (stdin/stdout/stderr are always there). Close-on-exec has no
 * meaning without exec, and non-blocking mode only matters for sockets, which never open. */
#define G_F_GETFD 1
#define G_F_SETFD 2
#define G_F_GETFL 3
#define G_F_SETFL 4
static ABI int32_t posix_fcntl(int32_t fd,int32_t command,int64_t argument) {
    (void)argument;
    if (fd<0) { *runtime_errno()=G_EBADF; return -1; }
    if (fd>2) {
        unsigned char stat_buffer[120]; /* FreeBSD struct stat */
        if (runtime_file_fstat(fd,stat_buffer)<0) { *runtime_errno()=G_EBADF; return -1; }
    }
    switch (command) {
    case G_F_GETFD: case G_F_SETFD: case G_F_SETFL: return 0;
    case G_F_GETFL: return fd==0 ? 0 /* O_RDONLY */ : fd<=2 ? 1 /* O_WRONLY */ : 2 /* O_RDWR */;
    default:
        if (runtime_verbose()) printf("Verbose: fcntl(%d, %d) not supported\n",fd,command);
        *runtime_errno()=G_EINVAL;
        return -1;
    }
}
/* /app0 is read-only on the console too (and here it is the user's game dump). */
static int read_only_path(const char *path) {
    return path[0]!='/' || !strncmp(path,"/app0",5) || !strncmp(path,"/hostapp",8);
}
static ABI int32_t posix_chmod(const char *path,uint32_t mode) {
    if (!path) { *runtime_errno()=G_EFAULT; return -1; }
    if (read_only_path(path)) { *runtime_errno()=G_EROFS; return -1; }
    char host[1024];
    int e=runtime_file_translate(path,host,sizeof(host));
    if (e) { *runtime_errno()=runtime_guest_errno(e); return -1; }
#ifdef _WIN32
    if (_chmod(host,(mode & 0222) ? _S_IREAD|_S_IWRITE : _S_IREAD)) { *runtime_errno()=runtime_guest_errno(errno); return -1; }
#else
    if (chmod(host,(mode_t)(mode & 07777))) { *runtime_errno()=runtime_guest_errno(errno); return -1; }
#endif
    return 0;
}

/* ---- pthread cleanup handlers ---- */
/* FreeBSD's __pthread_cleanup_push_imp keeps the node in the caller's 64-byte
 * struct _pthread_cleanup_info; pthread_cleanup_push (the function) allocates one. */
typedef void (ABI *CleanupRoutine)(void *);
typedef struct CleanupNode {
    struct CleanupNode *previous;
    CleanupRoutine routine;
    void *argument;
    int on_heap;
} CleanupNode;
_Static_assert(sizeof(CleanupNode)<=64,"fits struct _pthread_cleanup_info");
static _Thread_local CleanupNode *cleanup_top;
static void cleanup_on_exit(void) {
    while (cleanup_top) {
        CleanupNode *n=cleanup_top;
        cleanup_top=n->previous;
        n->routine(n->argument);
        if (n->on_heap) free(n);
    }
}
static void cleanup_hook(void) {
    static int installed;
    if (!__atomic_exchange_n(&installed,1,__ATOMIC_ACQ_REL)) runtime_set_thread_exit_hook(cleanup_on_exit);
}
static void cleanup_link(CleanupNode *n,CleanupRoutine routine,void *argument,int on_heap) {
    cleanup_hook();
    n->previous=cleanup_top; n->routine=routine; n->argument=argument; n->on_heap=on_heap;
    cleanup_top=n;
}
static ABI void cleanup_push_imp(CleanupRoutine routine,void *argument,CleanupNode *info) {
    if (info && routine) cleanup_link(info,routine,argument,0);
}
static ABI void cleanup_pop_imp(int32_t execute) {
    CleanupNode *n=cleanup_top;
    if (!n) return;
    cleanup_top=n->previous;
    if (execute) n->routine(n->argument);
    if (n->on_heap) free(n);
}
static ABI void cleanup_push(CleanupRoutine routine,void *argument) {
    CleanupNode *n=routine ? malloc(sizeof(*n)) : NULL;
    if (n) cleanup_link(n,routine,argument,1);
}

static const RuntimeExport exports[]={
    {"sceKernelCreateEventFlag",ef_create}, {"sceKernelDeleteEventFlag",ef_delete},
    {"sceKernelSetEventFlag",ef_set}, {"sceKernelClearEventFlag",ef_clear},
    {"sceKernelPollEventFlag",ef_poll}, {"sceKernelWaitEventFlag",ef_wait},
    {"sceKernelCancelEventFlag",ef_cancel},
    {"sceKernelConvertUtcToLocaltime",utc_to_local}, {"sceKernelConvertLocaltimeToUtc",local_to_utc},
    {"sceKernelIsNeoMode",is_neo_mode}, {"sceKernelGetCpumode",get_cpumode},
    {"sceKernelIsAddressSanitizerEnabled",is_address_sanitizer_enabled},
    {"sceKernelSetVirtualRangeName",set_virtual_range_name},
    {"sceKernelInternalMemoryGetModuleSegmentInfo",module_segment_info},
    {"sched_get_priority_max",sched_priority_max}, {"sched_get_priority_min",sched_priority_min},
    {"_nanosleep",posix_nanosleep_raw},
    {"sem_init",posix_sem_init}, {"sem_destroy",posix_sem_destroy},
    {"sem_wait",posix_sem_wait}, {"sem_post",posix_sem_post},
    {"fcntl",posix_fcntl}, {"chmod",posix_chmod},
    {"__pthread_cleanup_push_imp",cleanup_push_imp}, {"__pthread_cleanup_pop_imp",cleanup_pop_imp},
    {"pthread_cleanup_push",cleanup_push}, {"pthread_cleanup_pop",cleanup_pop_imp},
};
uintptr_t runtime_kob_kernel_resolve(const char *name) { return RUNTIME_LOOKUP(exports,name); }
