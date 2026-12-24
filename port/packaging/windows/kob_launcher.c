/* "Knights of Britannia - Everton1989.exe": the port's launcher, built by
 * packaging/windows/package_kob.sh into the folder that holds:
 *   bin\tlg-probe.exe and the DLLs it loads (SDL3.dll among them: the launcher reads the
 *        controllers with it too);
 *   data\ the image run.py prepared from the player's dump (boot-linked.bin, isa-rewrite.bin,
 *         content.bin, patches.bin), window_icon.bmp, and eboot_size.txt (the size of the
 *         eboot.bin that image was made from);
 *   user\ the saves and the GPU caches; logs\ (kob_log.txt, the session before it in
 *         kob_log.1.txt and so on up to kob_log.5.txt); tlg.ini (the settings, shared with the
 *         game's menu);
 *   game_dir.txt (optional), the dump folder (CUSA08054). The dump is also looked for next to
 *   this folder (..\CUSA08054), so the two folders can move together, to another PC too.
 * The window shows the game (sce_sys\pic1.png, icon0.png and param.sfo, read from the dump and
 * never copied), its folder ("Escolher..." picks another one and writes game_dir.txt), the render
 * resolution, the display mode, FSR 1 and the shader preload (all in tlg.ini) and JOGAR. Mouse,
 * keyboard (arrows, Tab, Enter, Esc) and controllers (SDL: D-pad or left stick, A/Cross,
 * Start/Options) work. JOGAR sets what run.py sets for this game, starts bin\tlg-probe.exe without
 * a console window with its output in the log, and hides the window once the game's shows; when
 * the game ends the window comes back, with a message when it ended with an error (a closed game
 * window ends with 0).
 * The game's restart (its menu, "Aplicar e reiniciar") runs TLG_RESTART_COMMAND: this program
 * with --restart-signal <pid>, which only tells this launch; the game starts again here once the
 * old one has ended, in the same log.
 * A package without game files (packaging/windows/package_kob_publico.sh) has no data\: it has
 * prep\kob_prepare.exe, which makes data\ from the player's own dump the first time JOGAR is
 * pressed, and again when another eboot.bin is chosen (its report: logs\preparo.txt).
 * --play starts the game at once, with no window (a shortcut, Steam), and exits after it. */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <tlhelp32.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define LONG_PATH 32768
#define KEPT_LOGS 5
/* The port's author: in the launcher's name, its window and the game window's title. */
#define AUTHOR L"Everton1989"
#define TITLE L"Knights of Britannia - " AUTHOR
#define GAME_ID L"CUSA08054"
#define WINDOW_CLASS L"KnightsOfBritanniaPC.Launcher"
#define WINDOW_STYLE (WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX)
#define WM_APP_SHOW (WM_APP + 1)
#define TIMER_PADS 1
#define TIMER_WATCH 2
/* The window's client area at 96 DPI; the top BANNER_H pixels show the game's art. */
#define CLIENT_W 960
#define CLIENT_H 600
#define BANNER_H 340

#define UI_BACKGROUND RGB(14, 16, 22)
#define UI_CONTROL RGB(28, 31, 40)
#define UI_CONTROL_HOVER RGB(38, 42, 54)
#define UI_CONTROL_PRESSED RGB(50, 55, 70)
#define UI_BORDER RGB(50, 55, 70)
#define UI_TEXT RGB(236, 238, 243)
#define UI_TEXT_DIM RGB(146, 152, 167)
#define UI_ACCENT RGB(232, 176, 74)
#define UI_ACCENT_HOVER RGB(244, 194, 102)
#define UI_ACCENT_PRESSED RGB(204, 150, 56)
#define UI_ACCENT_TEXT RGB(26, 20, 10)
#define UI_SWITCH_OFF RGB(62, 67, 82)
#define UI_DISABLED RGB(44, 48, 60)
#define UI_GOOD RGB(126, 204, 146)
#define UI_WARN RGB(240, 176, 80)
#define UI_BAD RGB(240, 110, 100)

static HINSTANCE instance;
static HWND window;
static wchar_t dir[LONG_PATH], self[LONG_PATH], game[LONG_PATH], scratch[LONG_PATH];
static wchar_t command[LONG_PATH], restart_command[LONG_PATH], config[LONG_PATH], extra[4096];
static wchar_t probe[LONG_PATH], image[LONG_PATH], table[LONG_PATH], content[LONG_PATH], patches[LONG_PATH];
static wchar_t user[LONG_PATH], icon_bmp[LONG_PATH], log_path[LONG_PATH];
static int play_only, port_ready, ini_error;
/* data\ is there; prep\kob_prepare.exe can make it; it is running now. */
static int image_ready, can_prepare, preparing;
/* The game while it runs; restart_event is set by "--restart-signal <this pid>". */
static HANDLE game_process, restart_event;
static int busy(void) { return game_process || preparing; }
static DWORD game_pid, last_code;
static ULONGLONG game_started;
/* The chosen dump: eboot.bin there, param.sfo's values, another game's TITLE_ID, an eboot.bin of
 * another size than the one data\ was made from, or of the same size (verified). No version is
 * shown: this dump's param.sfo has APP_VER 01.00 and VERSION 01.02, for update 1.02. */
static struct {
    int found, wrong, other_build, verified;
    wchar_t id[32], title[256];
} info;
/* The settings the window changes, as tlg.ini holds them. */
static const char *const resolution_keys[] = {"720p", "900p", "native", "1440p", "1800p", "4K"};
static const wchar_t *const resolution_names[] = {L"720p (1280x720)",   L"900p (1600x900)",
                                                  L"1080p (nativa)",    L"1440p (2560x1440)",
                                                  L"1800p (3200x1800)", L"4K (3840x2160)"};
#define RESOLUTIONS (int)(sizeof(resolution_keys) / sizeof(*resolution_keys))
#define NATIVE 2
static const char *const display_keys[] = {"windowed", "borderless", "fullscreen"};
static const wchar_t *const display_names[] = {L"Janela", L"Janela sem borda", L"Tela cheia"};
static int resolution = NATIVE, display, fsr1, preload = 1;

/* ---- Files, tlg.ini, the dump ---- */

static void notice(HWND owner, const wchar_t *text, UINT icon) { MessageBoxW(owner, text, TITLE, MB_OK | icon); }
static int exists(const wchar_t *path) { return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES; }
/* dir\name into out. */
static const wchar_t *in_dir(wchar_t *out, const wchar_t *name) {
    swprintf(out, LONG_PATH, L"%ls\\%ls", dir, name);
    return out;
}
/* Only when not set already: the player's environment wins, as with run.py. */
static void set_default(const wchar_t *name, const wchar_t *value) {
    if (!GetEnvironmentVariableW(name, NULL, 0)) SetEnvironmentVariableW(name, value);
}
static int has_eboot(const wchar_t *folder) {
    static wchar_t eboot[LONG_PATH];
    swprintf(eboot, LONG_PATH, L"%ls\\eboot.bin", folder);
    return exists(eboot);
}

/* tlg.ini, read as the game reads it (TlgSettings ReadFile): "key=value" lines, the key exactly up
 * to the first '=', the value after it without the line's trailing blanks, '#' lines skipped; the
 * last line of a key wins. */
static char ini_text[1 << 20];
static size_t ini_length;
/* Reads the file into ini_text: 0 when it is too big to rewrite (a missing file is empty). */
static int ini_load(const wchar_t *path) {
    ini_length = 0;
    ini_text[0] = 0;
    FILE *file = _wfopen(path, L"rb");
    if (!file) return 1;
    ini_length = fread(ini_text, 1, sizeof(ini_text) - 1, file);
    const int whole = feof(file);
    fclose(file);
    ini_text[ini_length] = 0;
    return whole;
}
/* The value of the last line of key in ini_text: [*value, *end), 0 when no line has it. */
static int ini_find(const char *key, char **value, char **end) {
    const size_t length = strlen(key);
    int found = 0;
    for (char *line = ini_text; *line;) {
        char *stop = line + strcspn(line, "\n"), *next = *stop ? stop + 1 : stop;
        while (stop > line && (stop[-1] == '\r' || stop[-1] == ' ' || stop[-1] == '\t')) --stop;
        if (line[0] != '#' && (size_t)(stop - line) > length && !strncmp(line, key, length) && line[length] == '=') {
            *value = line + length + 1;
            *end = stop;
            found = 1;
        }
        line = next;
    }
    return found;
}
static int ini_get(const wchar_t *path, const char *key, char *out, size_t size) {
    char *value, *end;
    out[0] = 0;
    if (!path[0] || !ini_load(path) || !ini_find(key, &value, &end)) return 0;
    const size_t length = (size_t)(end - value) < size - 1 ? (size_t)(end - value) : size - 1;
    memcpy(out, value, length);
    out[length] = 0;
    return 1;
}
/* key=value in tlg.ini: the last line of key gets the value, or a line is added. The file is
 * replaced in one step (a .tmp file, then a rename). 1 when written. */
static int ini_set(const wchar_t *path, const char *key, const char *value) {
    static wchar_t temp[LONG_PATH];
    if (!path[0] || !ini_load(path)) return 0;
    char *old = NULL, *end = NULL;
    const int found = ini_find(key, &old, &end);
    swprintf(temp, LONG_PATH, L"%ls.tmp", path);
    FILE *out = _wfopen(temp, L"wb");
    if (!out) return 0;
    int written;
    if (found) {
        written = fwrite(ini_text, 1, (size_t)(old - ini_text), out) == (size_t)(old - ini_text) &&
                  fputs(value, out) >= 0 && fputs(end, out) >= 0;
    } else {
        written = fwrite(ini_text, 1, ini_length, out) == ini_length &&
                  (!ini_length || ini_text[ini_length - 1] == '\n' || fputs("\r\n", out) >= 0) &&
                  fprintf(out, "%s=%s\r\n", key, value) > 0;
    }
    if (fclose(out) || !written) {
        DeleteFileW(temp);
        return 0;
    }
    return MoveFileExW(temp, path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH) != 0;
}
/* The window's settings from tlg.ini (the game's menu may have changed them). */
static void load_settings(void) {
    char value[64];
    resolution = NATIVE;
    if (ini_get(config, "render_resolution", value, sizeof(value))) {
        for (int i = 0; i < RESOLUTIONS; ++i)
            if (!strcmp(value, resolution_keys[i])) resolution = i;
    }
    display = 0;
    if (ini_get(config, "display_mode", value, sizeof(value))) {
        for (int i = 0; i < 3; ++i)
            if (!_stricmp(value, display_keys[i])) display = i;
    }
    fsr1 = ini_get(config, "fsr1", value, sizeof(value)) && atoi(value) != 0;
    /* The shader preload is on unless tlg.ini says preload_shaders=0. */
    preload = !ini_get(config, "preload_shaders", value, sizeof(value)) || atoi(value) != 0;
}
static void save_setting(const char *key, const char *value) { ini_error = !ini_set(config, key, value); }

