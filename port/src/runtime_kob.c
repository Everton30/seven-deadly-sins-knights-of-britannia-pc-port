/* System functions The Seven Deadly Sins: Knights of Britannia (CUSA08054) needs and the core
 * does not answer, as an offline PC with one user, no PSN, no VR, camera, Move or network.
 *
 * Contracts follow the planning sheet ("Resto da fase 1", "CRIWARE", "Fase 2 – funções"):
 *   - sockets: socket() fails with ENETDOWN, so no descriptor ever exists; inet_pton/ntop are real;
 *   - devices the game does not use: "no device" (HMD not detected, camera not connected,
 *     Move without a controller, Remote Play disconnected, keyboard open without events);
 *   - NP: the user is signed out. Initialization, callbacks, delete and abort succeed; local
 *     contexts and requests get an id; anything that talks to a server returns
 *     SCE_NP_ERROR_SIGNED_OUT; dialogs (sign-in, invitations, Facebook...) close as canceled;
 *   - a few functions reused from the other ports of the core, with their origin noted.
 * The first call of each function is logged once ("Runtime: <name> (KoB)").
 * Kernel functions (event flags, Mono's libkernel) are in runtime_kob_kernel.c, the dynamic
 * module loader in runtime_kob_loader.c and exception handlers in runtime_kob_signal.c. */
#define _GNU_SOURCE
#include "runtime_kob.h"
#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <sys/socket.h>
#endif

#define LOG_ONCE(what) KOB_LOG_ONCE(what)
/* A function that ignores its arguments and answers a constant; the first call logs `note`
 * (nothing for an empty note: answers that need no explanation). */
#define CONST_FN(fn, value, note) \
    static ABI int32_t fn(void) { if (note[0]) LOG_ONCE(note); return (int32_t)(value); }

#define NP_SIGNED_OUT ((int32_t)0x80550006)
#define NP_TROPHY_ICON_NOT_FOUND ((int32_t)0x80551614)
#define CAMERA_NOT_OPEN ((int32_t)0x802E0004)
#define CAMERA_NOT_CONNECTED ((int32_t)0x802E0010)
#define HMD_PARAMETER_NULL ((int32_t)0x81110001)
#define HMD_NOT_INITIALIZED ((int32_t)0x81110002)
#define HMD_HANDLE_INVALID ((int32_t)0x81110003)
#define HMD_DEVICE_DISCONNECTED ((int32_t)0x81110004)
#define MOVE_NO_CONTROLLER 1 /* positive on the console too */
#define VR_TRACKER_NOT_INIT ((int32_t)0x81260801)
#define VR_TRACKER_CAMERA_NOT_CONNECTED ((int32_t)0x81260814)
#define APP_CONTENT_PARAMETER ((int32_t)0x80D90002)
#define APP_CONTENT_NOT_FOUND ((int32_t)0x80D90005)
#define HTTP_NETWORK ((int32_t)0x80431063)
#define HTTP_OUT_OF_MEMORY ((int32_t)0x80431022)
#define HTTP_INVALID_URL ((int32_t)0x80433060)
#define HTTP_INVALID_VALUE ((int32_t)0x804311FE)
#define NET_EBADF ((int32_t)0x80410109)
#define NET_EINVAL ((int32_t)0x80410116)
#define DISC_MAP_NO_BITMAP ((int32_t)0x81100004)
#define USER_INVALID_ARGUMENT ((int32_t)0x80960005)
#define USER_NOT_LOGGED_IN ((int32_t)0x80960009)
#define DIALOG_NOT_INITIALIZED ((int32_t)0x80B80003)
#define DIALOG_NOT_FINISHED ((int32_t)0x80B80005)
#define DIALOG_ARG_NULL ((int32_t)0x80B8000D)
enum { DIALOG_NONE=0, DIALOG_INITIALIZED=1, DIALOG_RUNNING=2, DIALOG_FINISHED=3 };
enum { RESULT_OK=0, RESULT_USER_CANCELED=1 };
#define LOCAL_USER 1 /* the core's one logged-in user (runtime_services.c) */

static int32_t new_id(void) {
    static int32_t next=0x4000;
    return __atomic_fetch_add(&next,1,__ATOMIC_RELAXED);
}

/* ---- Sockets (libkernel/libScePosix): offline -------------------------------------------- */
/* socket() never creates a descriptor, so the other calls cannot get a valid one: ENETDOWN, as
 * gr2_pc's socket_down. 64-bit returns: send/recv return ssize_t. FreeBSD errno values. */
