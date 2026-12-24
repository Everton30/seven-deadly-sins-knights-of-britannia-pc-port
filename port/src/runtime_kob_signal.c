/* Guest exception handlers: sceKernelInstallExceptionHandler, sceKernelRemoveExceptionHandler and
 * sceKernelRaiseException (library libkernel_unity, which Sony added for Unity's Mono).
 *
 * Mono installs handlers for SIGSEGV/SIGBUS/SIGILL/SIGFPE (managed null references, division by
 * zero) and for SIGUSR1, which its garbage collector raises on each thread to stop the world: the
 * handler records the thread's registers and stack pointer, then waits until the collection ends.
 * A handler is `void handler(int signal, OrbisUcontext *context)` with FreeBSD's amd64 ucontext
 * (0x500 bytes). It runs on the thread that faulted or was raised, with the registers it had;
 * the registers it leaves in the context are where the thread continues.
 *
 * Linux: faults reach the probe's signal handler, which offers the ones in guest code that it
 * did not resolve itself to runtime_guest_fault. A raise is a real-time signal sent with
 * pthread_kill to the target thread.
 * Windows: faults come from the probe's vectored handler (runtime_guest_exception). A raise at a
 * thread running guest code suspends it and redirects it to a trampoline that runs the handler on
 * that thread, then resumes where it was (RtlRestoreContext). A thread blocked in one of the
 * runtime's waits cannot be interrupted there (the first Windows run stopped the world for good:
 * Mono's idle threads never answered): the raise is left in its record and the wait runs it
 * within a slice (runtime.h, runtime_raise_poll). */
#define _GNU_SOURCE
#include "runtime_kob.h"
#include <errno.h>
#include <signal.h>
#include <stddef.h>
#include <stdio.h>
#include <string.h>
#ifdef _WIN32
#include <windows.h>
#else
#include <pthread.h>
#include <ucontext.h>
#include <unistd.h>
#include <asm/prctl.h>
#include <sys/syscall.h>
#endif

enum { O_SIGHUP=1, O_SIGILL=4, O_SIGFPE=8, O_SIGBUS=10, O_SIGSEGV=11, O_SIGUSR1=30 };
/* FreeBSD amd64 trap numbers (mc_trapno). */
enum { T_PRIVINFLT=1, T_PROTFLT=9, T_PAGEFLT=12, T_DIVIDE=18 };

typedef struct {
    uint64_t onstack, rdi, rsi, rdx, rcx, r8, r9, rax, rbx, rbp, r10, r11, r12, r13, r14, r15;
    int32_t trapno;
    uint16_t fs, gs;
    uint64_t addr;
    int32_t flags;
    uint16_t es, ds;
    uint64_t err, rip, cs, rflags, rsp, ss, len, fpformat, ownedfp, lbrfrom, lbrto, aux1, aux2;
    uint64_t fpstate[104];      /* FXSAVE area (XMM registers) */
    uint64_t fsbase, gsbase, spare[6];
} OrbisMcontext;
typedef struct {
    uint32_t sigmask[4];
    int32_t reserved0[12];
    OrbisMcontext mc;
    void *link;
    struct { void *sp; uint64_t size; int32_t flags, align; } stack;
    int32_t flags;
    int32_t spare[4];
    int32_t reserved1[3];
} OrbisUcontext;
_Static_assert(offsetof(OrbisMcontext,trapno)==128 && offsetof(OrbisMcontext,rip)==160 &&
               offsetof(OrbisMcontext,rsp)==184 && offsetof(OrbisMcontext,fpstate)==256 &&
               sizeof(OrbisMcontext)==0x480,"FreeBSD amd64 mcontext layout");
_Static_assert(offsetof(OrbisUcontext,mc)==0x40 && sizeof(OrbisUcontext)==0x500,"PS4 ucontext layout");
#define MC_FPFMT_XMM 0x10002
#define MC_FPOWNED_FPU 0x20001
/* rflags bits a handler may change (CF PF AF ZF SF DF OF); the others stay the host's. */
#define USER_FLAGS UINT64_C(0xcd5)

