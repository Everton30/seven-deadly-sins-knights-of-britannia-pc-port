/* Game modules loaded at run time (sceKernelLoadStartModule, sceKernelDlsym) and module queries.
 *
 * Every module of Knights of Britannia is linked into the probe image by link_modules.py
 * (G3PROBE6): the eboot's dependencies (libc, Fios2, mono-ps4, MonoAssembliesPS4) start at boot,
 * the plugins Mono opens for [DllImport] (cri_ware_unity, the Sony NP/save/dialog wrappers) and
 * libSceNpToolkit2 start here, at their first sceKernelLoadStartModule, after the modules they
 * import from, as the PS4 dynamic linker does. A path that is not one of these files gets
 * ENOENT: Mono's class libraries name Windows/Linux libraries (kernel32, libc, MonoPosixHelper...)
 * and only throw DllNotFoundException when that code runs.
 *
 * sceKernelDlsym takes a symbol name; PS4 modules export NIDs, so the name is hashed the way the
 * PS4 dynamic linker does (SHA-1, see kob_nid) and looked up among the exports of that module.
 * Registry entry 0 is the eboot; a module handle is its registry entry. */
#define _GNU_SOURCE
#include "runtime_kob.h"
#include "gpu/tlggpu.h"
#include <ctype.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_MODULES 32
#define KERR_ENOENT KERR(2)
#define KERR_ESRCH KERR(3)
#define KERR_ENOMEM KERR(12)
#define KERR_EFAULT KERR(14)
#define KERR_EINVAL KERR(22)

/* ---- NIDs ---- */
typedef struct { uint32_t h[5]; uint64_t length; unsigned char block[64]; size_t used; } Sha1;
static uint32_t rotate(uint32_t x,int n) { return (x<<n)|(x>>(32-n)); }
static void sha1_block(Sha1 *s,const unsigned char *p) {
    uint32_t w[80];
    for (int i=0;i<16;++i) w[i]=(uint32_t)p[4*i]<<24|(uint32_t)p[4*i+1]<<16|(uint32_t)p[4*i+2]<<8|p[4*i+3];
    for (int i=16;i<80;++i) w[i]=rotate(w[i-3]^w[i-8]^w[i-14]^w[i-16],1);
    uint32_t a=s->h[0], b=s->h[1], c=s->h[2], d=s->h[3], e=s->h[4];
    for (int i=0;i<80;++i) {
        uint32_t f, k;
        if (i<20) { f=(b&c)|(~b&d); k=0x5A827999; }
        else if (i<40) { f=b^c^d; k=0x6ED9EBA1; }
        else if (i<60) { f=(b&c)|(b&d)|(c&d); k=0x8F1BBCDC; }
        else { f=b^c^d; k=0xCA62C1D6; }
        uint32_t t=rotate(a,5)+f+e+k+w[i];
        e=d; d=c; c=rotate(b,30); b=a; a=t;
    }
    s->h[0]+=a; s->h[1]+=b; s->h[2]+=c; s->h[3]+=d; s->h[4]+=e;
}
static void sha1_init(Sha1 *s) {
    static const uint32_t start[5]={0x67452301,0xEFCDAB89,0x98BADCFE,0x10325476,0xC3D2E1F0};
    memcpy(s->h,start,sizeof(start)); s->length=0; s->used=0;
}
static void sha1_update(Sha1 *s,const void *data,size_t size) {
    const unsigned char *p=data;
    s->length+=size;
    while (size) {
        size_t n=64-s->used;
        if (n>size) n=size;
        memcpy(s->block+s->used,p,n);
        s->used+=n; p+=n; size-=n;
        if (s->used==64) { sha1_block(s,s->block); s->used=0; }
    }
}
static void sha1_final(Sha1 *s,unsigned char out[20]) {
    uint64_t bits=s->length*8;
    static const unsigned char pad=0x80, zero=0;
    sha1_update(s,&pad,1);
    while (s->used!=56) sha1_update(s,&zero,1);
    unsigned char length[8];
    for (int i=0;i<8;++i) length[i]=(unsigned char)(bits>>(56-8*i));
    sha1_update(s,length,8);
    for (int i=0;i<5;++i)
        for (int j=0;j<4;++j) out[4*i+j]=(unsigned char)(s->h[i]>>(24-8*j));
}
/* base64("+-" alphabet) of the first 8 bytes of SHA-1(name + key), read as a little-endian
 * integer, keeping 11 characters. */