/* A string of param.sfo in the dump's sce_sys, as UTF-16: 0 when absent. */
static int sfo_read(const wchar_t *folder, const char *key, wchar_t *out, int size) {
    static unsigned char data[65536];
    static wchar_t path[LONG_PATH];
    out[0] = 0;
    swprintf(path, LONG_PATH, L"%ls\\sce_sys\\param.sfo", folder);
    FILE *file = _wfopen(path, L"rb");
    if (!file) return 0;
    const size_t n = fread(data, 1, sizeof(data), file);
    fclose(file);
    if (n < 20 || memcmp(data, "\0PSF", 4)) return 0;
    uint32_t keys, values, count;
    memcpy(&keys, data + 8, 4);
    memcpy(&values, data + 12, 4);
    memcpy(&count, data + 16, 4);
    for (uint32_t i = 0; i < count && 20 + (size_t)i * 16 + 16 <= n; ++i) {
        const unsigned char *entry = data + 20 + (size_t)i * 16;
        uint16_t key_offset, format;
        uint32_t length, offset;
        memcpy(&key_offset, entry, 2);
        memcpy(&format, entry + 2, 2);
        memcpy(&length, entry + 4, 4);
        memcpy(&offset, entry + 12, 4);
        if ((size_t)keys + key_offset >= n || (size_t)values + offset + length > n) continue;
        const char *name = (const char *)data + keys + key_offset;
        const size_t room = n - keys - key_offset;
        if (strnlen(name, room) == room || strcmp(name, key)) continue;
        if (format != 0x0204 && format != 0x0004) return 0;
        char text[1024];
        const size_t copy = length < sizeof(text) - 1 ? length : sizeof(text) - 1;
        memcpy(text, data + values + offset, copy);
        text[copy] = 0;
        if (MultiByteToWideChar(CP_UTF8, 0, text, -1, out, size) <= 0) return 0;
        /* This game's TITLE has an ideographic space ("Sins<U+3000>Knights"): a plain one. */
        for (wchar_t *c = out; *c; ++c)
            if (*c == 0x3000) *c = L' ';
        return 1;
    }
    return 0;
}

/* The dump: the folder on the first line of game_dir.txt (UTF-8) when it holds eboot.bin, else
 * ..\CUSA08054 (an absolute path in game_dir.txt is wrong once the folders move to another place
 * or PC). With neither, game is the one game_dir.txt names (shown in the window), or empty. */
static void find_game(void) {
    static wchar_t named[LONG_PATH];
    named[0] = 0;
    FILE *file = _wfopen(in_dir(scratch, L"game_dir.txt"), L"rb");
    if (file) {
        char line[8192];
        size_t length = fread(line, 1, sizeof(line) - 1, file);
        fclose(file);
        line[length] = 0;
        char *start = line;
        if ((unsigned char)start[0] == 0xEF && (unsigned char)start[1] == 0xBB && (unsigned char)start[2] == 0xBF) start += 3;
        start[strcspn(start, "\r\n")] = 0;
        size_t end = strlen(start);
        while (end && (start[end - 1] == ' ' || start[end - 1] == '\\' || start[end - 1] == '/')) start[--end] = 0;
        if (!*start || !MultiByteToWideChar(CP_UTF8, 0, start, -1, named, LONG_PATH)) named[0] = 0;
    }
    if (named[0] && has_eboot(named)) {
        wcscpy(game, named);
        return;
    }
    swprintf(scratch, LONG_PATH, L"%ls\\..\\CUSA08054", dir);
    if (!GetFullPathNameW(scratch, LONG_PATH, game, NULL)) wcscpy(game, scratch);
    if (!has_eboot(game)) wcscpy(game, named);
}
/* What the window says about the dump (see info). */
static void check_game(void) {
    static wchar_t path[LONG_PATH];
    memset(&info, 0, sizeof(info));
    info.found = game[0] && has_eboot(game);
    if (!info.found) return;
    sfo_read(game, "TITLE_ID", info.id, 32);
    sfo_read(game, "TITLE", info.title, 256);
    info.wrong = info.id[0] && wcscmp(info.id, GAME_ID);
    unsigned long long expected = 0;
    FILE *file = _wfopen(in_dir(path, L"data\\eboot_size.txt"), L"rb");
    if (file) {
        if (fscanf(file, "%llu", &expected) != 1) expected = 0;
        fclose(file);
    }
    WIN32_FILE_ATTRIBUTE_DATA data;
    swprintf(path, LONG_PATH, L"%ls\\eboot.bin", game);
    if (expected && GetFileAttributesExW(path, GetFileExInfoStandard, &data)) {
        info.verified = ((unsigned long long)data.nFileSizeHigh << 32 | data.nFileSizeLow) == expected;
        info.other_build = !info.verified;
    }
}
/* game_dir.txt for the chosen dump: none for ..\CUSA08054 (both folders can move together),
 * else its absolute path. 1 when done. */
static int write_game_dir(const wchar_t *folder) {
    static wchar_t beside[LONG_PATH], full[LONG_PATH], file_path[LONG_PATH];
    static char bytes[LONG_PATH * 3];
    in_dir(file_path, L"game_dir.txt");
    swprintf(scratch, LONG_PATH, L"%ls\\..\\CUSA08054", dir);
    if (!GetFullPathNameW(scratch, LONG_PATH, beside, NULL)) beside[0] = 0;
    if (!GetFullPathNameW(folder, LONG_PATH, full, NULL)) wcscpy(full, folder);
    if (beside[0] && !_wcsicmp(beside, full)) {
        DeleteFileW(file_path);
        return !exists(file_path);
    }
    if (!WideCharToMultiByte(CP_UTF8, 0, full, -1, bytes, (int)sizeof(bytes), NULL, NULL)) return 0;
    FILE *file = _wfopen(file_path, L"wb");
    if (!file) return 0;
    const int written = fputs(bytes, file) >= 0 && fputs("\r\n", file) >= 0;
    return !fclose(file) && written;
}

/* ---- Logs ---- */

/* logs\kob_log.N.txt into out. */
static const wchar_t *old_log(wchar_t *out, int n) {
    swprintf(out, LONG_PATH, L"%ls\\logs\\kob_log.%d.txt", dir, n);
    return out;
}
/* A new start keeps the last KEPT_LOGS sessions: kob_log.txt becomes kob_log.1.txt, 1 becomes 2... */
static void rotate_logs(void) {
    static wchar_t from[LONG_PATH], to[LONG_PATH];
    CreateDirectoryW(in_dir(from, L"logs"), NULL);
    DeleteFileW(old_log(from, KEPT_LOGS));
    for (int n = KEPT_LOGS - 1; n >= 1; --n) MoveFileExW(old_log(from, n), old_log(to, n + 1), MOVEFILE_REPLACE_EXISTING);
    MoveFileExW(in_dir(from, L"logs\\kob_log.txt"), old_log(to, 1), MOVEFILE_REPLACE_EXISTING);
}
/* The log: logs\kob_log.txt, new on a new start and continued after a restart. */
static HANDLE open_log(int append) {
    static wchar_t path[LONG_PATH];
    CreateDirectoryW(in_dir(path, L"logs"), NULL);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof(inherit), .bInheritHandle = TRUE};
    return CreateFileW(in_dir(path, L"logs\\kob_log.txt"), append ? FILE_APPEND_DATA : GENERIC_WRITE,
                       FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, &inherit,
                       append ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
}
/* One line of the launcher's own in the log (UTF-8), after the local date and time. */
static void log_line(HANDLE log, const wchar_t *text) {
    if (log == INVALID_HANDLE_VALUE) return;
    static wchar_t line[LONG_PATH];
    static char bytes[LONG_PATH * 3];
    SYSTEMTIME now;
    GetLocalTime(&now);
    swprintf(line, LONG_PATH, L"Launcher: %04u-%02u-%02u %02u:%02u:%02u %ls\r\n", now.wYear, now.wMonth, now.wDay,
             now.wHour, now.wMinute, now.wSecond, text);
    const int size = WideCharToMultiByte(CP_UTF8, 0, line, -1, bytes, (int)sizeof(bytes), NULL, NULL);
    DWORD written = 0;
    if (size > 1) WriteFile(log, bytes, (DWORD)(size - 1), &written, NULL);
}
static void log_append(const wchar_t *text) {
    HANDLE log = open_log(1);
    log_line(log, text);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
}

/* What an exit code means, in the player's words. */
static const wchar_t *describe(DWORD code) {
    switch (code) {
    case 3: return L"o programa abortou";
    case 21: return L"o runtime parou o jogo";
    case 23: return L"falha na parte gráfica (GPU)";
    case 0xC0000005: return L"acesso inválido à memória";
    case 0xC000001D: return L"uma instrução que este processador não tem";
    case 0xC0000017: return L"faltou memória";
    case 0xC00000FD: return L"estouro de pilha";
    case 0xC0000135: return L"falta uma DLL na pasta bin";
    case 0xC0000142: return L"uma DLL não conseguiu iniciar";
    case 0xC0000409: return L"falha detectada pelo próprio programa";
    default: return L"erro";
    }
}
static const wchar_t *code_text(DWORD code) {
    static wchar_t text[32];
    if (code >= 0xC0000000) swprintf(text, 32, L"0x%08lX", (unsigned long)code);
    else swprintf(text, 32, L"%lu", (unsigned long)code);
    return text;
}

/* ---- Art (GDI+, loaded at run time) ---- */