typedef void (ABI *GuestHandler)(int32_t, void *);
static GuestHandler handlers[32];
/* Stack pointer of the handler running on this thread (0: none): a fault below it, on the same
 * stack, happened inside the handler and is not offered again. A handler that leaves by
 * restoring another context never returns here; a later fault above this point is a new one. */
static _Thread_local uintptr_t active_frame;
static unsigned long passed_faults;

static int allowed(int32_t signum) {
    return signum==O_SIGHUP || signum==O_SIGILL || signum==O_SIGFPE || signum==O_SIGBUS ||
           signum==O_SIGSEGV || signum==O_SIGUSR1;
}
static GuestHandler handler_for(int32_t signum) { return __atomic_load_n(&handlers[signum],__ATOMIC_ACQUIRE); }
static int nested(uintptr_t interrupted_sp) {
    return active_frame && interrupted_sp<active_frame && active_frame-interrupted_sp<UINT64_C(8)*1024*1024;
}
static void note_pass(int32_t signum,uintptr_t rip,uintptr_t address) {
    unsigned long n=__atomic_add_fetch(&passed_faults,1,__ATOMIC_RELAXED);
    if (n>8 && n%1000) return;
    uint64_t offset=0;
    const char *module=runtime_module_of(rip,&offset);
    char line[200];
    int length=snprintf(line,sizeof(line),"Runtime: guest fault (signal %d, address %#llx) at %s+0x%llx passed to the game's handler (%lu so far)\n",
                        (int)signum,(unsigned long long)address,module ? module : "?",(unsigned long long)offset,n);
    if (length>0) fwrite(line,1,(size_t)length,stdout);
}
static void call_handler(GuestHandler handler,int32_t signum,OrbisUcontext *uc) {
    uintptr_t previous=active_frame;
    active_frame=(uintptr_t)__builtin_frame_address(0);
    handler(signum,uc);
    active_frame=previous;
}