void kob_nid(const char *name,char out[12]) {
    static const unsigned char key[16]={0x51,0x8D,0x64,0xA6,0x35,0xDE,0xD8,0xC1,0xE6,0xB0,0x39,0xB1,0xC3,0xE5,0x52,0x30};
    static const char alphabet[]="ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+-";
    Sha1 s; unsigned char digest[20];
    sha1_init(&s);
    sha1_update(&s,name,strlen(name));
    sha1_update(&s,key,sizeof(key));
    sha1_final(&s,digest);
    uint64_t x=0;
    for (int i=7;i>=0;--i) x=(x<<8)|digest[i];
    for (int i=0;i<11;++i) {
        int shift=58-6*i;
        out[i]=alphabet[(shift>=0 ? x>>shift : x<<-shift)&63];
    }
    out[11]=0;
}

/* ---- Registry ---- */
typedef struct { int started, starting, result; } ModuleState;
static RuntimeModule modules[MAX_MODULES];
static ModuleState states[MAX_MODULES];
static size_t module_count;
static RuntimeModuleExport *exports;
static size_t export_count;
#ifdef _WIN32
static pthread_mutex_t start_lock=PTHREAD_RECURSIVE_MUTEX_INITIALIZER;
#else
static pthread_mutex_t start_lock=PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
#endif

void runtime_modules_register(const RuntimeModule *list,size_t count,const RuntimeModuleExport *table,size_t table_count) {
    if (count>MAX_MODULES) { fprintf(stderr,"STOP: %zu modules (at most %d)\n",count,MAX_MODULES); exit(21); }
    memcpy(modules,list,count*sizeof(*list));
    for (size_t i=0;i<count;++i) modules[i].name[sizeof(modules[i].name)-1]=0;
    module_count=count;
    free(exports);
    exports=table_count ? malloc(table_count*sizeof(*table)) : NULL;
    if (table_count && !exports) { fputs("STOP: no memory for the module exports\n",stderr); exit(21); }
    if (table_count) memcpy(exports,table,table_count*sizeof(*table));
    export_count=table_count;
    states[0].started=1; /* the eboot */
    size_t lazy=0;
    for (size_t i=0;i<count;++i) lazy+=modules[i].lazy!=0;
    printf("Runtime: %zu game modules (%zu started on demand), %zu exports for sceKernelDlsym\n",count,lazy,table_count);
}
/* ---- Render resolution ----
 * The Unity 5.5 player of this game sizes its back buffer once, at start, from two ints of its
 * PS4 player settings that MonoAssembliesPS4.prx exports: the video out initial width and the
 * base mode one, 1920 both. Its display setup (eboot 0xe28456) takes the second on a base PS4
 * when it is a multiple of 32 from 1280 to the first, else the first, and makes the height 9/16
 * of it; the display buffers it registers have that size. No other code reads them, and the
 * game's scripts never call Screen.SetResolution. Both become the width of tlg.ini's
 * render_resolution (the port menu) once the module has started, before the game's main; the
 * presenter scales the image to the window (FSR 1 when the menu turns it on). */