static struct {
    ULONG_PTR token;
    int ready;
    int(WINAPI *Startup)(ULONG_PTR *, const void *, void *);
    void(WINAPI *Shutdown)(ULONG_PTR);
    int(WINAPI *FromFile)(const WCHAR *, void **);
    int(WINAPI *ToBitmap)(void *, HBITMAP *, DWORD);
    int(WINAPI *Dispose)(void *);
} gdip;
static void gdip_start(void) {
    HMODULE dll = LoadLibraryW(L"gdiplus.dll");
    if (!dll) return;
    *(FARPROC *)&gdip.Startup = GetProcAddress(dll, "GdiplusStartup");
    *(FARPROC *)&gdip.Shutdown = GetProcAddress(dll, "GdiplusShutdown");
    *(FARPROC *)&gdip.FromFile = GetProcAddress(dll, "GdipCreateBitmapFromFile");
    *(FARPROC *)&gdip.ToBitmap = GetProcAddress(dll, "GdipCreateHBITMAPFromBitmap");
    *(FARPROC *)&gdip.Dispose = GetProcAddress(dll, "GdipDisposeImage");
    if (!gdip.Startup || !gdip.Shutdown || !gdip.FromFile || !gdip.ToBitmap || !gdip.Dispose) return;
    /* GdiplusStartupInput: version 1, no debug callback, GDI+'s own thread, its codecs. */
    const struct {
        UINT32 version;
        void *callback;
        BOOL no_thread, no_codecs;
    } input = {1, NULL, FALSE, FALSE};
    gdip.ready = gdip.Startup(&gdip.token, &input, NULL) == 0;
}
/* A PNG as a bitmap over the window's background; NULL when it cannot be read. The file is not
 * kept open. */
static HBITMAP load_png(const wchar_t *path, int *width, int *height) {
    if (!gdip.ready || !exists(path)) return NULL;
    void *bitmap = NULL;
    HBITMAP result = NULL;
    if (gdip.FromFile(path, &bitmap) == 0 && bitmap) {
        const DWORD background = 0xFF000000u | GetRValue(UI_BACKGROUND) << 16 | GetGValue(UI_BACKGROUND) << 8 | GetBValue(UI_BACKGROUND);
        if (gdip.ToBitmap(bitmap, &result, background) != 0) result = NULL;
        gdip.Dispose(bitmap);
    }
    BITMAP size;
    if (result && GetObjectW(result, sizeof(size), &size)) {
        *width = size.bmWidth;
        *height = size.bmHeight < 0 ? -size.bmHeight : size.bmHeight;
    } else if (result) {
        DeleteObject(result);
        result = NULL;
    }
    return result;
}
static struct {
    HBITMAP picture, icon;
    int picture_w, picture_h, icon_w, icon_h;
} art;
static void free_art(void) {
    if (art.picture) DeleteObject(art.picture);
    if (art.icon) DeleteObject(art.icon);
    memset(&art, 0, sizeof(art));
}
/* The dump's sce_sys art: the background (pic1.png, else pic0.png) and icon0.png. */
static void load_art(void) {
    static wchar_t path[LONG_PATH];
    free_art();
    if (!info.found || info.wrong) return;
    static const wchar_t *const pictures[] = {L"pic1.png", L"pic0.png"};
    for (int i = 0; i < 2 && !art.picture; ++i) {
        swprintf(path, LONG_PATH, L"%ls\\sce_sys\\%ls", game, pictures[i]);
        art.picture = load_png(path, &art.picture_w, &art.picture_h);
    }
    swprintf(path, LONG_PATH, L"%ls\\sce_sys\\icon0.png", game);
    art.icon = load_png(path, &art.icon_w, &art.icon_h);
}

/* ---- Scale (per monitor DPI) ---- */

static struct {
    UINT(WINAPI *GetDpiForWindow)(HWND);
    BOOL(WINAPI *AdjustWindowRectExForDpi)(RECT *, DWORD, BOOL, DWORD, UINT);
} api;
/* What layout sizes are multiplied by (/96): the window's DPI, less when the window would not fit
 * the screen's work area. */
static int scale = 96;
static int S(int value) { return MulDiv(value, scale, 96); }
static RECT scaled(const RECT *r) {
    const RECT result = {S(r->left), S(r->top), S(r->right), S(r->bottom)};
    return result;
}
static void dpi_awareness(void) {
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    BOOL(WINAPI *set_context)(HANDLE) = NULL;
    if (user32) {
        *(FARPROC *)&set_context = GetProcAddress(user32, "SetProcessDpiAwarenessContext");
        *(FARPROC *)&api.GetDpiForWindow = GetProcAddress(user32, "GetDpiForWindow");
        *(FARPROC *)&api.AdjustWindowRectExForDpi = GetProcAddress(user32, "AdjustWindowRectExForDpi");
    }
    /* Per monitor v2, as the manifest says (then this call fails: already set). Windows before
     * 10 1703 get the system DPI. */
    if (set_context) set_context((HANDLE)(intptr_t)-4);
    else SetProcessDPIAware();
}
static int window_dpi(void) {
    if (api.GetDpiForWindow) {
        const UINT value = api.GetDpiForWindow(window);
        if (value) return (int)value;
    }
    HDC screen = GetDC(NULL);
    const int value = GetDeviceCaps(screen, LOGPIXELSX);
    ReleaseDC(NULL, screen);
    return value > 0 ? value : 96;
}

/* ---- Drawing ---- */