#ifndef _WIN32
/* ---- Linux ---- */
static const int gpr_map[][2]={
    {offsetof(OrbisMcontext,rdi),REG_RDI}, {offsetof(OrbisMcontext,rsi),REG_RSI}, {offsetof(OrbisMcontext,rdx),REG_RDX},
    {offsetof(OrbisMcontext,rcx),REG_RCX}, {offsetof(OrbisMcontext,r8),REG_R8}, {offsetof(OrbisMcontext,r9),REG_R9},
    {offsetof(OrbisMcontext,rax),REG_RAX}, {offsetof(OrbisMcontext,rbx),REG_RBX}, {offsetof(OrbisMcontext,rbp),REG_RBP},
    {offsetof(OrbisMcontext,r10),REG_R10}, {offsetof(OrbisMcontext,r11),REG_R11}, {offsetof(OrbisMcontext,r12),REG_R12},
    {offsetof(OrbisMcontext,r13),REG_R13}, {offsetof(OrbisMcontext,r14),REG_R14}, {offsetof(OrbisMcontext,r15),REG_R15},
    {offsetof(OrbisMcontext,rip),REG_RIP}, {offsetof(OrbisMcontext,rsp),REG_RSP},
};
#define GPR_COUNT (sizeof(gpr_map)/sizeof(*gpr_map))
static void from_host(OrbisUcontext *uc,const ucontext_t *host,uintptr_t address,int32_t trapno) {
    memset(uc,0,sizeof(*uc));
    OrbisMcontext *m=&uc->mc;
    const greg_t *g=host->uc_mcontext.gregs;
    for (size_t i=0;i<GPR_COUNT;++i) {
        uint64_t value=(uint64_t)g[gpr_map[i][1]];
        memcpy((char *)m+gpr_map[i][0],&value,8);
    }
    m->rflags=(uint64_t)g[REG_EFL];
    m->err=(uint64_t)g[REG_ERR];
    m->trapno=trapno; m->addr=address;
    m->cs=0x43; m->ss=0x3b; /* FreeBSD user selectors */
    m->len=sizeof(*m); m->fpformat=MC_FPFMT_XMM; m->ownedfp=MC_FPOWNED_FPU;
    if (host->uc_mcontext.fpregs) memcpy(m->fpstate,host->uc_mcontext.fpregs,512);
    unsigned long tcb=0; /* the guest's FS base is the host's GS base (link_*.py rewrote fs:[0]) */
    if (!syscall(SYS_arch_prctl,ARCH_GET_GS,&tcb)) m->fsbase=tcb;
}
static void to_host(ucontext_t *host,const OrbisUcontext *uc) {
    const OrbisMcontext *m=&uc->mc;
    greg_t *g=host->uc_mcontext.gregs;
    for (size_t i=0;i<GPR_COUNT;++i) {
        uint64_t value;
        memcpy(&value,(const char *)m+gpr_map[i][0],8);
        g[gpr_map[i][1]]=(greg_t)value;
    }
    g[REG_EFL]=(greg_t)(((uint64_t)g[REG_EFL] & ~USER_FLAGS) | (m->rflags & USER_FLAGS));
}
static void dispatch(GuestHandler handler,int32_t signum,ucontext_t *host,uintptr_t address,int32_t trapno) {
    OrbisUcontext uc __attribute__((aligned(64)));
    from_host(&uc,host,address,trapno);
    call_handler(handler,signum,&uc);
    to_host(host,&uc);
}
int runtime_guest_fault(int sig,void *siginfo,void *context) {
    int32_t signum=sig==SIGSEGV ? O_SIGSEGV : sig==SIGBUS ? O_SIGBUS : sig==SIGILL ? O_SIGILL : sig==SIGFPE ? O_SIGFPE : 0;
    GuestHandler handler=signum ? handler_for(signum) : NULL;
    if (!handler) return 0;
    ucontext_t *host=context;
    uintptr_t rip=(uintptr_t)host->uc_mcontext.gregs[REG_RIP], sp=(uintptr_t)host->uc_mcontext.gregs[REG_RSP];
    /* Faults in the runtime or a host library are the probe's to report. */
    if (!kob_guest_address(rip) || nested(sp)) return 0;
    const siginfo_t *info=siginfo;
    uintptr_t address=info ? (uintptr_t)info->si_addr : 0;
    note_pass(signum,rip,address);
    /* The handler may leave by restoring a context instead of returning: keep the signal open. */
    sigset_t open;
    sigemptyset(&open); sigaddset(&open,sig);
    pthread_sigmask(SIG_UNBLOCK,&open,NULL);
    int32_t trapno=signum==O_SIGSEGV ? T_PAGEFLT : signum==O_SIGBUS ? T_PROTFLT : signum==O_SIGILL ? T_PRIVINFLT : T_DIVIDE;
    dispatch(handler,signum,host,address,trapno);
    return 1;
}
/* SIGFPE: the probe does not catch it; installed with the game's handler. */
static void fpe_handler(int sig,siginfo_t *info,void *context) {
    if (runtime_guest_fault(sig,info,context)) return;
    static const char line[]="Guest fault: SIGFPE (integer division) not handled\n";
    ssize_t written=write(2,line,sizeof(line)-1); (void)written;
    signal(SIGFPE,SIG_DFL); /* the instruction runs again and ends the process */
}
static int raise_signal(void) { return SIGRTMIN+3; }
static void raise_handler(int sig,siginfo_t *info,void *context) {
    (void)sig; (void)info;
    GuestHandler handler=handler_for(O_SIGUSR1);
    if (!handler) return;
    int saved=errno;
    int32_t guest_errno=*runtime_errno();
    dispatch(handler,O_SIGUSR1,context,0,0);
    *runtime_errno()=guest_errno;
    errno=saved;
}
static void install_host(int sig,void (*function)(int,siginfo_t *,void *)) {
    struct sigaction action;
    memset(&action,0,sizeof(action));
    action.sa_sigaction=function;
    action.sa_flags=SA_SIGINFO|SA_RESTART;
    sigemptyset(&action.sa_mask);
    sigaction(sig,&action,NULL);
}
static void host_handlers(int32_t signum) {
    static int fpe, raise_ready;
    if (signum==O_SIGFPE && !__atomic_exchange_n(&fpe,1,__ATOMIC_ACQ_REL)) install_host(SIGFPE,fpe_handler);
    if (signum==O_SIGUSR1 && !__atomic_exchange_n(&raise_ready,1,__ATOMIC_ACQ_REL)) install_host(raise_signal(),raise_handler);
}
static int32_t raise_on(void *thread) {
    pthread_t host;
    if (!runtime_thread_host(thread,NULL,&host)) return KERR(3);
    host_handlers(O_SIGUSR1);
    return pthread_kill(host,raise_signal()) ? KERR(3) : 0;
}
#else
/* ---- Windows ---- */
static void from_win(OrbisUcontext *uc,const CONTEXT *c,uintptr_t address,int32_t trapno) {
    memset(uc,0,sizeof(*uc));
    OrbisMcontext *m=&uc->mc;
    m->rdi=c->Rdi; m->rsi=c->Rsi; m->rdx=c->Rdx; m->rcx=c->Rcx; m->r8=c->R8; m->r9=c->R9;
    m->rax=c->Rax; m->rbx=c->Rbx; m->rbp=c->Rbp; m->r10=c->R10; m->r11=c->R11; m->r12=c->R12;
    m->r13=c->R13; m->r14=c->R14; m->r15=c->R15; m->rip=c->Rip; m->rsp=c->Rsp; m->rflags=c->EFlags;
    m->trapno=trapno; m->addr=address;
    m->cs=0x43; m->ss=0x3b;
    m->len=sizeof(*m); m->fpformat=MC_FPFMT_XMM; m->ownedfp=MC_FPOWNED_FPU;
    memcpy(m->fpstate,&c->FltSave,512);
}
static void to_win(CONTEXT *c,const OrbisUcontext *uc) {
    const OrbisMcontext *m=&uc->mc;
    c->Rdi=m->rdi; c->Rsi=m->rsi; c->Rdx=m->rdx; c->Rcx=m->rcx; c->R8=m->r8; c->R9=m->r9;
    c->Rax=m->rax; c->Rbx=m->rbx; c->Rbp=m->rbp; c->R10=m->r10; c->R11=m->r11; c->R12=m->r12;
    c->R13=m->r13; c->R14=m->r14; c->R15=m->r15; c->Rip=m->rip; c->Rsp=m->rsp;
    c->EFlags=(DWORD)((c->EFlags & ~USER_FLAGS) | (m->rflags & USER_FLAGS));
}
int runtime_guest_exception(void *pointers) {
    EXCEPTION_POINTERS *p=pointers;
    const EXCEPTION_RECORD *record=p->ExceptionRecord;
    DWORD code=record->ExceptionCode;
    int32_t signum=0, trapno=0;
    switch (code) {
    case EXCEPTION_ACCESS_VIOLATION: case EXCEPTION_IN_PAGE_ERROR: signum=O_SIGSEGV; trapno=T_PAGEFLT; break;
    case EXCEPTION_DATATYPE_MISALIGNMENT: signum=O_SIGBUS; trapno=T_PROTFLT; break;
    case EXCEPTION_ILLEGAL_INSTRUCTION: case EXCEPTION_PRIV_INSTRUCTION: signum=O_SIGILL; trapno=T_PRIVINFLT; break;
    case EXCEPTION_INT_DIVIDE_BY_ZERO: case EXCEPTION_INT_OVERFLOW: signum=O_SIGFPE; trapno=T_DIVIDE; break;
    default: return 0; /* stack overflow included: there is no stack left to run a handler on */
    }
    GuestHandler handler=handler_for(signum);
    CONTEXT *c=p->ContextRecord;
    if (!handler || !kob_guest_address((uintptr_t)c->Rip) || nested((uintptr_t)c->Rsp)) return 0;
    uintptr_t address=(code==EXCEPTION_ACCESS_VIOLATION || code==EXCEPTION_IN_PAGE_ERROR) && record->NumberParameters>=2
                      ? (uintptr_t)record->ExceptionInformation[1] : (uintptr_t)record->ExceptionAddress;
    note_pass(signum,(uintptr_t)c->Rip,address);
    OrbisUcontext uc __attribute__((aligned(64)));
    from_win(&uc,c,address,trapno);
    call_handler(handler,signum,&uc);
    to_win(c,&uc);
    return 1;
}