int kob_render_width(const char *resolution) {
    static const struct { const char *name; int width; } widths[]={
        {"720p",1280}, {"900p",1600}, {"1440p",2560}, {"1800p",3200}, {"4K",3840}};
    if (!resolution) return 0;
    for (size_t i=0;i<sizeof(widths)/sizeof(*widths);++i)
        if (!strcmp(resolution,widths[i].name)) return widths[i].width;
    return 0;
}
int kob_set_render_width(int32_t *initial_width,int32_t *base_mode_width,int width) {
    if (!initial_width || !base_mode_width || *initial_width!=1920 || *base_mode_width!=1920 ||
        width<1280 || width>3840 || width%32) return 0;
    *initial_width=width;
    *base_mode_width=width;
    return 1;
}
static void apply_render_resolution(size_t index) {
    int32_t *initial=NULL, *base=NULL;
    for (size_t i=0;i<export_count;++i) {
        if (exports[i].module!=(uint32_t)index || exports[i].kind!=2) continue;
        if (!strcmp(exports[i].nid,"QBbo2kzANmQ")) initial=(int32_t *)exports[i].address;
        else if (!strcmp(exports[i].nid,"iEfUiWkJ3PI")) base=(int32_t *)exports[i].address;
    }
    if (!initial || !base || *initial!=1920 || *base!=1920) {
        printf("Runtime: render resolution: %s has no 1920 video out widths (%d, %d): the game "
               "keeps its own (KoB)\n",modules[index].name,initial ? *initial : -1,base ? *base : -1);
        return;
    }
    tlggpu_render_resolution_offered(1);
    const char *resolution=tlggpu_render_resolution();
    const int width=kob_render_width(resolution);
    if (!width) {
        if (resolution && strcmp(resolution,"native"))
            printf("Runtime: render resolution %s is not one this game takes: 1920x1080 (KoB)\n",resolution);
        return;
    }
    kob_set_render_width(initial,base,width);
    printf("Runtime: render resolution %dx%d (tlg.ini render_resolution=%s) (KoB)\n",width,width*9/16,resolution);
}
void runtime_module_started(size_t index,int result) {
    if (index>=module_count) return;
    states[index].result=result;
    if (!result) {
        const char *name=modules[index].name;
        const size_t length=strlen(name), suffix=strlen("MonoAssembliesPS4.prx");
        if (length>=suffix && !strcmp(name+length-suffix,"MonoAssembliesPS4.prx")) apply_render_resolution(index);
    }
    __atomic_store_n(&states[index].started,1,__ATOMIC_RELEASE);
}
static int find_address(uintptr_t address) {
    for (size_t i=0;i<module_count;++i)
        if (address>=modules[i].base && address-modules[i].base<modules[i].size) return (int)i;
    return -1;
}
const char *runtime_module_of(uintptr_t address,uint64_t *offset) {
    int i=find_address(address);
    if (i<0) return NULL;
    if (offset) *offset=address-modules[i].base;
    return modules[i].name;
}
int kob_guest_address(uintptr_t address) { return find_address(address)>=0; }
static int started(size_t index) { return __atomic_load_n(&states[index].started,__ATOMIC_ACQUIRE); }

/* "/app0/Media/Plugins/x.prx", "app0/...", "Media/..." -> the module whose game path matches. */
static int find_path(const char *path) {
    while (*path=='/') ++path;
    if (!strncmp(path,"app0/",5)) path+=5;
    while (*path=='/') ++path;
    for (size_t i=1;i<module_count;++i) {
        const char *a=path, *b=modules[i].name;
        while (*a && *b) {
            if (*a=='/' && a[1]=='/') { ++a; continue; } /* "Media//Plugins" */
            if (tolower((unsigned char)*a)!=tolower((unsigned char)*b)) break;
            ++a; ++b;
        }
        if (!*a && !*b) return (int)i;
    }
    return -1;
}

typedef int (ABI *ModuleEntry)(uint64_t,const void *,void *);
static int32_t start(size_t index,uint64_t args,const void *argp,int depth) {
    ModuleState *s=&states[index];
    if (started(index) || s->starting) return 0; /* starting: a dependency cycle, already on the way */
    if (depth>MAX_MODULES) return KERR_EINVAL;
    s->starting=1;
    for (size_t d=0;d<module_count;++d) {
        if (d==index || !(modules[index].deps>>d & 1)) continue;
        int32_t r=start(d,0,NULL,depth+1);
        if (r<0) { s->starting=0; return r; }
    }
    int result=0;
    if (modules[index].init) {
        printf("Runtime: starting module %s (entry +0x%llx)\n",modules[index].name,
               (unsigned long long)(modules[index].init-modules[index].base));
        fflush(stdout);
        result=((ModuleEntry)modules[index].init)(args,argp,NULL);
        printf("Runtime: module %s started (entry returned %d)\n",modules[index].name,result);
    }
    s->starting=0;
    runtime_module_started(index,result);
    return 0;
}

/* TLG_PRELOAD_MODULES (KOB_PRELOAD_MODULES), diagnostics: on-demand modules start at boot, as if
 * the game had loaded them, to check them without reaching the point that loads them. "1": all;
 * else a list of file names ("cri_ware_unity.prx,SavedGames.prx"). They get no arguments: a Unity
 * plugin that reads the ones Mono passes (UnityNpToolkit2.prx does) faults when started this way. */