static HFONT font_title, font_subtitle, font_label, font_body, font_small, font_button, font_play, font_arrow;
static HBITMAP banner, frame;
static int frame_w, frame_h;
static HFONT new_font(int size, int weight) {
    return CreateFontW(-S(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_DEFAULT_PRECIS,
                       CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE, L"Segoe UI");
}
static void make_fonts(void) {
    HFONT *const fonts[] = {&font_title, &font_subtitle, &font_label, &font_body,
                            &font_small, &font_button,   &font_play,  &font_arrow};
    for (size_t i = 0; i < sizeof(fonts) / sizeof(*fonts); ++i)
        if (*fonts[i]) DeleteObject(*fonts[i]);
    font_title = new_font(30, FW_SEMIBOLD);
    font_subtitle = new_font(15, FW_SEMIBOLD);
    font_label = new_font(14, FW_NORMAL);
    font_body = new_font(15, FW_NORMAL);
    font_small = new_font(13, FW_NORMAL);
    font_button = new_font(15, FW_SEMIBOLD);
    font_play = new_font(22, FW_BOLD);
    font_arrow = new_font(24, FW_NORMAL);
}
static void fill(HDC dc, RECT r, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    FillRect(dc, &r, brush);
    DeleteObject(brush);
}
static void round_rect(HDC dc, RECT r, int round, COLORREF color, COLORREF border) {
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, border);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, round, round);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}
static void dot(HDC dc, int x, int y, int size, COLORREF color) {
    HBRUSH brush = CreateSolidBrush(color);
    HPEN pen = CreatePen(PS_SOLID, 1, color);
    HGDIOBJ old_brush = SelectObject(dc, brush), old_pen = SelectObject(dc, pen);
    Ellipse(dc, x, y, x + size, y + size);
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(brush);
    DeleteObject(pen);
}
/* The keyboard and controller focus: a gold outline around r. */
static void focus_ring(HDC dc, RECT r, int round) {
    InflateRect(&r, S(4), S(4));
    HPEN pen = CreatePen(PS_INSIDEFRAME, S(2) > 2 ? S(2) : 2, UI_ACCENT);
    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(NULL_BRUSH)), old_pen = SelectObject(dc, pen);
    RoundRect(dc, r.left, r.top, r.right, r.bottom, round + S(8), round + S(8));
    SelectObject(dc, old_brush);
    SelectObject(dc, old_pen);
    DeleteObject(pen);
}
static void text(HDC dc, const wchar_t *s, RECT r, HFONT font, COLORREF color, UINT format) {
    HGDIOBJ old = SelectObject(dc, font);
    SetTextColor(dc, color);
    SetBkMode(dc, TRANSPARENT);
    DrawTextW(dc, s, -1, &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
}
static void shadow_text(HDC dc, const wchar_t *s, RECT r, HFONT font, COLORREF color) {
    const UINT format = DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS;
    RECT shadow = r;
    OffsetRect(&shadow, S(1) > 1 ? S(1) : 1, S(2) > 1 ? S(2) : 1);
    text(dc, s, shadow, font, RGB(0, 0, 0), format);
    text(dc, s, r, font, color, format);
}
/* Fades r into the background: its alpha goes from `from` to `to` (0-255, smoothly) downwards
 * (vertical) or rightwards. */
static void fade(HDC dc, RECT r, int vertical, int from, int to) {
    const int width = r.right - r.left, height = r.bottom - r.top, steps = vertical ? height : width;
    if (width <= 0 || height <= 0) return;
    BITMAPINFO format = {.bmiHeader = {.biSize = sizeof(BITMAPINFOHEADER), .biWidth = vertical ? 1 : steps,
                                       .biHeight = vertical ? -steps : -1, .biPlanes = 1, .biBitCount = 32,
                                       .biCompression = BI_RGB}};
    void *bits = NULL;
    HBITMAP ramp = CreateDIBSection(dc, &format, DIB_RGB_COLORS, &bits, NULL, 0);
    if (!ramp || !bits) {
        if (ramp) DeleteObject(ramp);
        return;
    }
    uint32_t *pixel = bits;
    for (int i = 0; i < steps; ++i) {
        const double t = steps > 1 ? (double)i / (steps - 1) : 1.0, smooth = t * t * (3 - 2 * t);
        const uint32_t alpha = (uint32_t)(from + (to - from) * smooth + 0.5);
        pixel[i] = alpha << 24 | (GetRValue(UI_BACKGROUND) * alpha / 255) << 16 | (GetGValue(UI_BACKGROUND) * alpha / 255) << 8 |
                   GetBValue(UI_BACKGROUND) * alpha / 255;
    }
    HDC source = CreateCompatibleDC(dc);
    HGDIOBJ old = SelectObject(source, ramp);
    const BLENDFUNCTION blend = {AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    GdiAlphaBlend(dc, r.left, r.top, width, height, source, 0, 0, vertical ? 1 : steps, vertical ? steps : 1, blend);
    SelectObject(source, old);
    DeleteDC(source);
    DeleteObject(ramp);
}
/* The top of the window at the current scale: the game's art faded into the background, its icon,
 * its name and the port's author. Made again when the dump or the scale changes. */
static void build_banner(void) {
    if (banner) DeleteObject(banner);
    const int width = S(CLIENT_W), height = S(BANNER_H);
    HDC screen = GetDC(NULL);
    HDC dc = CreateCompatibleDC(screen);
    banner = CreateCompatibleBitmap(screen, width, height);
    ReleaseDC(NULL, screen);
    if (!banner) {
        DeleteDC(dc);
        return;
    }
    HGDIOBJ old = SelectObject(dc, banner);
    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, NULL);
    const RECT all = {0, 0, width, height};
    fill(dc, all, UI_BACKGROUND);
    if (art.picture) {
        /* Fills the width; the band shown is a little above the middle (faces, titles). */
        int source_w = art.picture_w, source_h = (int)((long long)art.picture_w * height / width);
        if (source_h > art.picture_h) {
            source_h = art.picture_h;
            source_w = (int)((long long)art.picture_h * width / height);
        }
        HDC source = CreateCompatibleDC(dc);
        HGDIOBJ old_source = SelectObject(source, art.picture);
        StretchBlt(dc, 0, 0, width, height, source, (art.picture_w - source_w) / 2, (art.picture_h - source_h) * 2 / 5,
                   source_w, source_h, SRCCOPY);
        SelectObject(source, old_source);
        DeleteDC(source);
        const RECT bottom = {0, height * 3 / 10, width, height}, left = {0, 0, width * 3 / 5, height};
        fade(dc, bottom, 1, 0, 255);
        fade(dc, left, 0, 150, 0);
    } else {
        TRIVERTEX corners[2] = {{0, 0, 52 << 8, 40 << 8, 26 << 8, 0xFF00},
                                {width, height, (COLOR16)(GetRValue(UI_BACKGROUND) << 8),
                                 (COLOR16)(GetGValue(UI_BACKGROUND) << 8), (COLOR16)(GetBValue(UI_BACKGROUND) << 8), 0xFF00}};
        GRADIENT_RECT order = {0, 1};
        GdiGradientFill(dc, corners, 2, &order, 1, GRADIENT_FILL_RECT_V);
    }
    int left = S(32);
    if (art.icon) {
        const RECT frame_rect = {S(32) - 1, S(232) - 1, S(32) + S(84) + 1, S(232) + S(84) + 1};
        fill(dc, frame_rect, UI_BORDER);
        HDC source = CreateCompatibleDC(dc);
        HGDIOBJ old_source = SelectObject(source, art.icon);
        StretchBlt(dc, S(32), S(232), S(84), S(84), source, 0, 0, art.icon_w, art.icon_h, SRCCOPY);
        SelectObject(source, old_source);
        DeleteDC(source);
        left = S(32) + S(84) + S(20);
    }
    const RECT title_rect = {left, S(236), width - S(32), S(278)}, subtitle_rect = {left, S(280), width - S(32), S(304)};
    shadow_text(dc, info.found && !info.wrong && info.title[0] ? info.title : L"Knights of Britannia", title_rect,
                font_title, UI_TEXT);
    shadow_text(dc, L"Port para PC por " AUTHOR, subtitle_rect, font_subtitle, UI_ACCENT);
    SelectObject(dc, old);
    DeleteDC(dc);
}

/* ---- Widgets ---- */

enum { W_PLAY, W_FOLDER, W_RESOLUTION, W_DISPLAY, W_FSR, W_PRELOAD, W_LOGS, W_QUIT, W_COUNT };
static const RECT layout[W_COUNT] = {
    [W_PLAY] = {640, 356, 928, 428},       [W_FOLDER] = {176, 356, 600, 392}, [W_RESOLUTION] = {176, 404, 600, 440},
    [W_DISPLAY] = {176, 452, 600, 488},    [W_FSR] = {24, 504, 600, 540},     [W_PRELOAD] = {24, 548, 600, 584},
    [W_LOGS] = {640, 504, 928, 540},       [W_QUIT] = {640, 548, 928, 584},
};
static const RECT status_area = {640, 438, 928, 500};
/* Arrows and the D-pad: up and down in a column; left and right go to the other column, or change
 * a choice. Tab follows the enum's order. */
static const signed char move_up[W_COUNT] = {
    [W_PLAY] = W_PLAY, [W_FOLDER] = W_FOLDER, [W_RESOLUTION] = W_FOLDER, [W_DISPLAY] = W_RESOLUTION,
    [W_FSR] = W_DISPLAY, [W_PRELOAD] = W_FSR, [W_LOGS] = W_PLAY, [W_QUIT] = W_LOGS};
static const signed char move_down[W_COUNT] = {
    [W_PLAY] = W_LOGS, [W_FOLDER] = W_RESOLUTION, [W_RESOLUTION] = W_DISPLAY, [W_DISPLAY] = W_FSR,
    [W_FSR] = W_PRELOAD, [W_PRELOAD] = W_PRELOAD, [W_LOGS] = W_QUIT, [W_QUIT] = W_QUIT};
static const signed char move_left[W_COUNT] = {
    [W_PLAY] = W_FOLDER, [W_FOLDER] = W_FOLDER, [W_RESOLUTION] = W_RESOLUTION, [W_DISPLAY] = W_DISPLAY,
    [W_FSR] = W_FSR, [W_PRELOAD] = W_PRELOAD, [W_LOGS] = W_FSR, [W_QUIT] = W_PRELOAD};
static const signed char move_right[W_COUNT] = {
    [W_PLAY] = W_PLAY, [W_FOLDER] = W_PLAY, [W_RESOLUTION] = W_RESOLUTION, [W_DISPLAY] = W_DISPLAY,
    [W_FSR] = W_LOGS, [W_PRELOAD] = W_QUIT, [W_LOGS] = W_LOGS, [W_QUIT] = W_QUIT};
static int hover = -1, pressed = -1, focus = W_PLAY, focus_visible, tracking;

static int is_choice(int id) { return id == W_RESOLUTION || id == W_DISPLAY; }
static void redraw(void) {
    if (window) InvalidateRect(window, NULL, FALSE);
}
static COLORREF control_color(int id) {
    return pressed == id ? UI_CONTROL_PRESSED : hover == id ? UI_CONTROL_HOVER : UI_CONTROL;
}
static void paint_folder(HDC dc) {
    const RECT box = scaled(&layout[W_FOLDER]);
    const int active = hover == W_FOLDER || pressed == W_FOLDER;
    round_rect(dc, box, S(10), control_color(W_FOLDER), UI_BORDER);
    const RECT button = {box.right - S(108), box.top + S(5), box.right - S(5), box.bottom - S(5)};
    round_rect(dc, button, S(8), pressed == W_FOLDER ? UI_ACCENT_PRESSED : active ? UI_ACCENT_HOVER : UI_CONTROL_PRESSED,
               pressed == W_FOLDER ? UI_ACCENT_PRESSED : active ? UI_ACCENT_HOVER : UI_CONTROL_PRESSED);
    text(dc, L"Escolher...", button, font_small, active ? UI_ACCENT_TEXT : UI_TEXT, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    const RECT path = {box.left + S(12), box.top, button.left - S(8), box.bottom};
    text(dc, game[0] ? game : L"Nenhuma pasta escolhida", path, font_small, game[0] ? UI_TEXT : UI_TEXT_DIM,
         DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_PATH_ELLIPSIS);
    if (focus == W_FOLDER && focus_visible) focus_ring(dc, box, S(10));
}
static void paint_choice(HDC dc, int id, const wchar_t *value) {
    const RECT box = scaled(&layout[id]);
    const int active = hover == id || pressed == id;
    round_rect(dc, box, S(10), control_color(id), UI_BORDER);
    const RECT left = {box.left, box.top, box.left + S(44), box.bottom - S(3)};
    const RECT right = {box.right - S(44), box.top, box.right, box.bottom - S(3)};
    text(dc, L"\x2039", left, font_arrow, active ? UI_ACCENT : UI_TEXT_DIM, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    text(dc, L"\x203A", right, font_arrow, active ? UI_ACCENT : UI_TEXT_DIM, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    text(dc, value, box, font_body, UI_TEXT, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (focus == id && focus_visible) focus_ring(dc, box, S(10));
}
static void paint_toggle(HDC dc, int id, const wchar_t *label, const wchar_t *hint, int on) {
    const RECT row = scaled(&layout[id]);
    if (hover == id || pressed == id) round_rect(dc, row, S(10), control_color(id), control_color(id));
    const int middle = (row.top + row.bottom) / 2;
    const RECT pill = {row.left + S(8), middle - S(11), row.left + S(8) + S(40), middle + S(11)};
    round_rect(dc, pill, S(22), on ? UI_ACCENT : UI_SWITCH_OFF, on ? UI_ACCENT : UI_SWITCH_OFF);
    const int knob = S(16);
    dot(dc, on ? pill.right - S(3) - knob : pill.left + S(3), middle - knob / 2, knob, on ? UI_ACCENT_TEXT : UI_TEXT);
    RECT label_rect = {pill.right + S(12), row.top, row.right - S(8), row.bottom};
    text(dc, label, label_rect, font_body, UI_TEXT, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    if (hint) {
        SIZE size = {0, 0};
        HGDIOBJ old = SelectObject(dc, font_body);
        GetTextExtentPoint32W(dc, label, (int)wcslen(label), &size);
        SelectObject(dc, old);
        label_rect.left += size.cx + S(10);
        text(dc, hint, label_rect, font_small, UI_TEXT_DIM, DT_SINGLELINE | DT_VCENTER | DT_LEFT | DT_END_ELLIPSIS);
    }
    if (focus == id && focus_visible) focus_ring(dc, row, S(10));
}
static void paint_button(HDC dc, int id, const wchar_t *label) {
    const RECT box = scaled(&layout[id]);
    round_rect(dc, box, S(10), control_color(id), UI_BORDER);
    text(dc, label, box, font_button, UI_TEXT, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (focus == id && focus_visible) focus_ring(dc, box, S(10));
}
static void paint_play(HDC dc) {
    const RECT box = scaled(&layout[W_PLAY]);
    const int enabled = port_ready && !busy();
    const wchar_t *label = preparing ? L"PREPARANDO..." : game_process ? L"ABRINDO..." : !info.found || info.wrong ? L"ESCOLHER O JOGO" : L"JOGAR";
    const COLORREF color = !enabled ? UI_DISABLED
                           : pressed == W_PLAY ? UI_ACCENT_PRESSED
                           : hover == W_PLAY   ? UI_ACCENT_HOVER
                                               : UI_ACCENT;
    round_rect(dc, box, S(14), color, color);
    text(dc, label, box, font_play, enabled ? UI_ACCENT_TEXT : UI_TEXT_DIM, DT_SINGLELINE | DT_VCENTER | DT_CENTER);
    if (focus == W_PLAY && focus_visible) focus_ring(dc, box, S(14));
}
/* Under JOGAR: what is ready or wrong, then the dump's TITLE_ID and version. */
static void paint_status(HDC dc) {
    wchar_t line[512], detail[128] = L"";
    COLORREF color = UI_GOOD;
    if (!port_ready) {
        wcscpy(line, exists(probe) ? L"Falta a pasta data\\ (o jogo já preparado). Extraia por cima da sua pasta do PC."
                                   : L"Faltam arquivos do port (bin\\). Monte a pasta de novo com package_kob.sh.");
        color = UI_BAD;
    } else if (preparing) {
        wcscpy(line, L"Preparando o jogo a partir do seu dump. Isso leva um ou dois minutos, só na primeira vez.");
        color = UI_ACCENT;
    } else if (game_process) {
        wcscpy(line, L"Abrindo o jogo...");
        color = UI_ACCENT;
    } else if (!info.found) {
        wcscpy(line, game[0] ? L"O eboot.bin não está na pasta escolhida. Escolha a CUSA08054 do seu dump."
                             : L"Escolha a pasta do jogo: a CUSA08054 do seu dump.");
        color = UI_WARN;
    } else if (info.wrong) {
        swprintf(line, 512, L"Esta pasta é de outro jogo (%ls). Escolha a CUSA08054.", info.id);
        color = UI_BAD;
    } else if (last_code) {
        swprintf(line, 512, L"A última sessão fechou com um erro (código %ls). Veja os logs.", code_text(last_code));
        color = UI_BAD;
    } else if (ini_error) {
        wcscpy(line, L"Não foi possível gravar o tlg.ini.");
        color = UI_BAD;
    } else if (can_prepare && (!image_ready || info.other_build)) {
        wcscpy(line, L"Pronto. No próximo JOGAR, o port prepara o jogo a partir do seu dump (um ou dois minutos).");
    } else if (info.other_build) {
        wcscpy(line, L"Este eboot.bin não é o usado na montagem desta pasta: o jogo pode não abrir.");
        color = UI_WARN;
    } else {
        wcscpy(line, L"Pronto para jogar.");
    }
    if (info.found && !info.wrong)
        wcscpy(detail, info.verified ? GAME_ID L" \x00B7 eboot.bin conferido" : GAME_ID);
    const RECT area = scaled(&status_area);
    RECT measure = area;
    HGDIOBJ old = SelectObject(dc, font_small);
    DrawTextW(dc, line, -1, &measure, DT_WORDBREAK | DT_CALCRECT | DT_NOPREFIX);
    SelectObject(dc, old);
    text(dc, line, area, font_small, color, DT_WORDBREAK | DT_LEFT);
    if (detail[0]) {
        const RECT below = {area.left, measure.bottom + S(2), area.right, area.bottom};
        text(dc, detail, below, font_small, UI_TEXT_DIM, DT_SINGLELINE | DT_LEFT | DT_END_ELLIPSIS);
    }
}
static void paint(HDC dc, int width, int height) {
    const RECT all = {0, 0, width, height};
    fill(dc, all, UI_BACKGROUND);
    if (banner) {
        HDC source = CreateCompatibleDC(dc);
        HGDIOBJ old = SelectObject(source, banner);
        BitBlt(dc, 0, 0, S(CLIENT_W), S(BANNER_H), source, 0, 0, SRCCOPY);
        SelectObject(source, old);
        DeleteDC(source);
    }
    static const wchar_t *const labels[] = {L"Jogo", L"Resolução", L"Exibição"};
    static const int rows[] = {W_FOLDER, W_RESOLUTION, W_DISPLAY};
    for (int i = 0; i < 3; ++i) {
        RECT r = scaled(&layout[rows[i]]);
        r.left = S(32);
        r.right = S(168);
        text(dc, labels[i], r, font_label, UI_TEXT_DIM, DT_SINGLELINE | DT_VCENTER | DT_LEFT);
    }
    paint_folder(dc);
    paint_choice(dc, W_RESOLUTION, resolution_names[resolution]);
    paint_choice(dc, W_DISPLAY, display_names[display]);
    paint_toggle(dc, W_FSR, L"Ampliar com AMD FSR 1", L"só tem efeito com resolução menor que a da janela", fsr1);
    paint_toggle(dc, W_PRELOAD, L"Carregar o cache de shaders antes de jogar", NULL, preload);
    paint_play(dc);
    paint_status(dc);
    paint_button(dc, W_LOGS, L"Abrir a pasta dos logs");
    paint_button(dc, W_QUIT, L"Sair");
}
static int hit(POINT p) {
    for (int i = 0; i < W_COUNT; ++i) {
        const RECT r = scaled(&layout[i]);
        if (PtInRect(&r, p)) return i;
    }
    return -1;
}

/* Sizes the window for its monitor's DPI (dpi 0: ask the window), centered on the work area or at
 * the top left of `at` (WM_DPICHANGED's rectangle), and remakes what depends on the scale. */
static void fit_window(int dpi, const RECT *at) {
    if (!dpi) dpi = window_dpi();
    RECT border = {0, 0, 100, 100};
    if (!api.AdjustWindowRectExForDpi || !api.AdjustWindowRectExForDpi(&border, WINDOW_STYLE, FALSE, 0, (UINT)dpi))
        AdjustWindowRectEx(&border, WINDOW_STYLE, FALSE, 0);
    const int border_w = border.right - border.left - 100, border_h = border.bottom - border.top - 100;
    MONITORINFO monitor = {.cbSize = sizeof(monitor)};
    GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &monitor);
    const RECT work = monitor.rcWork;
    const int work_w = work.right - work.left, work_h = work.bottom - work.top;
    scale = dpi;
    if (scale > (work_w - border_w) * 96 / CLIENT_W) scale = (work_w - border_w) * 96 / CLIENT_W;
    if (scale > (work_h - border_h) * 96 / CLIENT_H) scale = (work_h - border_h) * 96 / CLIENT_H;
    if (scale < 48) scale = 48;
    const int width = S(CLIENT_W) + border_w, height = S(CLIENT_H) + border_h;
    const int x = at ? at->left : work.left + (work_w - width) / 2, y = at ? at->top : work.top + (work_h - height) / 2;
    SetWindowPos(window, NULL, x, y, width, height, SWP_NOZORDER | SWP_NOACTIVATE);
    make_fonts();
    build_banner();
    redraw();
}
/* Windows 10 and 11: a dark title bar; Windows 11: in the window's own color. */
static void dark_title_bar(void) {
    HMODULE dwm = LoadLibraryW(L"dwmapi.dll");
    if (!dwm) return;
    HRESULT(WINAPI *set)(HWND, DWORD, const void *, DWORD) = NULL;
    *(FARPROC *)&set = GetProcAddress(dwm, "DwmSetWindowAttribute");
    if (!set) return;
    const BOOL dark = TRUE;
    if (FAILED(set(window, 20, &dark, sizeof(dark)))) set(window, 19, &dark, sizeof(dark));
    const COLORREF caption = UI_BACKGROUND;
    set(window, 35, &caption, sizeof(caption));
}

/* ---- Controllers (SDL3 from bin\, the same the game uses) ---- */

typedef struct SDL_Gamepad SDL_Gamepad;
enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_ACCEPT = 16, PAD_START = 32 };
#define PADS 8
static struct {
    HMODULE dll;
    int loaded, tried, ready, primed;
    bool(__cdecl *Init)(uint32_t);
    void(__cdecl *Quit)(void);
    uint32_t *(__cdecl *GetGamepads)(int *);
    SDL_Gamepad *(__cdecl *OpenGamepad)(uint32_t);
    void(__cdecl *CloseGamepad)(SDL_Gamepad *);
    bool(__cdecl *GamepadConnected)(SDL_Gamepad *);
    void(__cdecl *UpdateGamepads)(void);
    bool(__cdecl *GetGamepadButton)(SDL_Gamepad *, int);
    int16_t(__cdecl *GetGamepadAxis)(SDL_Gamepad *, int);
    void(__cdecl *FlushEvents)(uint32_t, uint32_t);
    void(__cdecl *Free)(void *);
    uint32_t ids[PADS];
    SDL_Gamepad *pads[PADS];
    unsigned held;
    ULONGLONG repeat_at;
} sdl;
/* Once per showing of the window (SDL_Init can take a moment: the first timer tick does it). */
static void pads_start(void) {
    if (sdl.ready || sdl.tried) return;
    sdl.tried = 1;
    if (!sdl.loaded) {
        static wchar_t path[LONG_PATH];
        sdl.loaded = 1;
        sdl.dll = LoadLibraryExW(in_dir(path, L"bin\\SDL3.dll"), NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
        if (!sdl.dll) return;
        *(FARPROC *)&sdl.Init = GetProcAddress(sdl.dll, "SDL_Init");
        *(FARPROC *)&sdl.Quit = GetProcAddress(sdl.dll, "SDL_Quit");
        *(FARPROC *)&sdl.GetGamepads = GetProcAddress(sdl.dll, "SDL_GetGamepads");
        *(FARPROC *)&sdl.OpenGamepad = GetProcAddress(sdl.dll, "SDL_OpenGamepad");
        *(FARPROC *)&sdl.CloseGamepad = GetProcAddress(sdl.dll, "SDL_CloseGamepad");
        *(FARPROC *)&sdl.GamepadConnected = GetProcAddress(sdl.dll, "SDL_GamepadConnected");
        *(FARPROC *)&sdl.UpdateGamepads = GetProcAddress(sdl.dll, "SDL_UpdateGamepads");
        *(FARPROC *)&sdl.GetGamepadButton = GetProcAddress(sdl.dll, "SDL_GetGamepadButton");
        *(FARPROC *)&sdl.GetGamepadAxis = GetProcAddress(sdl.dll, "SDL_GetGamepadAxis");
        *(FARPROC *)&sdl.FlushEvents = GetProcAddress(sdl.dll, "SDL_FlushEvents");
        *(FARPROC *)&sdl.Free = GetProcAddress(sdl.dll, "SDL_free");
        if (!sdl.Init || !sdl.Quit || !sdl.GetGamepads || !sdl.OpenGamepad || !sdl.CloseGamepad ||
            !sdl.GamepadConnected || !sdl.UpdateGamepads || !sdl.GetGamepadButton || !sdl.GetGamepadAxis ||
            !sdl.FlushEvents || !sdl.Free) {
            FreeLibrary(sdl.dll);
            sdl.dll = NULL;
        }
    }
    if (!sdl.dll) return;
    sdl.ready = sdl.Init(0x2000u); /* SDL_INIT_GAMEPAD */
    sdl.primed = 0;
    sdl.held = 0;
}
/* Before the game starts: the controllers are the game's. */
static void pads_stop(void) {
    if (sdl.ready) {
        for (int p = 0; p < PADS; ++p)
            if (sdl.pads[p]) sdl.CloseGamepad(sdl.pads[p]);
        memset(sdl.pads, 0, sizeof(sdl.pads));
        sdl.Quit();
        sdl.ready = 0;
    }
    sdl.tried = 0;
}
static void key(int vk);
static void play(void);
/* Every 33 ms while the window shows: every controller, as arrows, Enter and JOGAR. A held
 * direction repeats after 400 ms, every 120 ms. */
static void pads_poll(void) {
    if (!sdl.ready) return;
    sdl.UpdateGamepads();
    sdl.FlushEvents(0, 0xFFFF); /* the events nobody reads */
    int count = 0;
    uint32_t *ids = sdl.GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) {
        int known = 0, slot = -1;
        for (int p = 0; p < PADS; ++p) {
            if (sdl.pads[p] && sdl.ids[p] == ids[i]) known = 1;
            if (!sdl.pads[p] && slot < 0) slot = p;
        }
        if (!known && slot >= 0 && (sdl.pads[slot] = sdl.OpenGamepad(ids[i]))) sdl.ids[slot] = ids[i];
    }
    if (ids) sdl.Free(ids);
    unsigned held = 0;
    for (int p = 0; p < PADS; ++p) {
        SDL_Gamepad *pad = sdl.pads[p];
        if (!pad) continue;
        if (!sdl.GamepadConnected(pad)) {
            sdl.CloseGamepad(pad);
            sdl.pads[p] = NULL;
            continue;
        }
        const int x = sdl.GetGamepadAxis(pad, 0), y = sdl.GetGamepadAxis(pad, 1); /* left stick */
        if (sdl.GetGamepadButton(pad, 11) || y < -20000) held |= PAD_UP;      /* D-pad up */
        if (sdl.GetGamepadButton(pad, 12) || y > 20000) held |= PAD_DOWN;
        if (sdl.GetGamepadButton(pad, 13) || x < -20000) held |= PAD_LEFT;
        if (sdl.GetGamepadButton(pad, 14) || x > 20000) held |= PAD_RIGHT;
        if (sdl.GetGamepadButton(pad, 0)) held |= PAD_ACCEPT; /* south: A, Cross */
        if (sdl.GetGamepadButton(pad, 6)) held |= PAD_START;  /* Start, Options */
    }
    const ULONGLONG now = GetTickCount64();
    const unsigned directions = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;
    unsigned fire = held & ~sdl.held;
    if (held & directions) {
        if (fire & directions) sdl.repeat_at = now + 400;
        else if (now >= sdl.repeat_at) {
            fire |= held & directions;
            sdl.repeat_at = now + 120;
        }
    }
    sdl.held = held;
    /* The first look only learns what is already held (the button that ended the game). */
    if (!sdl.primed) {
        sdl.primed = 1;
        return;
    }
    if (GetForegroundWindow() != window || busy() || !fire) return;
    if (fire & PAD_UP) key(VK_UP);
    if (fire & PAD_DOWN) key(VK_DOWN);
    if (fire & PAD_LEFT) key(VK_LEFT);
    if (fire & PAD_RIGHT) key(VK_RIGHT);
    if (fire & PAD_START) play();
    else if (fire & PAD_ACCEPT) key(VK_RETURN);
}

/* ---- The game ---- */

static void show_window(void) {
    ShowWindow(window, IsIconic(window) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(window);
    SetTimer(window, TIMER_PADS, 33, NULL);
    redraw();
}
static int start_game(int restart) {
    /* What tlg.ini says now (the game's menu may have just changed it, before a restart). */
    char value[16];
    const int preload_now = !ini_get(config, "preload_shaders", value, sizeof(value)) || atoi(value) != 0;
    SetEnvironmentVariableW(L"TLG_PRELOAD_SHADERS", preload_now ? L"1" : L"0");
    swprintf(command, LONG_PATH, L"\"%ls\" \"%ls\" --content-profile \"%ls\" --patches \"%ls\" --app0 \"%ls\" "
             L"--user \"%ls\" --timeout 0", probe, image, content, patches, game, user);
    if (exists(table)) {
        const size_t used = wcslen(command);
        swprintf(command + used, LONG_PATH - used, L" --isa-rewrite \"%ls\"", table);
    }
    const size_t used = wcslen(command);
    swprintf(command + used, LONG_PATH - used, L"%ls", extra);

    if (!restart) rotate_logs();
    HANDLE log = open_log(restart);
    swprintf(scratch, LONG_PATH, restart ? L"restart, game %ls" : L"start, game %ls", game);
    log_line(log, scratch);
    pads_stop();
    KillTimer(window, TIMER_PADS);
    ResetEvent(restart_event);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof(inherit), .bInheritHandle = TRUE};
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES,
                            .hStdInput = input, .hStdOutput = log, .hStdError = log};
    PROCESS_INFORMATION process;
    const BOOL started = CreateProcessW(probe, command, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &startup, &process);
    const DWORD error = started ? 0 : GetLastError();
    if (!started) {
        swprintf(scratch, LONG_PATH, L"could not start bin\\tlg-probe.exe (error %lu)", (unsigned long)error);
        log_line(log, scratch);
    }
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    if (!started) {
        swprintf(scratch, LONG_PATH, L"Não foi possível iniciar bin\\tlg-probe.exe (erro %lu).", (unsigned long)error);
        notice(play_only ? NULL : window, scratch, MB_ICONERROR);
        if (!play_only) show_window();
        return 0;
    }
    CloseHandle(process.hThread);
    game_process = process.hProcess;
    game_pid = process.dwProcessId;
    game_started = GetTickCount64();
    /* The window says "Abrindo o jogo..." until the game's window shows, then hides. */
    if (!play_only && IsWindowVisible(window)) SetTimer(window, TIMER_WATCH, 250, NULL);
    redraw();
    return 1;
}
static BOOL CALLBACK find_game_window(HWND candidate, LPARAM found) {
    DWORD pid = 0;
    GetWindowThreadProcessId(candidate, &pid);
    if (pid != game_pid || !IsWindowVisible(candidate)) return TRUE;
    *(HWND *)found = candidate;
    return FALSE;
}
static void watch_game(void) {
    HWND found = NULL;
    if (game_process) EnumWindows(find_game_window, (LPARAM)&found);
    if (!game_process || found || GetTickCount64() - game_started > 60000) {
        KillTimer(window, TIMER_WATCH);
        if (game_process) ShowWindow(window, SW_HIDE);
    }
}
/* The game ran "<this program> --restart-signal <pid>" before it ended: that process (its child)
 * may still be starting when the game is gone, so it is waited for. */
static int restart_asked(DWORD pid) {
    if (WaitForSingleObject(restart_event, 0) == WAIT_OBJECT_0) return 1;
    const wchar_t *name = wcsrchr(self, L'\\');
    name = name ? name + 1 : self;
    int helper = 0;
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W entry = {.dwSize = sizeof(entry)};
        for (BOOL more = Process32FirstW(snapshot, &entry); more && !helper; more = Process32NextW(snapshot, &entry))
            helper = entry.th32ParentProcessID == pid && !_wcsicmp(entry.szExeFile, name);
        CloseHandle(snapshot);
    }
    return WaitForSingleObject(restart_event, helper ? 10000 : 0) == WAIT_OBJECT_0;
}
/* tlg.ini: render_resolution back to native (a resolution the game cannot start with would fail
 * every start). 1 when the file changed. */
static int revert_resolution(void) {
    char value[64];
    if (!ini_get(config, "render_resolution", value, sizeof(value)) || !value[0] || !strcmp(value, "native")) return 0;
    return ini_set(config, "render_resolution", "native");
}
static void game_ended(void) {
    DWORD code = 0;
    GetExitCodeProcess(game_process, &code);
    CloseHandle(game_process);
    game_process = NULL;
    KillTimer(window, TIMER_WATCH);
    const ULONGLONG seconds = (GetTickCount64() - game_started) / 1000;
    /* A restart ends the game with 0 as well. */
    if (!code && restart_asked(game_pid)) {
        ResetEvent(restart_event);
        swprintf(scratch, LONG_PATH, L"the game ended after %llu s to start again (its settings menu)", seconds);
        log_append(scratch);
        if (start_game(1)) return;
    }
    /* A render resolution the game cannot start with (memory, the display setup) would fail at
     * every start: a failure in the first minute puts tlg.ini back to the native one. */
    const int reverted = code && seconds < 60 && revert_resolution();
    swprintf(scratch, LONG_PATH, L"the game ended after %llu s with exit code %ls%ls", seconds, code_text(code),
             code ? L" (an error)" : L"");
    log_append(scratch);
    if (reverted) log_append(L"render_resolution put back to native in tlg.ini (the game failed in its first minute)");
    load_settings();
    last_code = code;
    if (!play_only) show_window();
    if (code) {
        swprintf(scratch, LONG_PATH,
                 L"%ls: %ls (código %ls).%ls\n\nO log desta sessão está em:\n%ls\n\nAs %d sessões anteriores ficam na "
                 L"mesma pasta, em kob_log.1.txt (a mais recente) até kob_log.%d.txt.",
                 seconds < 20 ? L"O jogo fechou logo depois de abrir" : L"O jogo fechou por um erro", describe(code),
                 code_text(code),
                 reverted ? L"\n\nA resolução de renderização voltou para 1080p (nativa), para a próxima abertura." : L"",
                 log_path, KEPT_LOGS, KEPT_LOGS);
        notice(play_only ? NULL : window, scratch, MB_ICONERROR);
    }
    if (play_only) PostQuitMessage((int)code);
}

/* ---- Actions ---- */

/* The system's folder picker, starting next to the current dump (or this folder). */
static int pick_folder(wchar_t *out) {
    static const GUID clsid_dialog = {0xdc1c5a9c, 0xe88a, 0x4dde, {0xa5, 0xa1, 0x60, 0xf8, 0x2a, 0x20, 0xae, 0xf7}};
    static const GUID iid_dialog = {0xd57c7288, 0xd4ad, 0x4768, {0xbe, 0x02, 0x9d, 0x96, 0x95, 0x32, 0xd9, 0x60}};
    static const GUID iid_item = {0x43826d1e, 0xe718, 0x42ee, {0xbc, 0x55, 0xa1, 0xe2, 0x61, 0xc3, 0x7b, 0xfe}};
    static wchar_t start[LONG_PATH];
    IFileOpenDialog *dialog = NULL;
    if (FAILED(CoCreateInstance(&clsid_dialog, NULL, CLSCTX_INPROC_SERVER, &iid_dialog, (void **)&dialog)) || !dialog) {
        notice(window, L"Não foi possível abrir a janela de escolher a pasta.", MB_ICONERROR);
        return 0;
    }
    FILEOPENDIALOGOPTIONS options = 0;
    if (SUCCEEDED(IFileOpenDialog_GetOptions(dialog, &options)))
        IFileOpenDialog_SetOptions(dialog, options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
    IFileOpenDialog_SetTitle(dialog, L"Escolha a pasta do jogo (CUSA08054)");
    IFileOpenDialog_SetOkButtonLabel(dialog, L"Usar esta pasta");
    wcscpy(start, game[0] ? game : dir);
    wchar_t *slash = wcsrchr(start, L'\\');
    if (slash && slash > start + 2) *slash = 0;
    IShellItem *folder = NULL;
    if (SUCCEEDED(SHCreateItemFromParsingName(start, NULL, &iid_item, (void **)&folder)) && folder) {
        IFileOpenDialog_SetFolder(dialog, folder);
        IShellItem_Release(folder);
    }
    int picked = 0;
    if (SUCCEEDED(IFileOpenDialog_Show(dialog, window))) {
        IShellItem *item = NULL;
        if (SUCCEEDED(IFileOpenDialog_GetResult(dialog, &item)) && item) {
            PWSTR path = NULL;
            if (SUCCEEDED(IShellItem_GetDisplayName(item, SIGDN_FILESYSPATH, &path)) && path) {
                wcsncpy(out, path, LONG_PATH - 1);
                out[LONG_PATH - 1] = 0;
                CoTaskMemFree(path);
                picked = 1;
            }
            IShellItem_Release(item);
        }
    }
    IFileOpenDialog_Release(dialog);
    return picked;
}
/* "Escolher...": the dump folder, or the folder that holds CUSA08054; another game's is refused. */
static void choose_folder(void) {
    static wchar_t picked[LONG_PATH], inside[LONG_PATH];
    wchar_t id[32], title[256];
    if (!pick_folder(picked)) return;
    size_t length = wcslen(picked);
    while (length > 3 && (picked[length - 1] == L'\\' || picked[length - 1] == L'/')) picked[--length] = 0;
    if (!has_eboot(picked)) {
        swprintf(inside, LONG_PATH, L"%ls\\CUSA08054", picked);
        if (!has_eboot(inside)) {
            notice(window, L"Essa pasta não tem o eboot.bin do jogo.\n\nEscolha a pasta CUSA08054 do seu dump (a que tem o "
                           L"eboot.bin e a pasta sce_sys).", MB_ICONWARNING);
            return;
        }
        wcscpy(picked, inside);
    }
    if (sfo_read(picked, "TITLE_ID", id, 32) && wcscmp(id, GAME_ID)) {
        sfo_read(picked, "TITLE", title, 256);
        swprintf(scratch, LONG_PATH, L"Essa pasta é de outro jogo: %ls (%ls).\n\nEste port é do The Seven Deadly Sins: "
                 L"Knights of Britannia (CUSA08054).", title[0] ? title : L"sem nome", id);
        notice(window, scratch, MB_ICONWARNING);
        return;
    }
    if (!write_game_dir(picked)) {
        notice(window, L"Não foi possível gravar o game_dir.txt nesta pasta.", MB_ICONERROR);
        return;
    }
    wcscpy(game, picked);
    check_game();
    load_art();
    build_banner();
    last_code = 0;
    redraw();
}
/* The port is not whole: the program itself, or data\ (the image made from the player's dump). A
 * copy of the port without game files has no data\: it goes over a folder that has one. */
/* What the folder has: the port, the game's image, and what makes that image. */
static void look_at_folder(void) {
    static wchar_t path[LONG_PATH];
    image_ready = exists(image) && exists(content) && exists(patches);
    can_prepare = exists(in_dir(path, L"prep\\kob_prepare.exe"));
    port_ready = exists(probe) && (image_ready || can_prepare);
    if (exists(icon_bmp)) set_default(L"TLG_WINDOW_ICON", icon_bmp);
}
/* data\ from the chosen dump, when it is missing or was made from another eboot.bin. The window
 * stays alive meanwhile. 1 when the game can start. */
static int prepare_image(void) {
    static wchar_t tool[LONG_PATH], target[LONG_PATH], report[LONG_PATH], line[LONG_PATH];
    if (!can_prepare || (image_ready && !info.other_build)) return image_ready;
    CreateDirectoryW(in_dir(report, L"logs"), NULL);
    in_dir(report, L"logs\\preparo.txt");
    in_dir(tool, L"prep\\kob_prepare.exe");
    in_dir(target, L"data");
    swprintf(line, LONG_PATH, L"\"%ls\" \"%ls\" \"%ls\"", tool, game, target);
    SECURITY_ATTRIBUTES inherit = {.nLength = sizeof(inherit), .bInheritHandle = TRUE};
    HANDLE log = CreateFileW(report, GENERIC_WRITE, FILE_SHARE_READ, &inherit, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, NULL);
    STARTUPINFOW startup = {.cb = sizeof(startup), .dwFlags = STARTF_USESTDHANDLES,
                            .hStdInput = input, .hStdOutput = log, .hStdError = log};
    PROCESS_INFORMATION process;
    const BOOL started = CreateProcessW(tool, line, NULL, NULL, TRUE, CREATE_NO_WINDOW, NULL, dir, &startup, &process);
    if (log != INVALID_HANDLE_VALUE) CloseHandle(log);
    if (input != INVALID_HANDLE_VALUE) CloseHandle(input);
    DWORD code = 1;
    if (started) {
        CloseHandle(process.hThread);
        preparing = 1;
        redraw();
        for (int waiting = 1; waiting;) {
            MSG msg;
            if (MsgWaitForMultipleObjectsEx(1, &process.hProcess, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE) != WAIT_OBJECT_0 + 1)
                break;
            while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) { /* the session is ending */
                    TerminateProcess(process.hProcess, 1);
                    PostQuitMessage((int)msg.wParam);
                    waiting = 0;
                    break;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
        }
        WaitForSingleObject(process.hProcess, 5000);
        GetExitCodeProcess(process.hProcess, &code);
        CloseHandle(process.hProcess);
        preparing = 0;
    }
    look_at_folder();
    check_game();
    redraw();
    if (!code && image_ready) return 1;
    swprintf(line, LONG_PATH, L"Não foi possível preparar o jogo a partir do seu dump.\n\nConfira se a pasta CUSA08054 está "
             L"completa (com sce_module e Media) e se há espaço livre no disco.\n\nO relatório está em:\n%ls", report);
    notice(play_only ? NULL : window, line, MB_ICONERROR);
    return 0;
}
static const wchar_t *missing_files(void) {
    return exists(probe) ? L"Falta a pasta data\\, com o jogo já preparado a partir do seu dump.\n\nSe você baixou só o port, sem "
                           L"arquivos do jogo, extraia-o por cima da sua pasta \"Knights of Britannia PC\", que já tem a data\\. "
                           L"Senão, monte a pasta de novo com packaging/windows/package_kob.sh."
                         : L"Falta bin\\tlg-probe.exe nesta pasta. Monte a pasta de novo com "
                           L"packaging/windows/package_kob.sh.";
}
static void play(void) {
    if (busy()) return;
    if (!port_ready) {
        notice(window, missing_files(), MB_ICONERROR);
        return;
    }
    if (!info.found || info.wrong) {
        choose_folder();
        return;
    }
    if (can_prepare) {
        if (!prepare_image()) return;
    } else if (info.other_build &&
        MessageBoxW(window, L"Este eboot.bin não é o que foi usado para montar esta pasta (outra versão ou outro dump): o "
                            L"jogo pode não abrir.\n\nPara corrigir, monte a pasta de novo com package_kob.sh e este "
                            L"jogo.\n\nJogar assim mesmo?", TITLE, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES)
        return;
    last_code = 0;
    start_game(0);
}
static void change(int id, int direction) {
    if (id == W_RESOLUTION) {
        resolution = (resolution + direction + RESOLUTIONS) % RESOLUTIONS;
        save_setting("render_resolution", resolution_keys[resolution]);
    } else if (id == W_DISPLAY) {
        display = (display + direction + 3) % 3;
        save_setting("display_mode", display_keys[display]);
    }
}
static void activate(int id, int direction) {
    static wchar_t logs[LONG_PATH];
    if (busy()) return;
    switch (id) {
    case W_PLAY: play(); break;
    case W_FOLDER: choose_folder(); break;
    case W_RESOLUTION:
    case W_DISPLAY: change(id, direction); break;
    case W_FSR:
        fsr1 = !fsr1;
        save_setting("fsr1", fsr1 ? "1" : "0");
        break;
    case W_PRELOAD:
        preload = !preload;
        save_setting("preload_shaders", preload ? "1" : "0");
        break;
    case W_LOGS:
        CreateDirectoryW(in_dir(logs, L"logs"), NULL);
        ShellExecuteW(window, L"open", logs, NULL, NULL, SW_SHOWNORMAL);
        break;
    case W_QUIT: PostMessageW(window, WM_CLOSE, 0, 0); break;
    }
    redraw();
}
/* The keyboard, and the controllers through it. The first arrow only shows the focus. */
static void key(int vk) {
    if (busy()) return;
    const int moves = vk == VK_UP || vk == VK_DOWN || vk == VK_LEFT || vk == VK_RIGHT || vk == VK_TAB;
    if (moves && !focus_visible) {
        focus_visible = 1;
        redraw();
        return;
    }
    switch (vk) {
    case VK_UP: focus = move_up[focus]; break;
    case VK_DOWN: focus = move_down[focus]; break;
    case VK_LEFT:
        if (is_choice(focus)) change(focus, -1);
        else focus = move_left[focus];
        break;
    case VK_RIGHT:
        if (is_choice(focus)) change(focus, 1);
        else focus = move_right[focus];
        break;
    case VK_TAB: focus = (focus + (GetKeyState(VK_SHIFT) < 0 ? W_COUNT - 1 : 1)) % W_COUNT; break;
    case VK_RETURN:
    case VK_SPACE: activate(focus, 1); return;
    case VK_ESCAPE: PostMessageW(window, WM_CLOSE, 0, 0); return;
    default: return;
    }
    focus_visible = 1;
    redraw();
}

static LRESULT CALLBACK window_proc(HWND hwnd, UINT message, WPARAM wparam, LPARAM lparam) {
    const POINT point = {(int)(short)LOWORD(lparam), (int)(short)HIWORD(lparam)};
    switch (message) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(hwnd, &ps);
        RECT client;
        GetClientRect(hwnd, &client);
        if (!frame || frame_w != client.right || frame_h != client.bottom) {
            if (frame) DeleteObject(frame);
            frame = CreateCompatibleBitmap(dc, client.right, client.bottom);
            frame_w = client.right;
            frame_h = client.bottom;
        }
        if (frame) {
            HDC memory = CreateCompatibleDC(dc);
            HGDIOBJ old = SelectObject(memory, frame);
            paint(memory, client.right, client.bottom);
            BitBlt(dc, 0, 0, client.right, client.bottom, memory, 0, 0, SRCCOPY);
            SelectObject(memory, old);
            DeleteDC(memory);
        } else {
            paint(dc, client.right, client.bottom);
        }
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        const int over = hit(point);
        if (over != hover) {
            hover = over;
            redraw();
        }
        if (!tracking) {
            TRACKMOUSEEVENT track = {.cbSize = sizeof(track), .dwFlags = TME_LEAVE, .hwndTrack = hwnd};
            tracking = TrackMouseEvent(&track);
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking = 0;
        if (hover >= 0) {
            hover = -1;
            redraw();
        }
        return 0;
    case WM_LBUTTONDOWN:
        if (busy()) return 0;
        pressed = hit(point);
        if (pressed >= 0) {
            focus = pressed;
            SetCapture(hwnd);
        }
        redraw();
        return 0;
    case WM_LBUTTONUP: {
        if (pressed < 0) return 0;
        const int was = pressed;
        pressed = -1;
        ReleaseCapture();
        if (hit(point) == was) {
            const RECT box = scaled(&layout[was]);
            /* A choice goes back from its left arrow, forward from the rest. */
            activate(was, is_choice(was) && point.x < box.left + S(48) ? -1 : 1);
        }
        redraw();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (pressed >= 0) {
            pressed = -1;
            redraw();
        }
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lparam) == HTCLIENT) {
            POINT cursor;
            GetCursorPos(&cursor);
            ScreenToClient(hwnd, &cursor);
            SetCursor(LoadCursorW(NULL, MAKEINTRESOURCEW(!busy() && hit(cursor) >= 0 ? 32649 : 32512)));
            return TRUE;
        }
        break;
    case WM_KEYDOWN: key((int)wparam); return 0;
    case WM_TIMER:
        if (wparam == TIMER_PADS) {
            pads_start();
            pads_poll();
        } else if (wparam == TIMER_WATCH) {
            watch_game();
        }
        return 0;
    case WM_DPICHANGED: fit_window(HIWORD(wparam), (const RECT *)lparam); return 0;
    case WM_APP_SHOW:
        if (!game_process) show_window();
        return 0;
    case WM_CLOSE:
        if (!busy()) DestroyWindow(hwnd);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(hwnd, message, wparam, lparam);
}

/* The messages, and the game's end as soon as it happens. */
static int run(void) {
    MSG msg;
    for (;;) {
        const DWORD handles = game_process ? 1 : 0;
        const DWORD result = MsgWaitForMultipleObjectsEx(handles, &game_process, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (handles && result == WAIT_OBJECT_0) {
            game_ended();
            continue;
        }
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return (int)msg.wParam;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
}

int WINAPI wWinMain(HINSTANCE this_instance, HINSTANCE previous, PWSTR unused, int show) {
    (void)previous, (void)unused;
    instance = this_instance;
    DWORD length = GetModuleFileNameW(NULL, self, LONG_PATH);
    if (!length || length >= LONG_PATH) return 1;
    wcscpy(dir, self);
    wchar_t *slash = wcsrchr(dir, L'\\');
    if (slash) *slash = 0;

    /* Arguments: --restart-signal <pid> (the game's restart), --play; the rest goes to tlg-probe. */
    int count = 0;
    wchar_t **argv = CommandLineToArgvW(GetCommandLineW(), &count);
    if (argv && count >= 3 && !wcscmp(argv[1], L"--restart-signal")) {
        swprintf(scratch, 64, L"Local\\KnightsOfBritanniaPC.Restart.%lu", wcstoul(argv[2], NULL, 10));
        HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, scratch);
        if (event) {
            SetEvent(event);
            CloseHandle(event);
        }
        LocalFree(argv);
        return 0;
    }
    for (int i = 1; argv && i < count; ++i) {
        if (!wcscmp(argv[i], L"--play")) {
            play_only = 1;
            continue;
        }
        if (wcslen(extra) + wcslen(argv[i]) + 4 < sizeof(extra) / sizeof(*extra)) {
            wcscat(extra, L" \"");
            wcscat(extra, argv[i]);
            wcscat(extra, L"\"");
        }
    }
    if (argv) LocalFree(argv);
    dpi_awareness();
    /* One launcher at a time (two games would write the same saves): a second start shows the
     * first one's window, or says that the game is open. The mutex goes away with this process. */
    SetLastError(0);
    HANDLE single = CreateMutexW(NULL, FALSE, L"Local\\KnightsOfBritanniaPC.Launcher");
    if (single && GetLastError() == ERROR_ALREADY_EXISTS) {
        HWND other = FindWindowW(WINDOW_CLASS, NULL);
        if (other && IsWindowVisible(other)) {
            DWORD pid = 0;
            GetWindowThreadProcessId(other, &pid);
            AllowSetForegroundWindow(pid);
            PostMessageW(other, WM_APP_SHOW, 0, 0);
        } else {
            notice(NULL, L"O jogo já está aberto.", MB_ICONINFORMATION);
        }
        CloseHandle(single);
        return 0;
    }

    in_dir(probe, L"bin\\tlg-probe.exe");
    in_dir(image, L"data\\boot-linked.bin");
    in_dir(table, L"data\\isa-rewrite.bin");
    in_dir(content, L"data\\content.bin");
    in_dir(patches, L"data\\patches.bin");
    in_dir(user, L"user");
    in_dir(icon_bmp, L"data\\window_icon.bmp");
    in_dir(log_path, L"logs\\kob_log.txt");
    look_at_folder();
    find_game();
    check_game();
    CreateDirectoryW(user, NULL);

    /* What run.py sets for this game (graphics_options defaults, no upscaler, 60 Hz). */
    set_default(L"TLG_CONFIG", in_dir(scratch, L"tlg.ini"));
    set_default(L"TLG_DEFERRED_READBACK", L"1");
    set_default(L"TLG_STALE_READBACK", L"1");
    set_default(L"TLG_ASYNC_SHADERS", L"1");
    set_default(L"TLG_UPSCALER", L"none");
    set_default(L"TLG_READBACK_LINEAR", L"1");
    set_default(L"TLG_VBLANK_HZ", L"60");
    set_default(L"TLG_ENGINE_FPS", L"60");
    set_default(L"TLG_GPU_USER_DIR", user);
    /* The game window's title: the game's own name, then the port's author. */
    set_default(L"TLG_WINDOW_TITLE_SUFFIX", L" - " AUTHOR);
    /* The port's menu in this window's language: Windows has no LANG, and the menu would be in English. */
    set_default(L"TLG_UI_LANG", L"pt_BR");
    const DWORD config_size = GetEnvironmentVariableW(L"TLG_CONFIG", config, LONG_PATH);
    if (!config_size || config_size >= LONG_PATH) config[0] = 0;
    swprintf(restart_command, LONG_PATH, L"\"%ls\" --restart-signal %lu", self, (unsigned long)GetCurrentProcessId());
    SetEnvironmentVariableW(L"TLG_RESTART_COMMAND", restart_command);
    swprintf(scratch, 64, L"Local\\KnightsOfBritanniaPC.Restart.%lu", (unsigned long)GetCurrentProcessId());
    restart_event = CreateEventW(NULL, TRUE, FALSE, scratch);
    load_settings();

    if (play_only) {
        const wchar_t *problem = !port_ready   ? missing_files()
                                 : !info.found ? L"O jogo (eboot.bin) não foi encontrado. Abra este programa sem --play e "
                                                 L"escolha a pasta CUSA08054."
                                 : info.wrong  ? L"A pasta escolhida é de outro jogo. Abra este programa sem --play e "
                                                 L"escolha a pasta CUSA08054."
                                               : NULL;
        if (problem) {
            notice(NULL, problem, MB_ICONERROR);
            CloseHandle(single);
            return 1;
        }
    }
    const int com = SUCCEEDED(CoInitializeEx(NULL, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE));
    gdip_start();

    WNDCLASSEXW type = {.cbSize = sizeof(type), .lpfnWndProc = window_proc, .hInstance = instance,
                        .hCursor = LoadCursorW(NULL, MAKEINTRESOURCEW(32512)), .lpszClassName = WINDOW_CLASS};
    /* The launcher's icon (resource 1, from the dump's icon0.png), when the build made one. */
    type.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXICON),
                                   GetSystemMetrics(SM_CYICON), LR_DEFAULTCOLOR);
    type.hIconSm = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(1), IMAGE_ICON, GetSystemMetrics(SM_CXSMICON),
                                     GetSystemMetrics(SM_CYSMICON), LR_DEFAULTCOLOR);
    RegisterClassExW(&type);
    window = CreateWindowExW(0, WINDOW_CLASS, TITLE, WINDOW_STYLE, CW_USEDEFAULT, CW_USEDEFAULT, 100, 100, NULL, NULL,
                             instance, NULL);
    int code = 0;
    if (!window) {
        notice(NULL, L"Não foi possível abrir a janela do launcher.", MB_ICONERROR);
        code = 1;
    } else if (play_only) {
        code = (!can_prepare || prepare_image()) && start_game(0) ? run() : 1;
    } else {
        load_art();
        fit_window(0, NULL);
        dark_title_bar();
        ShowWindow(window, show == SW_SHOWMINIMIZED || show == SW_MINIMIZE || show == SW_SHOWMINNOACTIVE ? show : SW_SHOWNORMAL);
        UpdateWindow(window);
        SetTimer(window, TIMER_PADS, 33, NULL);
        run();
        code = 0;
    }
    pads_stop();
    free_art();
    if (gdip.ready) gdip.Shutdown(gdip.token);
    if (com) CoUninitialize();
    if (restart_event) CloseHandle(restart_event);
    CloseHandle(single);
    return code;
}