/* Raise: the target runs kob_hijack_entry(frame) on its own stack, below its red zone. The
 * entry stub keeps the live RAX (a system call in progress returns its status there) and the
 * full vector state (XSAVE: CONTEXT_FULL holds only the low halves of YMM registers). */
typedef struct HijackFrame {
    CONTEXT context;            /* first: the entry stub writes context.Rax at offset 0x78 */
    void *xsave;                /* at sizeof(CONTEXT): the stub's XSAVE area (64-byte aligned) */
    int32_t signum;
    OrbisUcontext uc __attribute__((aligned(64)));
} HijackFrame;
_Static_assert(offsetof(CONTEXT,Rax)==0x78 && sizeof(CONTEXT)==0x4d0 && offsetof(HijackFrame,xsave)==0x4d0,
               "offsets used by kob_hijack_entry");
void kob_hijack_entry(void);
__attribute__((noreturn,used)) void kob_hijack_body(HijackFrame *frame);
__asm__(".text\n.globl kob_hijack_entry\nkob_hijack_entry:\n"
        "\tmovq %rax, 0x78(%rcx)\n"
        "\tmovq 0x4d0(%rcx), %r8\n"
        "\tmovl $-1, %eax\n\tmovl $-1, %edx\n"
        "\txsave64 (%r8)\n"
        "\tjmp kob_hijack_body\n");