static int listed(const char *list,const char *path) {
    if (!strcmp(list,"1")) return 1;
    const char *base=strrchr(path,'/');
    base=base ? base+1 : path;
    size_t n=strlen(base);
    for (const char *p=list;(p=strstr(p,base));p+=n)
        if ((p==list || p[-1]==',' || p[-1]==';') && (!p[n] || p[n]==',' || p[n]==';')) return 1;
    return 0;
}
void runtime_modules_preload(const char *list) {
    pthread_mutex_lock(&start_lock);
    for (size_t i=1;i<module_count;++i)
        if (modules[i].lazy && !started(i) && listed(list,modules[i].name)) start(i,0,NULL,0);
    pthread_mutex_unlock(&start_lock);
}
static ABI int32_t load_start_module(const char *path,uint64_t args,const void *argp,uint32_t flags,
                                     const void *option,int32_t *result) {
    (void)flags; (void)option;
    if (!path) return KERR_EINVAL;
    int index=find_path(path);
    if (index<0) {
        static int logged;
        if (__atomic_fetch_add(&logged,1,__ATOMIC_RELAXED)<32)
            printf("Runtime: sceKernelLoadStartModule(%s): not a module of the game (ENOENT)\n",path);
        return KERR_ENOENT;
    }
    pthread_mutex_lock(&start_lock);
    int32_t r=start((size_t)index,args,argp,0);
    pthread_mutex_unlock(&start_lock);
    if (r<0) return r;
    if (result) *result=states[index].result;
    return index;
}
static ABI int32_t dlsym(int32_t handle,const char *symbol,void **address) {
    if (!symbol || !address) return KERR_EINVAL;
    if (handle<0 || (size_t)handle>=module_count || !started((size_t)handle)) return KERR_ESRCH;
    char nid[12];
    kob_nid(symbol,nid);
    for (size_t i=0;i<export_count;++i)
        if (exports[i].module==(uint32_t)handle && !strcmp(exports[i].nid,nid)) {
            *address=(void *)exports[i].address;
            if (runtime_verbose()>1) printf("Verbose: sceKernelDlsym(%s, %s) = %p\n",modules[handle].name,symbol,*address);
            return 0;
        }
    /* The player asks every plugin for the optional UnityPluginLoad and friends. */
    static int logged;
    if (__atomic_fetch_add(&logged,1,__ATOMIC_RELAXED)<48)
        printf("Runtime: sceKernelDlsym(%s, %s): not exported (ESRCH)\n",modules[handle].name,symbol);
    return KERR_ESRCH;
}
static ABI int32_t module_list(int32_t *handles,uint64_t capacity,uint64_t *count) {
    if (!handles || !count) return KERR_EFAULT;
    uint64_t n=0, total=0;
    for (size_t i=0;i<module_count;++i) {
        if (!started(i)) continue;
        ++total;
        if (n<capacity) handles[n++]=(int32_t)i;
    }
    *count=n;
    return total>capacity ? KERR_ENOMEM : 0;
}
/* The libc unwinder (C++ exceptions, _Unwind_Backtrace) finds a module's frame tables here. */
typedef struct {
    uint64_t st_size;
    char name[256];
    uint64_t eh_frame_hdr, eh_frame, eh_frame_size, seg0, seg0_size;
} UnwindInfo;
static ABI int32_t module_info_for_unwind(uintptr_t address,int32_t flags,UnwindInfo *info) {
    if (flags>=3) return KERR_EINVAL;
    if (!info) return KERR_EFAULT;
    if (info->st_size<sizeof(*info)) return KERR_EINVAL;
    int i=find_address(address);
    if (i<0) return KERR_ESRCH;
    const RuntimeModule *m=&modules[i];
    const char *base=strrchr(m->name,'/');
    memset(info->name,0,sizeof(info->name));
    snprintf(info->name,sizeof(info->name),"%s",base ? base+1 : m->name);
    info->eh_frame_hdr=m->eh_frame_hdr; info->eh_frame=m->eh_frame; info->eh_frame_size=m->eh_frame_size;
    info->seg0=m->seg0; info->seg0_size=m->seg0_size;
    return 0;
}

static const RuntimeExport table[]={
    {"sceKernelLoadStartModule",load_start_module}, {"sceKernelDlsym",dlsym},
    {"sceKernelGetModuleList",module_list}, {"sceKernelGetModuleInfoForUnwind",module_info_for_unwind},
};
uintptr_t runtime_kob_loader_resolve(const char *name) { return RUNTIME_LOOKUP(table,name); }