#define GUEST_EINVAL 22
#define GUEST_ENOSPC 28
#define GUEST_EAFNOSUPPORT 47
#define GUEST_ENETDOWN 50
#define SOCKET_DOWN(fn) static ABI int64_t posix_##fn(void) { \
    LOG_ONCE(#fn " (offline: ENETDOWN)"); *runtime_errno()=GUEST_ENETDOWN; return -1; }
SOCKET_DOWN(socket) SOCKET_DOWN(bind) SOCKET_DOWN(listen) SOCKET_DOWN(accept) SOCKET_DOWN(connect)
SOCKET_DOWN(send) SOCKET_DOWN(sendto) SOCKET_DOWN(sendmsg) SOCKET_DOWN(recv) SOCKET_DOWN(recvfrom)
SOCKET_DOWN(recvmsg) SOCKET_DOWN(shutdown) SOCKET_DOWN(setsockopt) SOCKET_DOWN(getsockopt)
SOCKET_DOWN(getsockname) SOCKET_DOWN(getpeername)
typedef struct { int64_t sec, usec; } GuestTimeval; /* FreeBSD amd64 struct timeval */
static int fdset_empty(const unsigned char *set, int nfds) {
    if (!set) return 1;
    for (int i=0;i<nfds && i<1024;++i) if (set[i>>3] & (1u<<(i&7))) return 0;
    return 1;
}
/* select with no descriptors is a sleep (a common way to wait); with any, the network is down. */
static ABI int32_t posix_select(int nfds,const unsigned char *r,const unsigned char *w,const unsigned char *e,
                                const GuestTimeval *timeout) {
    if (nfds<0 || nfds>1024) { *runtime_errno()=GUEST_EINVAL; return -1; }
    if (fdset_empty(r,nfds) && fdset_empty(w,nfds) && fdset_empty(e,nfds)) {
        if (!timeout) { LOG_ONCE("select without descriptors or timeout"); *runtime_errno()=GUEST_EINVAL; return -1; }
        if (timeout->sec<0 || timeout->usec<0 || timeout->usec>=1000000) { *runtime_errno()=GUEST_EINVAL; return -1; }
        kob_sleep_ns((uint64_t)timeout->sec*1000000000u+(uint64_t)timeout->usec*1000u);
        return 0;
    }
    LOG_ONCE("select (offline: ENETDOWN)");
    *runtime_errno()=GUEST_ENETDOWN;
    return -1;
}
/* FreeBSD address families: AF_INET 2, AF_INET6 28. */
static int host_family(int af) { return af==2 ? AF_INET : af==28 ? AF_INET6 : -1; }
static ABI int32_t posix_inet_pton(int af,const char *src,void *dst) {
    int host=host_family(af);
    if (host<0) { *runtime_errno()=GUEST_EAFNOSUPPORT; return -1; }
    if (!src || !dst) { *runtime_errno()=GUEST_EINVAL; return -1; }
    return inet_pton(host,src,dst)==1 ? 1 : 0;
}
static ABI const char *posix_inet_ntop(int af,const void *src,char *dst,uint32_t size) {
    int host=host_family(af);
    if (host<0) { *runtime_errno()=GUEST_EAFNOSUPPORT; return NULL; }
    if (!src || !dst) { *runtime_errno()=GUEST_EINVAL; return NULL; }
    const char *r=inet_ntop(host,src,dst,size);
    if (!r) *runtime_errno()=GUEST_ENOSPC;
    return r;
}
/* sceNetGetSockInfo: no socket exists. */
static ABI int32_t net_get_sock_info(int32_t s,void *info,int32_t n,int32_t flags) {
    (void)flags;
    if (!info) return s<0 ? 0 : NET_EINVAL;
    if (n<=0) return NET_EINVAL;
    return s>=0 ? NET_EBADF : 0;
}
/* sce{Net,Http,Ssl}GetMemoryPoolStats: pool size, max in use, current in use (all zero). */
static ABI int32_t pool_stats(int32_t ctx,uint64_t *stats) {
    (void)ctx;
    if (stats) memset(stats,0,24);
    return 0;
}

/* ---- Devices the game does not use --------------------------------------------------------- */
/* Camera: none attached. */
static ABI int32_t camera_is_attached(int32_t index) { (void)index; LOG_ONCE("sceCameraIsAttached: no camera"); return 0; }
CONST_FN(camera_open, CAMERA_NOT_CONNECTED, "camera: none attached (sceCameraOpen: NOT_CONNECTED)")
CONST_FN(camera_not_open, CAMERA_NOT_OPEN, "camera: none open (NOT_OPEN)")

/* HMD (PS VR): initializes, but no headset is detected. VR is off in this build. */
static int hmd_initialized;
static ABI int32_t hmd_initialize(const void *param) {
    (void)param; LOG_ONCE("sceHmdInitialize315 (no headset)");
    hmd_initialized=1; return 0;
}
static ABI int32_t hmd_terminate(void) { hmd_initialized=0; return 0; }
/* OrbisHmdDeviceInformation (32 bytes): status, user id, reserved, device info, hmu mount. */
static int32_t hmd_not_detected(uint32_t *info) {
    if (!info) return HMD_PARAMETER_NULL;
    if (!hmd_initialized) return HMD_NOT_INITIALIZED;
    memset(info,0,32);
    info[0]=2;          /* ORBIS_HMD_DEVICE_STATUS_NOT_DETECTED */
    info[1]=LOCAL_USER;
    return 0;
}
static ABI int32_t hmd_get_device_info(uint32_t *info) { return hmd_not_detected(info); }
static ABI int32_t hmd_get_device_info_by_handle(int32_t handle,uint32_t *info) { (void)handle; return hmd_not_detected(info); }
CONST_FN(hmd_open, HMD_DEVICE_DISCONNECTED, "PS VR: no headset (sceHmdOpen: DEVICE_DISCONNECTED)")
CONST_FN(hmd_handle_invalid, HMD_HANDLE_INVALID, "PS VR: no headset handle (HANDLE_INVALID)")
CONST_FN(hmd_close, 0, "")
CONST_FN(hmd_reprojection, 0, "PS VR: reprojection calls accepted, nothing to show")
static ABI uint32_t hmd_garlic_align(void) { return 0x100; }
static ABI uint32_t hmd_garlic_size(void) { return 0x100000; }
static ABI uint32_t hmd_onion_align(void) { return 0x100; }
static ABI uint32_t hmd_onion_size(void) { return 0x810; }

/* VR tracker: initializes; nothing can be registered without the camera. */
CONST_FN(vr_tracker_ok, 0, "PS VR tracker: accepted, no device")
CONST_FN(vr_tracker_not_init, VR_TRACKER_NOT_INIT, "PS VR tracker: no device (NOT_INIT)")
CONST_FN(vr_tracker_register, VR_TRACKER_CAMERA_NOT_CONNECTED, "PS VR tracker: no camera (CAMERA_NOT_CONNECTED)")

/* Social screen (a VR feature): accepted, nothing to show. */
CONST_FN(social_screen, 0, "social screen (PS VR): accepted, nothing to show")

/* Move: the library and a handle exist; no controller is ever connected (as shadPS4). */
static ABI int32_t move_init(void) { LOG_ONCE("sceMoveInit (no Move controller)"); return 0; }
static ABI int32_t move_open(int32_t user,int32_t type,int32_t index) {
    (void)user; (void)type; (void)index;
    static int32_t next=0x100;
    return __atomic_fetch_add(&next,1,__ATOMIC_RELAXED);
}
CONST_FN(move_no_controller, MOVE_NO_CONTROLLER, "Move: no controller connected")
CONST_FN(move_term, 0, "")

/* Remote Play: never connected. */
CONST_FN(remoteplay_ok, 0, "")
static ABI int32_t remoteplay_status(int32_t user,int32_t *status) {
    (void)user;
    if (status) *status=0; /* ORBIS_REMOTEPLAY_CONNECTION_STATUS_DISCONNECT */
    return 0;
}

/* Keyboard (IME): opens; no key events arrive. The game's Input.GetKey reads stay empty. */
static ABI int32_t ime_keyboard_open(int32_t user,const void *param) {
    (void)user; (void)param; LOG_ONCE("sceImeKeyboardOpen (no keyboard events)"); return 0;
}
static ABI int32_t ime_update(void *handler) { (void)handler; return 0; }
static ABI int32_t ime_keyboard_close(int32_t user) { (void)user; return 0; }

/* ---- Dialogs that close as canceled ------------------------------------------------------- */
/* Nothing is drawn: Open finishes at once and GetResult reports USER_CANCELED, so the game does not
 * believe the user signed in, sent an invitation or set up a headset. Result structs start with
 * the int32 result. */
typedef struct { const char *name; int status; } Dialog;
static int32_t dialog_init(Dialog *d) { d->status=DIALOG_INITIALIZED; return 0; }
static int32_t dialog_open(Dialog *d) {
    if (d->status==DIALOG_NONE) return DIALOG_NOT_INITIALIZED;
    printf("Runtime: %s opened; closed as canceled (offline, no UI)\n",d->name);
    d->status=DIALOG_FINISHED; return 0;
}
static int32_t dialog_result(Dialog *d,void *out) {
    if (d->status!=DIALOG_FINISHED) return DIALOG_NOT_FINISHED;
    if (!out) return DIALOG_ARG_NULL;
    int32_t canceled=RESULT_USER_CANCELED; memcpy(out,&canceled,4);
    return 0;
}
/* Not every dialog library exports all six (a WebBrowserDialog has no GetResult in this game). */
#define DIALOG_FN static ABI __attribute__((unused)) int32_t
#define DIALOG(tag,label) static Dialog tag={label,DIALOG_NONE}; \
    DIALOG_FN tag##_init(void) { return dialog_init(&tag); } \
    DIALOG_FN tag##_open(const void *p) { (void)p; return dialog_open(&tag); } \
    DIALOG_FN tag##_status(void) { return tag.status; } \
    DIALOG_FN tag##_result(void *out) { return dialog_result(&tag,out); } \
    DIALOG_FN tag##_close(void) { if (tag.status==DIALOG_RUNNING) tag.status=DIALOG_FINISHED; return 0; } \
    DIALOG_FN tag##_term(void) { tag.status=DIALOG_NONE; return 0; }
DIALOG(signin_dialog,"SigninDialog")
DIALOG(invitation_dialog,"InvitationDialog")
DIALOG(custom_data_dialog,"GameCustomDataDialog")
DIALOG(facebook_dialog,"NpSnsFacebookDialog")
DIALOG(hmd_setup_dialog,"HmdSetupDialog")
DIALOG(web_browser_dialog,"WebBrowserDialog")

/* Error dialog (from gr2_pc's runtime_gr2.c): logs the code and finishes. */
typedef struct { uint64_t size; int32_t error_code; int32_t user_id; } ErrorDialogParam;
static int error_dialog_status;
static ABI int32_t error_dialog_init(void) { error_dialog_status=DIALOG_INITIALIZED; return 0; }
static ABI int32_t error_dialog_open(const ErrorDialogParam *param) {
    printf("Runtime: sceErrorDialogOpen(error %#x)\n",param ? (unsigned)param->error_code : 0u);
    error_dialog_status=DIALOG_FINISHED; return 0;
}
static ABI int32_t error_dialog_update(void) { return error_dialog_status; }
static ABI int32_t error_dialog_term(void) { error_dialog_status=DIALOG_NONE; return 0; }

/* ---- App content ------------------------------------------------------------------------ */
/* The dump has no add-on content and the core lists none, so a mount cannot be asked for one. */
static ABI int32_t addcont_mount(const void *label,char *mount_point) {
    (void)label; (void)mount_point; LOG_ONCE("sceAppContentAddcontMount (no add-on content)");
    return APP_CONTENT_NOT_FOUND;
}
static ABI int32_t addcont_unmount(const char *mount_point) { (void)mount_point; return 0; }
static ABI int32_t available_space_kb(const void *mount_point,uint64_t *kb) {
    (void)mount_point;
    if (!kb) return APP_CONTENT_PARAMETER;
    *kb=1048576; /* 1 GiB, as shadPS4 */
    return 0;
}
/* Temporary data (from gr2_pc): /temp0, which runtime_file maps into the user directory. */
static ABI int32_t temp_data_mount2(uint32_t option,char *mount_point) {
    (void)option;
    if (!mount_point) return APP_CONTENT_PARAMETER;
    memset(mount_point,0,16);
    strcpy(mount_point,"/temp0");
    return 0;
}
static ABI int32_t temp_data_unmount(const char *mount_point) { (void)mount_point; return 0; }

/* ---- HTTP (offline: objects exist, nothing is sent) --------------------------------------- */
static ABI int32_t http_new(void) { LOG_ONCE("sceHttpCreate* (offline)"); return new_id(); }
CONST_FN(http_ok, 0, "")
CONST_FN(http_network, HTTP_NETWORK, "HTTP: offline (SCE_HTTP_ERROR_NETWORK)")
/* sceHttpUriEscape (as gr2_pc's): percent-encodes what is not unreserved. */
static ABI int32_t http_uri_escape(char *out,uint64_t *require,uint64_t prepare,const char *in) {
    if (!in) return HTTP_INVALID_VALUE;
    uint64_t need=1;
    for (const unsigned char *p=(const unsigned char *)in;*p;++p)
        need+=(isalnum(*p) || strchr("-._~",*p)) ? 1 : 3;
    if (require) *require=need;
    if (!out) return 0;
    if (prepare<need) return HTTP_OUT_OF_MEMORY;
    static const char hex[]="0123456789ABCDEF";
    char *o=out;
    for (const unsigned char *p=(const unsigned char *)in;*p;++p) {
        if (isalnum(*p) || strchr("-._~",*p)) *o++=(char)*p;
        else { *o++='%'; *o++=hex[*p>>4]; *o++=hex[*p&15]; }
    }
    *o=0;
    return 0;
}
/* sceHttpUriParse: OrbisHttpUriElement (opaque, scheme, username, password, hostname, path, query,
 * fragment, port) with the strings copied into the caller's pool. Without a pool only the
 * required size is returned. */
typedef struct {
    uint8_t opaque, pad[7];
    char *scheme, *username, *password, *hostname, *path, *query, *fragment;
    uint16_t port; uint8_t reserved[10];
} UriElement;
_Static_assert(sizeof(UriElement)==80,"OrbisHttpUriElement layout");
typedef struct { const char *at; size_t len; } Span;
static ABI int32_t http_uri_parse(UriElement *out,const char *uri,void *pool,uint64_t *require,uint64_t prepare) {
    if (!uri) return HTTP_INVALID_VALUE;
    Span part[7]={{0}}; /* scheme, user, password, host, path, query, fragment */
    int opaque=0; long port=0;
    const char *p=uri, *colon=strchr(p,':');
    if (!colon || colon==p) return HTTP_INVALID_URL;
    for (const char *c=p;c<colon;++c) if (!isalnum((unsigned char)*c) && !strchr("+-.",*c)) return HTTP_INVALID_URL;
    part[0]=(Span){p,(size_t)(colon-p)};
    p=colon+1;
    if (p[0]=='/' && p[1]=='/') {
        p+=2;
        const char *end=p+strcspn(p,"/?#");
        const char *at=memchr(p,'@',(size_t)(end-p));
        if (at) {
            const char *sep=memchr(p,':',(size_t)(at-p));
            part[1]=(Span){p,(size_t)((sep ? sep : at)-p)};
            if (sep) part[2]=(Span){sep+1,(size_t)(at-sep-1)};
            p=at+1;
        }
        const char *host_end=end;
        if (*p=='[') { const char *close=memchr(p,']',(size_t)(end-p)); if (!close) return HTTP_INVALID_URL; host_end=close+1; }
        const char *pc=memchr(host_end==end ? p : host_end,':',(size_t)(end-(host_end==end ? p : host_end)));
        if (pc) {
            char *stop=NULL; port=strtol(pc+1,&stop,10);
            if (stop!=end || port<0 || port>65535) return HTTP_INVALID_URL;
            host_end=pc;
        }
        part[3]=(Span){p,(size_t)(host_end-p)};
        p=end;
    } else opaque=1;
    const char *q=p+strcspn(p,"?#");
    part[4]=(Span){p,(size_t)(q-p)};
    if (*q=='?') { const char *f=q+1+strcspn(q+1,"#"); part[5]=(Span){q+1,(size_t)(f-q-1)}; q=f; }
    if (*q=='#') part[6]=(Span){q+1,strlen(q+1)};
    uint64_t need=0;
    for (int i=0;i<7;++i) need+=part[i].len+1;
    if (require) *require=need;
    if (!out || !pool) return 0;
    if (prepare<need) return HTTP_OUT_OF_MEMORY;
    memset(out,0,sizeof(*out));
    char *o=pool, **fields[7]={&out->scheme,&out->username,&out->password,&out->hostname,&out->path,&out->query,&out->fragment};
    for (int i=0;i<7;++i) { *fields[i]=o; memcpy(o,part[i].at ? part[i].at : "",part[i].len); o[part[i].len]=0; o+=part[i].len+1; }
    out->opaque=(uint8_t)opaque;
    out->port=(uint16_t)port;
    return 0;
}

/* ---- Rtc ------------------------------------------------------------------------------- */
/* sceRtcParseDateTime: RFC 3339 text ("2018-03-01T12:34:56.5+09:00", "Z" or no zone = UTC) to a
 * tick (microseconds since 0001-01-01). */
#define TICKS_UNIX_EPOCH UINT64_C(62135596800000000)
static int64_t days_from_civil(int64_t y,unsigned m,unsigned d) {
    y-=m<=2;
    const int64_t era=(y>=0 ? y : y-399)/400;
    const unsigned yoe=(unsigned)(y-era*400);
    const unsigned doy=(153*(m+(m>2 ? -3 : 9))+2)/5+d-1;
    const unsigned doe=yoe*365+yoe/4-yoe/100+doy;
    return era*146097+(int64_t)doe-719468;
}
static ABI int32_t rtc_parse_date_time(uint64_t *tick,const char *text) {
    if (!tick || !text) return (int32_t)0x80B50002; /* SCE_RTC_ERROR_INVALID_POINTER */
    int y,mo,d,h=0,mi=0,s=0,n=0;
    if (sscanf(text,"%4d-%2d-%2d%n",&y,&mo,&d,&n)!=3) return (int32_t)0x80B50008; /* INVALID_VALUE */
    const char *p=text+n;
    int64_t micro=0, offset=0;
    if (*p=='T' || *p=='t' || *p==' ') {
        int m2=0;
        if (sscanf(p+1,"%2d:%2d:%2d%n",&h,&mi,&s,&m2)!=3) return (int32_t)0x80B50008;
        p+=1+m2;
        if (*p=='.') { int64_t scale=100000; for (++p;isdigit((unsigned char)*p);++p) { micro+=(*p-'0')*scale; scale/=10; } }
        if (*p=='+' || *p=='-') {
            int oh=0,om=0; if (sscanf(p+1,"%2d:%2d",&oh,&om)<1) return (int32_t)0x80B50008;
            offset=(int64_t)(*p=='+' ? 1 : -1)*(oh*3600+om*60);
        }
    }
    if (mo<1 || mo>12 || d<1 || d>31 || h>23 || mi>59 || s>60) return (int32_t)0x80B50008;
    int64_t seconds=days_from_civil(y,(unsigned)mo,(unsigned)d)*86400+h*3600+mi*60+s-offset;
    *tick=TICKS_UNIX_EPOCH+(uint64_t)(seconds*1000000+micro);
    return 0;
}

/* ---- NP: signed out ------------------------------------------------------------------- */
CONST_FN(np_signed_out, NP_SIGNED_OUT, "NP: signed out (SCE_NP_ERROR_SIGNED_OUT)")
CONST_FN(np_ok, 0, "")
static ABI int32_t np_new_id(void) { return new_id(); }
static ABI int32_t np_memory_stats(int32_t ctx,uint64_t *stats) { (void)ctx; if (stats) memset(stats,0,24); return 0; }
/* *ForNpToolkit / *ForToolkit callback registrations: accepted, never fired (signed out, cable
 * unplugged, one user who never logs out). */
static ABI int32_t np_register_callback(void *callback,void *argument,int32_t *id) {
    (void)callback; (void)argument;
    int32_t value=new_id();
    if (id) *id=value;
    return value;
}
/* The PS Store icon: there is none. */
CONST_FN(np_store_icon, 0, "")

/* ---- Trophies: icons are not served (texts are encrypted in trophy00.trp) ------------------ */
CONST_FN(trophy_icon, NP_TROPHY_ICON_NOT_FOUND, "trophies: icons are not served (ICON_FILE_NOT_FOUND)")
CONST_FN(trophy_ok, 0, "")
/* sceNpTrophyGetGroupInfo(ctx, handle, group, details, data): both start with their own size. */
static ABI int32_t trophy_group_info(int32_t ctx,int32_t handle,int32_t group,uint64_t *details,uint64_t *data) {
    (void)ctx; (void)handle; (void)group;
    if (details && *details>8 && *details<0x10000) memset(details+1,0,(size_t)(*details-8));
    if (data && *data>8 && *data<0x10000) memset(data+1,0,(size_t)(*data-8));
    return 0;
}

/* ---- System and user service ------------------------------------------------------------ */
CONST_FN(eye_distance_setting, 0, "PS VR eye distance setting: accepted")
/* sceSystemServiceLoadExec (from tlg_pc): restart the process. */
static ABI int32_t load_exec(const char *path,char *const *argv) {
    printf("Runtime: sceSystemServiceLoadExec(%s%s) -> restart\n",path ? path : "(null)",argv && argv[0] ? " ..." : "");
    fflush(NULL);
    runtime_restart();
    return 0;
}
/* sceSystemServiceReportAbnormalTermination: Mono and the player call it before aborting. */
static ABI int32_t report_abnormal_termination(const void *info) {
    printf("Runtime: sceSystemServiceReportAbnormalTermination(%p): the game is about to abort\n",info);
    fflush(NULL);
    return 0;
}
static ABI int32_t user_color(int32_t user,int32_t *color) {
    if (!color) return USER_INVALID_ARGUMENT;
    if (user!=LOCAL_USER) return USER_NOT_LOGGED_IN;
    *color=0; /* blue */
    return 0;
}

/* ---- Small ones ------------------------------------------------------------------------- */
/* sceAjmStrError: CRIWARE prints it next to Ajm errors. */
static ABI const char *ajm_str_error(int32_t code) { (void)code; return "SCE_AJM_ERROR"; }
/* sceAudioOutSetMixLevelPadSpk (from tlg_pc): no speaker in the PC's controller. */
static ABI int32_t pad_speaker_mix(int32_t handle,int32_t level) { (void)handle; (void)level; return 0; }
/* sceLibcHeapGetTraceInfo (from tlg_pc): no heap tracing. */
typedef struct { uint64_t size; uint32_t flag, get_segment_info; uint64_t *mspace_id_mask, *mstate_table; } HeapTraceInfo;
static ABI int32_t libc_heap_trace_info(HeapTraceInfo *info) {
    static uint64_t mask, table[64];
    if (!info) return -1;
    info->get_segment_info=0; info->mspace_id_mask=&mask; info->mstate_table=table;
    return 0;
}
/* fJgP+wqifno (libSceDiscMap, called by libSceFios2): the game is fully installed, no disc
 * bitmap exists, as the core's sceDiscMap_8A828CAEE7EDD5E9. */
static ABI int32_t disc_map_7c98(const char *path,int64_t offset,int64_t size,int32_t *flags,int32_t *r1,int32_t *r2) {
    (void)path; (void)offset; (void)size; (void)flags; (void)r1; (void)r2;
    return DISC_MAP_NO_BITMAP;
}
/* sceSysmoduleLoadModuleInternalWithArg (libSceFios2 loads libSceDiscMap with it): the host
 * implementation is always there, as the core's module_load. */
static ABI int32_t sysmodule_load_internal_with_arg(uint32_t id,uint64_t argc,const void *argv,uint64_t unknown,int32_t *result) {
    (void)argc; (void)argv; (void)unknown;
    printf("Runtime: system module 0x%x loaded (internal, host implementation)\n",id);
    if (result) *result=0;
    return 0;
}
CONST_FN(net_ctl_init, 0, "")
CONST_FN(screenshot_ok, 0, "ScreenShot: no system capture on PC (accepted)")
CONST_FN(share_play_ok, 0, "Share Play: not on PC (accepted)")

static const RuntimeExport exports[]={
    /* Sockets */
    {"socket",posix_socket}, {"bind",posix_bind}, {"listen",posix_listen}, {"accept",posix_accept},
    {"connect",posix_connect}, {"send",posix_send}, {"sendto",posix_sendto}, {"sendmsg",posix_sendmsg},
    {"recv",posix_recv}, {"recvfrom",posix_recvfrom}, {"recvmsg",posix_recvmsg}, {"shutdown",posix_shutdown},
    {"setsockopt",posix_setsockopt}, {"getsockopt",posix_getsockopt}, {"getsockname",posix_getsockname},
    {"getpeername",posix_getpeername}, {"select",posix_select},
    {"inet_pton",posix_inet_pton}, {"inet_ntop",posix_inet_ntop},
    {"sceNetGetSockInfo",net_get_sock_info}, {"sceNetGetMemoryPoolStats",pool_stats},
    {"sceHttpGetMemoryPoolStats",pool_stats}, {"sceSslGetMemoryPoolStats",pool_stats},
    {"sceNetCtlInit",net_ctl_init},
    /* Camera */
    {"sceCameraIsAttached",camera_is_attached}, {"sceCameraOpen",camera_open},
    {"sceCameraClose",camera_not_open}, {"sceCameraGetFrameData",camera_not_open},
    {"sceCameraIsValidFrameData",camera_not_open}, {"sceCameraSetConfig",camera_not_open},
    {"sceCameraSetVideoSync",camera_not_open}, {"sceCameraStart",camera_not_open},
    /* HMD */
    {"sceHmdInitialize315",hmd_initialize}, {"sceHmdTerminate",hmd_terminate},
    {"sceHmdGetDeviceInformation",hmd_get_device_info},
    {"sceHmdGetDeviceInformationByHandle",hmd_get_device_info_by_handle},
    {"sceHmdOpen",hmd_open}, {"sceHmdClose",hmd_close}, {"sceHmdGetFieldOfView",hmd_handle_invalid},
    {"sceHmdReprojectionInitialize",hmd_reprojection}, {"sceHmdReprojectionFinalize",hmd_reprojection},
    {"sceHmdReprojectionSetDisplayBuffers",hmd_reprojection}, {"sceHmdReprojectionUnsetDisplayBuffers",hmd_reprojection},
    {"sceHmdReprojectionSetOutputMinColor",hmd_reprojection}, {"sceHmdReprojectionSetUserEventStart",hmd_reprojection},
    {"sceHmdReprojectionSetUserEventEnd",hmd_reprojection}, {"sceHmdReprojectionClearUserEventStart",hmd_reprojection},
    {"sceHmdReprojectionStartMultilayer",hmd_reprojection}, {"sceHmdReprojectionStop",hmd_reprojection},
    {"sceHmdReprojectionQueryGarlicBuffAlign",hmd_garlic_align}, {"sceHmdReprojectionQueryGarlicBuffSize",hmd_garlic_size},
    {"sceHmdReprojectionQueryOnionBuffAlign",hmd_onion_align}, {"sceHmdReprojectionQueryOnionBuffSize",hmd_onion_size},
    {"sceHmdSetupDialogInitialize",hmd_setup_dialog_init}, {"sceHmdSetupDialogOpen",hmd_setup_dialog_open},
    {"sceHmdSetupDialogUpdateStatus",hmd_setup_dialog_status}, {"sceHmdSetupDialogGetResult",hmd_setup_dialog_result},
    {"sceHmdSetupDialogClose",hmd_setup_dialog_close}, {"sceHmdSetupDialogTerminate",hmd_setup_dialog_term},
    /* VR tracker, social screen */
    {"sceVrTrackerInit",vr_tracker_ok}, {"sceVrTrackerTerm",vr_tracker_ok}, {"sceVrTrackerQueryMemory",vr_tracker_ok},
    {"sceVrTrackerResetOrientationRelative",vr_tracker_ok}, {"sceVrTrackerUpdateMotionSensorData",vr_tracker_ok},
    {"sceVrTrackerRegisterDevice",vr_tracker_register}, {"sceVrTrackerUnregisterDevice",vr_tracker_not_init},
    {"sceVrTrackerGetPlayAreaWarningInfo",vr_tracker_not_init}, {"sceVrTrackerGetResult",vr_tracker_not_init},
    {"sceVrTrackerGetTime",vr_tracker_not_init}, {"sceVrTrackerGpuSubmit",vr_tracker_not_init},
    {"sceVrTrackerGpuWaitAndCpuProcess",vr_tracker_not_init}, {"sceVrTrackerRecalibrate",vr_tracker_not_init},
    {"sceSocialScreenInitialize",social_screen}, {"sceSocialScreenTerminate",social_screen},
    {"sceSocialScreenSetMode",social_screen}, {"sceSocialScreenOpenSeparateMode",social_screen},
    {"sceSocialScreenCloseSeparateMode",social_screen},
    /* Move, Remote Play, IME, web browser */
    {"sceMoveInit",move_init}, {"sceMoveTerm",move_term}, {"sceMoveOpen",move_open},
    {"sceMoveGetDeviceInfo",move_no_controller}, {"sceMoveReadStateRecent",move_no_controller},
    {"sceMoveSetLightSphere",move_no_controller}, {"sceMoveSetVibration",move_no_controller},
    {"sceRemoteplayInitialize",remoteplay_ok}, {"sceRemoteplayApprove",remoteplay_ok},
    {"sceRemoteplayProhibit",remoteplay_ok}, {"sceRemoteplayProhibitStreaming",remoteplay_ok},
    {"sceRemoteplayGetConnectionStatus",remoteplay_status},
    {"sceImeKeyboardOpen",ime_keyboard_open}, {"sceImeUpdate",ime_update}, {"sceImeKeyboardClose",ime_keyboard_close},
    {"sceWebBrowserDialogInitialize",web_browser_dialog_init}, {"sceWebBrowserDialogOpen",web_browser_dialog_open},
    {"sceWebBrowserDialogUpdateStatus",web_browser_dialog_status}, {"sceWebBrowserDialogTerminate",web_browser_dialog_term},
    /* App content */
    {"sceAppContentAddcontMount",addcont_mount}, {"sceAppContentAddcontUnmount",addcont_unmount},
    {"sceAppContentDownloadDataGetAvailableSpaceKb",available_space_kb},
    {"sceAppContentTemporaryDataGetAvailableSpaceKb",available_space_kb},
    {"sceAppContentTemporaryDataMount2",temp_data_mount2}, {"sceAppContentTemporaryDataUnmount",temp_data_unmount},
    /* HTTP */
    {"sceHttpCreateConnection",http_new}, {"sceHttpCreateRequest",http_new}, {"sceHttpAbortRequest",http_ok},
    {"sceHttpGetAllResponseHeaders",http_network}, {"sceHttpSetAuthEnabled",http_ok},
    {"sceHttpSetAuthInfoCallback",http_ok}, {"sceHttpsLoadCert",http_ok}, {"sceHttpsSetSslCallback",http_ok},
    {"sceHttpUriEscape",http_uri_escape}, {"sceHttpUriParse",http_uri_parse},
    /* Rtc */
    {"sceRtcParseDateTime",rtc_parse_date_time},
    /* NP manager */
    {"sceNpCheckNpAvailabilityA",np_signed_out}, {"sceNpGetAccountIdA",np_signed_out},
    {"sceNpGetParentalControlInfoA",np_signed_out}, {"sceNpGetUserIdByAccountId",np_signed_out},
    {"sceNpCreateRequest",np_new_id},
    {"sceNpInGameMessageInitialize",np_new_id}, {"sceNpInGameMessageTerminate",np_ok},
    {"sceNpInGameMessageCreateHandle",np_new_id}, {"sceNpInGameMessageDeleteHandle",np_ok},
    {"sceNpInGameMessagePrepareA",np_signed_out}, {"sceNpInGameMessageSendDataA",np_signed_out},
    {"sceNpInGameMessageGetMemoryPoolStatistics",np_memory_stats},
    {"sceNpRegisterStateCallbackForToolkit",np_register_callback}, {"sceNpUnregisterStateCallbackForToolkit",np_ok},
    {"sceNpCheckCallbackForLib",np_ok},
    {"sceUserServiceRegisterEventCallback",np_ok}, {"sceUserServiceUnregisterEventCallback",np_ok},
    {"sceNetCtlRegisterCallbackForNpToolkit",np_register_callback},
    {"sceNetCtlUnregisterCallbackForNpToolkit",np_ok}, {"sceNetCtlCheckCallbackForNpToolkit",np_ok},
    /* NP auth, commerce, profile */
    {"sceNpAuthCreateRequest",np_new_id}, {"sceNpAuthAbortRequest",np_ok},
    {"sceNpAuthGetAuthorizationCodeA",np_signed_out}, {"sceNpAuthGetIdTokenA",np_signed_out},
    {"sceNpCommerceShowPsStoreIcon",np_store_icon}, {"sceNpCommerceHidePsStoreIcon",np_store_icon},
    /* NP matching 2 */
    {"sceNpMatching2CreateContextA",np_signed_out}, {"sceNpMatching2CreateJoinRoomA",np_signed_out},
    {"sceNpMatching2JoinRoomA",np_signed_out}, {"sceNpMatching2GetRoomDataExternalList",np_signed_out},
    {"sceNpMatching2GetRoomDataInternal",np_signed_out}, {"sceNpMatching2GetRoomMemberDataInternal",np_signed_out},
    {"sceNpMatching2GetRoomMemberIdListLocal",np_signed_out}, {"sceNpMatching2GetSignalingOptParamLocal",np_signed_out},
    {"sceNpMatching2GetUserInfoListA",np_signed_out}, {"sceNpMatching2SendRoomChatMessage",np_signed_out},
    {"sceNpMatching2SendRoomMessage",np_signed_out}, {"sceNpMatching2SetUserInfo",np_signed_out},
    {"sceNpMatching2SignalingGetConnectionInfoA",np_signed_out},
    {"sceNpMatching2RegisterRoomMessageCallback",np_ok}, {"sceNpMatching2SetSignalingOptParam",np_ok},
    {"sceNpMatching2GetMemoryInfo",np_memory_stats}, {"sceNpMatching2GetSslMemoryInfo",np_memory_stats},
    /* NP score (ranking) */
    {"sceNpScoreCreateNpTitleCtxA",np_new_id},
    {"sceNpScoreGetFriendsRankingA",np_signed_out}, {"sceNpScoreGetFriendsRankingForCrossSave",np_signed_out},
    {"sceNpScoreGetGameDataByAccountId",np_signed_out}, {"sceNpScoreGetRankingByAccountId",np_signed_out},
    {"sceNpScoreGetRankingByAccountIdForCrossSave",np_signed_out},
    {"sceNpScoreGetRankingByAccountIdPcId",np_signed_out},
    {"sceNpScoreGetRankingByAccountIdPcIdForCrossSave",np_signed_out},
    {"sceNpScoreGetRankingByRangeA",np_signed_out}, {"sceNpScoreGetRankingByRangeForCrossSave",np_signed_out},
    /* NP TUS / TSS (title storage) */
    {"sceNpTusCreateNpTitleCtxA",np_new_id}, {"sceNpTssCreateNpTitleCtxA",np_new_id},
    {"sceNpTusCreateRequest",np_new_id}, {"sceNpTusDeleteRequest",np_ok}, {"sceNpTusAbortRequest",np_ok},
    {"sceNpTusDeleteNpTitleCtx",np_ok},
    {"sceNpTusDeleteMultiSlotDataA",np_ok}, {"sceNpTusDeleteMultiSlotDataVUser",np_ok},
    {"sceNpTssGetData",np_signed_out}, {"sceNpTusAddAndGetVariableA",np_signed_out},
    {"sceNpTusAddAndGetVariableAVUser",np_signed_out}, {"sceNpTusAddAndGetVariableForCrossSave",np_signed_out},
    {"sceNpTusAddAndGetVariableForCrossSaveVUser",np_signed_out}, {"sceNpTusGetDataA",np_signed_out},
    {"sceNpTusGetDataAVUser",np_signed_out}, {"sceNpTusGetDataForCrossSave",np_signed_out},
    {"sceNpTusGetDataForCrossSaveVUser",np_signed_out}, {"sceNpTusGetMultiSlotVariableA",np_signed_out},
    {"sceNpTusGetMultiSlotVariableAVUser",np_signed_out}, {"sceNpTusGetMultiSlotVariableForCrossSave",np_signed_out},
    {"sceNpTusGetMultiSlotVariableForCrossSaveVUser",np_signed_out}, {"sceNpTusSetDataA",np_signed_out},
    {"sceNpTusSetDataAVUser",np_signed_out}, {"sceNpTusSetMultiSlotVariableA",np_signed_out},
    {"sceNpTusSetMultiSlotVariableVUser",np_signed_out},
    /* NP utility (bandwidth test, word filter) */
    {"sceNpBandwidthTestInitStart",np_signed_out}, {"sceNpBandwidthTestGetStatus",np_signed_out},
    {"sceNpBandwidthTestAbort",np_ok}, {"sceNpBandwidthTestShutdown",np_ok},
    {"sceNpWordFilterCreateTitleCtxA",np_new_id}, {"sceNpWordFilterCreateRequest",np_new_id},
    {"sceNpWordFilterDeleteRequest",np_ok}, {"sceNpWordFilterDeleteTitleCtx",np_ok},
    {"sceNpWordFilterAbortRequest",np_ok}, {"sceNpWordFilterSanitizeComment",np_signed_out},
    /* NP web API */
    {"sceNpWebApiCreateContextA",np_signed_out}, {"sceNpWebApiCreateHandle",np_new_id},
    {"sceNpWebApiDeleteHandle",np_ok}, {"sceNpWebApiSendRequest2",np_signed_out},
    {"sceNpWebApiCreateExtdPushEventFilter",np_signed_out}, {"sceNpWebApiDeleteExtdPushEventFilter",np_ok},
    {"sceNpWebApiRegisterExtdPushEventCallbackA",np_signed_out},
    {"sceNpWebApiUnregisterExtdPushEventCallback",np_ok}, {"sceNpWebApiGetMemoryPoolStats",np_memory_stats},
    /* NP SNS (Facebook) */
    {"sceNpSnsFacebookCreateRequest",np_new_id}, {"sceNpSnsFacebookDeleteRequest",np_ok},
    {"sceNpSnsFacebookGetAccessToken",np_signed_out},
    {"sceNpSnsFacebookDialogInitialize",facebook_dialog_init}, {"sceNpSnsFacebookDialogOpen",facebook_dialog_open},
    {"sceNpSnsFacebookDialogUpdateStatus",facebook_dialog_status},
    {"sceNpSnsFacebookDialogGetResult",facebook_dialog_result}, {"sceNpSnsFacebookDialogTerminate",facebook_dialog_term},
    /* Dialogs that close as canceled */
    {"sceSigninDialogInitialize",signin_dialog_init}, {"sceSigninDialogOpen",signin_dialog_open},
    {"sceSigninDialogUpdateStatus",signin_dialog_status}, {"sceSigninDialogGetResult",signin_dialog_result},
    {"sceSigninDialogTerminate",signin_dialog_term},
    {"sceInvitationDialogInitialize",invitation_dialog_init}, {"sceInvitationDialogOpenA",invitation_dialog_open},
    {"sceInvitationDialogUpdateStatus",invitation_dialog_status}, {"sceInvitationDialogGetResultA",invitation_dialog_result},
    {"sceInvitationDialogTerminate",invitation_dialog_term},
    {"sceGameCustomDataDialogInitialize",custom_data_dialog_init}, {"sceGameCustomDataDialogOpenA",custom_data_dialog_open},
    {"sceGameCustomDataDialogUpdateStatus",custom_data_dialog_status},
    {"sceGameCustomDataDialogGetResultA",custom_data_dialog_result}, {"sceGameCustomDataDialogTerminate",custom_data_dialog_term},
    {"sceErrorDialogInitialize",error_dialog_init}, {"sceErrorDialogOpen",error_dialog_open},
    {"sceErrorDialogUpdateStatus",error_dialog_update}, {"sceErrorDialogGetStatus",error_dialog_update},
    {"sceErrorDialogTerminate",error_dialog_term},
    /* Trophies */
    {"sceNpTrophyGetGameIcon",trophy_icon}, {"sceNpTrophyGetGroupIcon",trophy_icon}, {"sceNpTrophyGetTrophyIcon",trophy_icon},
    {"sceNpTrophyGetGroupInfo",trophy_group_info}, {"sceNpTrophyShowTrophyList",trophy_ok},
    {"sceNpTrophyCaptureScreenshot",trophy_ok},
    /* System and user service, small ones */
    {"sceSystemServiceDisablePersonalEyeToEyeDistanceSetting",eye_distance_setting},
    {"sceSystemServiceEnablePersonalEyeToEyeDistanceSetting",eye_distance_setting},
    {"sceSystemServiceLoadExec",load_exec}, {"sceSystemServiceReportAbnormalTermination",report_abnormal_termination},
    {"sceUserServiceGetUserColor",user_color},
    {"sceAjmStrError",ajm_str_error}, {"sceAudioOutSetMixLevelPadSpk",pad_speaker_mix},
    {"sceLibcHeapGetTraceInfo",libc_heap_trace_info},
    {"sceDiscMap_7C980FFB0AA27E7A",disc_map_7c98},
    {"sceSysmoduleLoadModuleInternalWithArg",sysmodule_load_internal_with_arg},
    {"sceScreenShotEnable",screenshot_ok}, {"sceScreenShotDisable",screenshot_ok},
    {"sceScreenShotSetOverlayImageWithOrigin",screenshot_ok},
    {"sceSharePlayInitialize",share_play_ok}, {"sceSharePlaySetProhibition",share_play_ok},
    {"sceSharePlayTerminate",share_play_ok},
};

uintptr_t runtime_kob_resolve(const char *name) {
    uintptr_t found=RUNTIME_LOOKUP(exports,name);
    if (found) return found;
    found=runtime_kob_kernel_resolve(name);
    if (found) return found;
    found=runtime_kob_loader_resolve(name);
    if (found) return found;
    return runtime_kob_signal_resolve(name);
}