void kob_hijack_body(HijackFrame *frame) {
    frame->uc.mc.rax=frame->context.Rax;
    GuestHandler handler=handler_for(frame->signum);
    if (handler) {
        int32_t guest_errno=*runtime_errno();
        DWORD last_error=GetLastError();
        call_handler(handler,frame->signum,&frame->uc);
        to_win(&frame->context,&frame->uc);
        SetLastError(last_error);
        *runtime_errno()=guest_errno;
    }
    __asm__ volatile("movl $-1, %%eax\n\tmovl $-1, %%edx\n\txrstor64 (%0)" : : "r"(frame->xsave) : "rax","rdx","memory");
    RtlRestoreContext(&frame->context,NULL);
    __builtin_unreachable();
}
static uint32_t xsave_size(void) {
    static uint32_t size;
    if (!size) {
        uint32_t a=0xd, b=0, c=0, d=0;
        __asm__("cpuid" : "+a"(a), "=b"(b), "+c"(c), "=d"(d));
        size=b ? (b+63)&~63u : 4096;
    }
    return size;
}
/* Runs the game's SIGUSR1 handler on this thread now: a raise to itself, or one left for it while
 * it was blocked in a runtime wait (runtime_raise_poll). The context is the host's at this point;
 * the guest frames are above it on the same stack, so a collector scanning from it sees them. */
static void raise_here(void) {
    GuestHandler handler=handler_for(O_SIGUSR1);
    if (!handler) return;
    static unsigned long ran;
    if (__atomic_add_fetch(&ran,1,__ATOMIC_RELAXED)<=12)
        printf("Runtime: SIGUSR1 handler running on thread %lu (raised at itself or left for its wait)\n",GetCurrentThreadId());
    int32_t guest_errno=*runtime_errno();
    DWORD last_error=GetLastError();
    CONTEXT c __attribute__((aligned(16)));
    memset(&c,0,sizeof(c));
    RtlCaptureContext(&c);
    OrbisUcontext uc __attribute__((aligned(64)));
    from_win(&uc,&c,0,0);
    call_handler(handler,O_SIGUSR1,&uc);
    SetLastError(last_error);
    *runtime_errno()=guest_errno;
}
/* Redirects the suspended target, stopped in guest code, to kob_hijack_entry. */
static int hijack(HANDLE target,const CONTEXT *c) {
    const uint32_t xsize=xsave_size();
    uintptr_t below=(uintptr_t)c->Rsp-128; /* the guest's System V red zone */
    uintptr_t xsave=(below-xsize)&~(uintptr_t)63;
    HijackFrame *frame=(HijackFrame *)((xsave-sizeof(HijackFrame))&~(uintptr_t)63);
    memset(frame,0,sizeof(*frame));
    memset((void *)xsave,0,xsize); /* XRSTOR needs a clean header */
    frame->context=*c;
    frame->xsave=(void *)xsave;
    frame->signum=O_SIGUSR1;
    from_win(&frame->uc,c,0,0);
    uintptr_t entry_sp=(uintptr_t)frame-40; /* return slot and the 32-byte home area; frame is 64-aligned */
    *(uint64_t *)entry_sp=0;
    CONTEXT redirect=*c;
    redirect.Rsp=entry_sp; redirect.Rip=(DWORD64)(uintptr_t)kob_hijack_entry; redirect.Rcx=(DWORD64)(uintptr_t)frame;
    return SetThreadContext(target,&redirect)!=0;
}
/* A raise at another thread. Windows interrupts a thread only where it runs user code, and a wait
 * in the kernel goes on until it ends. So a thread found in guest code is redirected to the
 * handler at once. One found in the runtime or a host library is left running: the raise waits in
 * its record, the runtime's waits run it within a slice (runtime.h), and a host thread looks at the
 * thread again every millisecond to redirect it once it is back in guest code. Each side claims
 * the raise with an exchange: it runs once. Redirecting a thread in host code could stop it inside
 * a host lock (a wait's own, the C library's) that the collecting thread needs next.
 *
 * One attempt: 1 when nothing is left to do (the raise ran in a wait slice or was redirected now,
 * or the thread is gone), 0 when the thread was in host code (at *where). */
static int deliver(HANDLE target,int32_t *pending,uintptr_t *where) {
    if (!__atomic_load_n(pending,__ATOMIC_ACQUIRE)) return 1;
    if (WaitForSingleObject(target,0)==WAIT_OBJECT_0 || SuspendThread(target)==(DWORD)-1) {
        __atomic_store_n(pending,0,__ATOMIC_RELEASE);
        return 1;
    }
    CONTEXT c __attribute__((aligned(16)));
    memset(&c,0,sizeof(c));
    c.ContextFlags=CONTEXT_FULL;
    int done=1;
    if (!GetThreadContext(target,&c)) __atomic_store_n(pending,0,__ATOMIC_RELEASE);
    else if (kob_guest_address((uintptr_t)c.Rip)) {
        if (__atomic_exchange_n(pending,0,__ATOMIC_ACQ_REL) && !hijack(target,&c))
            fputs("Runtime: SIGUSR1 redirect failed (SetThreadContext)\n",stderr);
    } else {
        done=0;
        if (where) *where=(uintptr_t)c.Rip;
    }
    ResumeThread(target);
    return done;
}
/* Raises at threads that were in host code, retried by a host thread: the raiser returns at once,
 * as pthread_kill does, so the collector's raises at all its threads are under way together. */
#define RETRY_SLOTS 128
typedef struct { HANDLE target; int32_t *pending; DWORD tid; ULONGLONG since; int reported; } Retry;
static Retry retries[RETRY_SLOTS];
static unsigned retry_count;
static SRWLOCK retry_lock=SRWLOCK_INIT;
static HANDLE retry_wakeup;
static INIT_ONCE retry_once=INIT_ONCE_STATIC_INIT;
static void report_stuck(const Retry *r,uintptr_t rip) {
    HMODULE module=NULL;
    char name[MAX_PATH]="?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS|GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)rip,&module) && module)
        GetModuleFileNameA(module,name,sizeof(name));
    const char *base=strrchr(name,'\\');
    printf("Runtime: SIGUSR1 for thread %lu still pending after 2 s: it is at %s+0x%llx, outside guest code and the runtime's waits\n",
           (unsigned long)r->tid,base ? base+1 : name,(unsigned long long)(module ? rip-(uintptr_t)module : rip));
}
static DWORD WINAPI retry_thread(void *unused) {
    (void)unused;
    for (;;) {
        AcquireSRWLockExclusive(&retry_lock);
        for (unsigned i=0;i<retry_count;) {
            Retry *r=&retries[i];
            uintptr_t rip=0;
            if (deliver(r->target,r->pending,&rip)) {
                CloseHandle(r->target);
                *r=retries[--retry_count];
                continue;
            }
            if (!r->reported && GetTickCount64()-r->since>=2000) { r->reported=1; report_stuck(r,rip); }
            ++i;
        }
        unsigned left=retry_count;
        ReleaseSRWLockExclusive(&retry_lock);
        if (left) Sleep(1);
        else WaitForSingleObject(retry_wakeup,INFINITE);
    }
    return 0;
}
static BOOL CALLBACK start_retries(PINIT_ONCE once,PVOID parameter,PVOID *context) {
    (void)once; (void)parameter; (void)context;
    retry_wakeup=CreateEventA(NULL,FALSE,FALSE,NULL);
    HANDLE thread=retry_wakeup ? CreateThread(NULL,256*1024,retry_thread,NULL,0,NULL) : NULL;
    if (!thread) return FALSE;
    CloseHandle(thread);
    return TRUE;
}
static int32_t raise_on(void *thread) {
    uint64_t tid=0;
    if (!runtime_thread_host(thread,&tid,NULL)) return KERR(3);
    if (!handler_for(O_SIGUSR1)) return 0;
    if (tid==GetCurrentThreadId()) { raise_here(); return 0; }
    int32_t *pending=runtime_raise_flag(thread);
    if (!pending) return KERR(3);
    HANDLE target=OpenThread(THREAD_SUSPEND_RESUME|THREAD_GET_CONTEXT|THREAD_SET_CONTEXT|SYNCHRONIZE,FALSE,(DWORD)tid);
    if (!target) return KERR(3);
    __atomic_store_n(pending,1,__ATOMIC_RELEASE);
    static unsigned long raises;
    const int logged=__atomic_add_fetch(&raises,1,__ATOMIC_RELAXED)<=12; /* the first few, for the log */
    if (deliver(target,pending,NULL)) {
        if (logged) printf("Runtime: SIGUSR1 at thread %llu: delivered at once\n",(unsigned long long)tid);
        CloseHandle(target);
        return 0;
    }
    if (logged) printf("Runtime: SIGUSR1 at thread %llu: in host code, left pending for its wait\n",(unsigned long long)tid);
    if (InitOnceExecuteOnce(&retry_once,start_retries,NULL,NULL)) {
        AcquireSRWLockExclusive(&retry_lock);
        if (retry_count<RETRY_SLOTS) {
            retries[retry_count++]=(Retry){.target=target,.pending=pending,.tid=(DWORD)tid,.since=GetTickCount64()};
            target=NULL;
        }
        ReleaseSRWLockExclusive(&retry_lock);
        if (!target) { SetEvent(retry_wakeup); return 0; }
    }
    while (!deliver(target,pending,NULL)) Sleep(1); /* no retry thread or no free slot: here */
    CloseHandle(target);
    return 0;
}
/* SIGUSR1 installed: the runtime's waits slice from now on to run raises (runtime.h). */
static void host_handlers(int32_t signum) {
    if (signum==O_SIGUSR1) runtime_raise_set_runner(raise_here);
}
#endif

static ABI int32_t install_handler(int32_t signum,GuestHandler handler) {
    if (!allowed(signum) || !handler) return KERR(22);
    GuestHandler expected=NULL;
    if (!__atomic_compare_exchange_n(&handlers[signum],&expected,handler,0,__ATOMIC_ACQ_REL,__ATOMIC_ACQUIRE))
        return KERR(35); /* EAGAIN: one handler per signal */
    host_handlers(signum);
    printf("Runtime: guest exception handler for signal %d installed\n",(int)signum);
    return 0;
}
static ABI int32_t remove_handler(int32_t signum) {
    if (!allowed(signum)) return KERR(22);
    __atomic_store_n(&handlers[signum],NULL,__ATOMIC_RELEASE);
    printf("Runtime: guest exception handler for signal %d removed\n",(int)signum);
    return 0;
}
static ABI int32_t raise_exception(void *thread,int32_t signum) {
    if (signum!=O_SIGUSR1) return KERR(22);
    return raise_on(thread);
}

static const RuntimeExport table[]={
    {"sceKernelInstallExceptionHandler",install_handler}, {"sceKernelRemoveExceptionHandler",remove_handler},
    {"sceKernelRaiseException",raise_exception},
};
uintptr_t runtime_kob_signal_resolve(const char *name) { return RUNTIME_LOOKUP(table,name); }
