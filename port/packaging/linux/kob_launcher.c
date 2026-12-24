/* bin/kob-launcher: the port's launcher for Linux and the Steam Deck, the same window as the
 * Windows one (packaging/windows/kob_launcher.c: its layout, colors, texts and rules), drawn here
 * with SDL3. "Knights of Britannia - Everton1989.sh" starts it; packaging/linux/package_kob.sh
 * builds it into the folder that holds:
 *   bin/ kob-launcher, tlg-probe, gpu/libtlggpu.so and lib/ (the libraries a distribution may
 *        lack, SDL3 among them);
 *   data/ the image prepared from the player's dump (boot-linked.bin, content.bin, patches.bin;
 *        isa-rewrite.bin for CPUs without SSE4A and others), eboot_size.txt (the size of the
 *        eboot.bin that image was made from), window_icon.bmp and icon.png. A package without the
 *        image has prep/ (the port's own Python scripts): the first start makes data/ from the
 *        dump with the system's python3, in a few seconds;
 *   user/ the saves and the GPU caches; logs/ (kob_log.txt, the session before it in
 *        kob_log.1.txt and so on up to kob_log.5.txt); tlg.ini (the settings, shared with the
 *        game's menu);
 *   saves-do-pc/ and tlg-do-pc.ini (optional): the PC's saves, copied into user/ only while it
 *        has none, and the PC's settings, for the first start here;
 *   game_dir.txt (optional), the dump folder (CUSA08054). It is also looked for next to this
 *        folder, inside it, in the home folder and on SD cards and USB drives.
 * The window shows the game (sce_sys/pic1.png, icon0.png and param.sfo, read from the dump and
 * never copied), its folder ("Escolher..." opens a list that a controller can use), the render
 * resolution, the display mode, FSR 1 and the shader preload (all in tlg.ini) and JOGAR. Mouse,
 * touch, keyboard (arrows, Tab, Enter, Esc) and controllers (D-pad or left stick, A/Cross,
 * B/Circle, Start/Options) work. In the Steam Deck's Game Mode it fills the screen (960x600 is
 * the Deck's 1280x800 shape). JOGAR sets what run.py sets for this game and starts bin/tlg-probe
 * with its output in the log; the window goes away once the game's opens and comes back when the
 * game ends, with a message when it ended with an error.
 * The game's restart (its menu, "Aplicar e reiniciar") runs TLG_RESTART_COMMAND, which only leaves
 * logs/.restart: the game starts again here once the old one has ended, in the same log.
 * --play starts the game at once, with no window, and exits after it. */
#define _GNU_SOURCE
#include <SDL3/SDL.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <glob.h>
#include <limits.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "miniz.h"
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#pragma GCC diagnostic pop

#define LONG_PATH 4096
#define KEPT_LOGS 5
/* The port's author: in the launcher's name, its window and the game window's title. */
#define AUTHOR "Everton1989"
#define TITLE "Knights of Britannia - " AUTHOR
#define GAME_ID "CUSA08054"
#define APP_ID "knights-of-britannia-pc"
/* The layout's size at 96 DPI; the top BANNER_H pixels show the game's art. */
#define CLIENT_W 960
#define CLIENT_H 600
#define BANNER_H 340

#define RGB(r, g, b) (0xFF000000u | (uint32_t)(r) << 16 | (uint32_t)(g) << 8 | (uint32_t)(b))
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

static SDL_Window *window;
static char dir[LONG_PATH], game[LONG_PATH], config[LONG_PATH], log_path[LONG_PATH], restart_file[LONG_PATH];
static char **extra;
static int extra_count;
static int play_only, probe_ready, image_ready, can_prepare, ini_error, game_mode, steam_deck;
/* What the window says instead of JOGAR while something runs. */
static enum { IDLE, OPENING, PREPARING } busy;
static volatile pid_t child;               /* the game, or the preparation, while it runs */
static volatile sig_atomic_t stop_signal;  /* SIGTERM and others: Steam's "Exit game", a shutdown */
static volatile sig_atomic_t raise_window; /* SIGUSR1: a second start asks for this window */
static int last_code;
static int lock_file = -1;
/* The chosen dump: eboot.bin there, param.sfo's values, another game's TITLE_ID, an eboot.bin of
 * another size than the one data/ was made from, or of the same size (verified). */
static struct {
    int found, wrong, other_build, verified;
    char id[32], title[256];
} info;
/* The settings the window changes, as tlg.ini holds them. */
static const char *const resolution_keys[] = {"720p", "900p", "native", "1440p", "1800p", "4K"};
static const char *const resolution_names[] = {"720p (1280x720)",   "900p (1600x900)",   "1080p (nativa)",
                                               "1440p (2560x1440)", "1800p (3200x1800)", "4K (3840x2160)"};
#define RESOLUTIONS (int)(sizeof(resolution_keys) / sizeof(*resolution_keys))
#define NATIVE 2
static const char *const display_keys[] = {"windowed", "borderless", "fullscreen"};
static const char *const display_names[] = {"Janela", "Janela sem borda", "Tela cheia"};
static int resolution = NATIVE, display, fsr1, preload = 1;

/* ---- Files, tlg.ini, the dump ---- */

static int exists(const char *path) { return access(path, F_OK) == 0; }
/* dir/name into out. */
static const char *in_dir(char *out, const char *name) {
    snprintf(out, LONG_PATH, "%s/%s", dir, name);
    return out;
}
static int has_eboot(const char *folder) {
    char eboot[LONG_PATH + 16];
    snprintf(eboot, sizeof(eboot), "%s/eboot.bin", folder);
    return exists(eboot);
}
/* A whole file, with a 0 after it; NULL when it cannot be read or is larger than most. */
static unsigned char *read_file(const char *path, size_t *size, size_t most) {
    FILE *file = fopen(path, "rb");
    if (!file) return NULL;
    struct stat s;
    unsigned char *data = NULL;
    if (!fstat(fileno(file), &s) && S_ISREG(s.st_mode) && (uint64_t)s.st_size <= most) {
        data = malloc((size_t)s.st_size + 1);
        if (data) {
            *size = fread(data, 1, (size_t)s.st_size, file);
            data[*size] = 0;
        }
    }
    fclose(file);
    return data;
}

/* tlg.ini, read as the game reads it (TlgSettings ReadFile): "key=value" lines, the key exactly up
 * to the first '=', the value after it without the line's trailing blanks, '#' lines skipped; the
 * last line of a key wins. */
static char ini_text[1 << 20];
static size_t ini_length;
/* Reads the file into ini_text: 0 when it is too big to rewrite (a missing file is empty). */
static int ini_load(const char *path) {
    ini_length = 0;
    ini_text[0] = 0;
    FILE *file = fopen(path, "rb");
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
static int ini_get(const char *path, const char *key, char *out, size_t size) {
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
static int ini_set(const char *path, const char *key, const char *value) {
    char temp[LONG_PATH + 8];
    if (!path[0] || !ini_load(path)) return 0;
    char *old = NULL, *end = NULL;
    const int found = ini_find(key, &old, &end);
    snprintf(temp, sizeof(temp), "%s.tmp", path);
    FILE *out = fopen(temp, "wb");
    if (!out) return 0;
    int written;
    if (found) {
        written = fwrite(ini_text, 1, (size_t)(old - ini_text), out) == (size_t)(old - ini_text) &&
                  fputs(value, out) >= 0 && fputs(end, out) >= 0;
    } else {
        written = fwrite(ini_text, 1, ini_length, out) == ini_length &&
                  (!ini_length || ini_text[ini_length - 1] == '\n' || fputs("\n", out) >= 0) &&
                  fprintf(out, "%s=%s\n", key, value) > 0;
    }
    if (fclose(out) || !written || rename(temp, path)) {
        unlink(temp);
        return 0;
    }
    return 1;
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
            if (!strcasecmp(value, display_keys[i])) display = i;
    }
    fsr1 = ini_get(config, "fsr1", value, sizeof(value)) && atoi(value) != 0;
    /* The shader preload is on unless tlg.ini says preload_shaders=0. */
    preload = !ini_get(config, "preload_shaders", value, sizeof(value)) || atoi(value) != 0;
}
static void save_setting(const char *key, const char *value) { ini_error = !ini_set(config, key, value); }

/* A string of param.sfo in the dump's sce_sys (UTF-8): 0 when absent. */
static int sfo_read(const char *folder, const char *key, char *out, size_t size) {
    char path[LONG_PATH + 32];
    out[0] = 0;
    snprintf(path, sizeof(path), "%s/sce_sys/param.sfo", folder);
    size_t n = 0;
    unsigned char *data = read_file(path, &n, 65536);
    if (!data) return 0;
    int result = 0;
    uint32_t keys = 0, values = 0, count = 0;
    if (n >= 20 && !memcmp(data, "\0PSF", 4)) {
        memcpy(&keys, data + 8, 4);
        memcpy(&values, data + 12, 4);
        memcpy(&count, data + 16, 4);
    }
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
        if (format != 0x0204 && format != 0x0004) break;
        const size_t copy = length < size - 1 ? length : size - 1;
        memcpy(out, data + values + offset, copy);
        out[copy] = 0;
        /* This game's TITLE has an ideographic space ("Sins<U+3000>Knights"): a plain one. */
        for (char *c = out; (c = strstr(c, "\xE3\x80\x80"));) {
            *c++ = ' ';
            memmove(c, c + 2, strlen(c + 2) + 1);
        }
        result = out[0] != 0;
        break;
    }
    free(data);
    return result;
}

/* The places a dump is looked for by itself, besides game_dir.txt: next to this folder, inside it,
 * the home folder and the drives SteamOS mounts. `use` gets each folder that holds an eboot.bin;
 * it stops at the first one `use` accepts. */
static int search_games(int (*use)(const char *folder)) {
    const char *home = getenv("HOME");
    char patterns[16][LONG_PATH + 32];
    int count = 0;
    snprintf(patterns[count++], sizeof(*patterns), "%s/../" GAME_ID, dir);
    snprintf(patterns[count++], sizeof(*patterns), "%s/" GAME_ID, dir);
    static const char *const folders[] = {"", "/Games", "/Jogos", "/Downloads", "/Desktop", "/Documents"};
    for (size_t i = 0; home && *home && i < sizeof(folders) / sizeof(*folders); ++i)
        snprintf(patterns[count++], sizeof(*patterns), "%s%s/" GAME_ID, home, folders[i]);
    const int plain = count; /* these are paths as they are: a '[' in one is no pattern */
    static const char *const drives[] = {"/run/media/*", "/run/media/*/*", "/run/media/*/*/*"};
    for (size_t i = 0; i < sizeof(drives) / sizeof(*drives); ++i)
        snprintf(patterns[count++], sizeof(*patterns), "%s/" GAME_ID, drives[i]);
    for (int i = 0; i < count; ++i) {
        glob_t found;
        if (i < plain) {
            char real[PATH_MAX];
            if (has_eboot(patterns[i]) && realpath(patterns[i], real) && use(real)) return 1;
            continue;
        }
        if (glob(patterns[i], GLOB_NOSORT, NULL, &found)) continue;
        int used = 0;
        for (size_t p = 0; p < found.gl_pathc && !used; ++p)
            used = has_eboot(found.gl_pathv[p]) && use(found.gl_pathv[p]);
        globfree(&found);
        if (used) return 1;
    }
    return 0;
}
/* This game's dump (or one with no param.sfo to say). */
static int use_game(const char *folder) {
    char id[32];
    if (sfo_read(folder, "TITLE_ID", id, sizeof(id)) && strcmp(id, GAME_ID)) return 0;
    snprintf(game, sizeof(game), "%s", folder);
    return 1;
}
/* The dump: the folder game_dir.txt names (its first line that is not empty or a '#' comment) when
 * it holds eboot.bin, else the first one found (search_games). With neither, game is the one
 * game_dir.txt names (shown in the window), or empty. */
static void find_game(void) {
    char named[LONG_PATH] = "", path[LONG_PATH];
    size_t size;
    char *text = (char *)read_file(in_dir(path, "game_dir.txt"), &size, 1 << 16);
    for (char *line = text; line && *line;) {
        char *stop = line + strcspn(line, "\n"), *next = *stop ? stop + 1 : stop;
        *stop = 0;
        if (!strncmp(line, "\xEF\xBB\xBF", 3)) line += 3;
        while (stop > line && (isspace((unsigned char)stop[-1]) || (stop[-1] == '/' && stop > line + 1))) *--stop = 0;
        if (*line && *line != '#') {
            snprintf(named, sizeof(named), "%s", line);
            break;
        }
        line = next;
    }
    free(text);
    if (named[0] && has_eboot(named)) {
        snprintf(game, sizeof(game), "%s", named);
        return;
    }
    if (!search_games(use_game)) snprintf(game, sizeof(game), "%s", named);
}
/* What the window says about the dump (see info). */
static void check_game(void) {
    char path[LONG_PATH + 16];
    memset(&info, 0, sizeof(info));
    info.found = game[0] && has_eboot(game);
    if (!info.found) return;
    sfo_read(game, "TITLE_ID", info.id, sizeof(info.id));
    sfo_read(game, "TITLE", info.title, sizeof(info.title));
    info.wrong = info.id[0] && strcmp(info.id, GAME_ID);
    unsigned long long expected = 0;
    FILE *file = fopen(in_dir(path, "data/eboot_size.txt"), "rb");
    if (file) {
        if (fscanf(file, "%llu", &expected) != 1) expected = 0;
        fclose(file);
    }
    struct stat s;
    snprintf(path, sizeof(path), "%s/eboot.bin", game);
    if (expected && !stat(path, &s)) {
        info.verified = (unsigned long long)s.st_size == expected;
        info.other_build = !info.verified;
    }
}
/* What the folder has: the runtime, the game's image, or what makes the image from the dump. */
static void check_port(void) {
    char path[LONG_PATH];
    probe_ready = exists(in_dir(path, "bin/tlg-probe")) && exists(in_dir(path, "bin/gpu/libtlggpu.so"));
    image_ready = exists(in_dir(path, "data/boot-linked.bin")) && exists(in_dir(path, "data/content.bin")) &&
                  exists(in_dir(path, "data/patches.bin"));
    can_prepare = exists(in_dir(path, "prep/kob_prepare.py"));
}
static int found_alone; /* set by note_found: the chosen dump is one search_games finds by itself */
static int note_found(const char *folder) {
    char a[PATH_MAX], b[PATH_MAX];
    found_alone = realpath(folder, a) && realpath(game, b) && !strcmp(a, b);
    return 1; /* only the first one counts */
}
/* game_dir.txt for the chosen dump: none for the one that is found anyway (the two folders can
 * move together), else its path. 1 when done. */
static int write_game_dir(void) {
    char path[LONG_PATH];
    in_dir(path, "game_dir.txt");
    found_alone = 0;
    search_games(note_found);
    if (found_alone) return !unlink(path) || errno == ENOENT;
    FILE *file = fopen(path, "wb");
    if (!file) return 0;
    const int written = fprintf(file, "%s\n", game) > 0;
    return !fclose(file) && written;
}

/* A folder's files and folders into another one that exists. 1 when all were copied. */
static int copy_tree(const char *from, const char *to, int depth) {
    DIR *open = opendir(from);
    if (!open || depth > 16) {
        if (open) closedir(open);
        return 0;
    }
    int done = 1;
    for (struct dirent *entry; (entry = readdir(open));) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char source[LONG_PATH], target[LONG_PATH];
        struct stat s;
        if (snprintf(source, sizeof(source), "%s/%s", from, entry->d_name) >= (int)sizeof(source) ||
            snprintf(target, sizeof(target), "%s/%s", to, entry->d_name) >= (int)sizeof(target) || lstat(source, &s)) {
            done = 0;
        } else if (S_ISDIR(s.st_mode)) {
            if (mkdir(target, 0755) && errno != EEXIST) done = 0;
            else done &= copy_tree(source, target, depth + 1);
        } else if (S_ISREG(s.st_mode)) {
            FILE *in = fopen(source, "rb"), *out = in ? fopen(target, "wb") : NULL;
            char block[65536];
            size_t n;
            while (in && out && (n = fread(block, 1, sizeof(block), in)) > 0)
                if (fwrite(block, 1, n, out) != n) done = 0;
            if (!in || !out || ferror(in)) done = 0;
            if (in) fclose(in);
            if (out && fclose(out)) done = 0;
        }
    }
    closedir(open);
    return done;
}
/* Any file below folder. */
static int has_files(const char *folder, int depth) {
    DIR *open = opendir(folder);
    if (!open) return 0;
    int found = 0;
    for (struct dirent *entry; !found && (entry = readdir(open));) {
        if (!strcmp(entry->d_name, ".") || !strcmp(entry->d_name, "..")) continue;
        char path[LONG_PATH];
        struct stat s;
        if (snprintf(path, sizeof(path), "%s/%s", folder, entry->d_name) >= (int)sizeof(path) || lstat(path, &s)) continue;
        found = S_ISDIR(s.st_mode) ? depth < 16 && has_files(path, depth + 1) : 1;
    }
    closedir(open);
    return found;
}

/* ---- Logs ---- */

/* A new start keeps the last KEPT_LOGS sessions: kob_log.txt becomes kob_log.1.txt, 1 becomes 2... */
static void rotate_logs(void) {
    char from[LONG_PATH + 32], to[LONG_PATH + 32];
    for (int n = KEPT_LOGS - 1; n >= 0; --n) {
        if (n) snprintf(from, sizeof(from), "%s/logs/kob_log.%d.txt", dir, n);
        else snprintf(from, sizeof(from), "%s", log_path);
        snprintf(to, sizeof(to), "%s/logs/kob_log.%d.txt", dir, n + 1);
        rename(from, to);
    }
}
/* One line of the launcher's own in the log, after the local date and time. */
static char pending_notes[2048]; /* lines from before the session's log exists */
static void log_line(const char *text) {
    char stamp[32];
    const time_t now = time(NULL);
    struct tm local;
    localtime_r(&now, &local);
    strftime(stamp, sizeof(stamp), "%Y-%m-%d %H:%M:%S", &local);
    FILE *log = fopen(log_path, "ab");
    if (!log) return;
    fprintf(log, "Launcher: %s %s\n", stamp, text);
    fclose(log);
}
static void note_for_log(const char *text) {
    const size_t used = strlen(pending_notes);
    snprintf(pending_notes + used, sizeof(pending_notes) - used, "%s\n", text);
}

/* What an exit code means, in the player's words (128 + n: ended by signal n). */
static const char *describe(int code) {
    switch (code) {
    case 3:
    case 128 + SIGABRT: return "o programa abortou";
    case 21: return "o runtime parou o jogo";
    case 23: return "falha na parte gráfica (GPU)";
    case 126:
    case 127: return "falta uma biblioteca do sistema";
    case 128 + SIGSEGV:
    case 128 + SIGBUS: return "acesso inválido à memória";
    case 128 + SIGILL: return "uma instrução que este processador não tem";
    case 128 + SIGKILL: return "o sistema encerrou o jogo (pode ter faltado memória)";
    default: return "erro";
    }
}

/* ---- Pictures: PNG files (8 bits, not interlaced, as the PS4's) ---- */

static uint32_t mix(uint32_t under, uint32_t over, unsigned alpha) { /* alpha 0-255 */
    const unsigned rest = 255 - alpha;
    const unsigned r = ((under >> 16 & 255) * rest + (over >> 16 & 255) * alpha + 127) / 255;
    const unsigned g = ((under >> 8 & 255) * rest + (over >> 8 & 255) * alpha + 127) / 255;
    const unsigned b = ((under & 255) * rest + (over & 255) * alpha + 127) / 255;
    return RGB(r, g, b);
}
static uint32_t be32(const unsigned char *p) { return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3]; }
/* A PNG over the window's background; NULL when it cannot be read. */
static uint32_t *load_png(const char *path, int *width, int *height) {
    size_t size = 0;
    unsigned char *file = read_file(path, &size, 64u << 20);
    if (!file) return NULL;
    unsigned char *packed = malloc(size + 1), *raw = NULL, palette[256][4];
    uint32_t *image = NULL, w = 0, h = 0;
    size_t packed_size = 0;
    int channels = 0, indexed = 0;
    memset(palette, 0, sizeof(palette));
    for (int i = 0; i < 256; ++i) palette[i][3] = 255;
    if (packed && size > 8 && !memcmp(file, "\x89PNG\r\n\x1a\n", 8)) {
        for (size_t at = 8; at + 12 <= size;) {
            const uint32_t length = be32(file + at);
            const unsigned char *kind = file + at + 4, *body = file + at + 8;
            if (length > size - at - 12) break;
            if (!memcmp(kind, "IHDR", 4) && length >= 13) {
                static const signed char of_type[7] = {1, 0, 3, 1, 2, 0, 4};
                w = be32(body);
                h = be32(body + 4);
                indexed = body[9] == 3;
                channels = body[8] == 8 && body[9] < 7 && !body[12] ? of_type[body[9]] : 0;
            } else if (!memcmp(kind, "PLTE", 4)) {
                for (uint32_t i = 0; i < 256 && i * 3 + 3 <= length; ++i) memcpy(palette[i], body + i * 3, 3);
            } else if (!memcmp(kind, "tRNS", 4) && indexed) {
                for (uint32_t i = 0; i < 256 && i < length; ++i) palette[i][3] = body[i];
            } else if (!memcmp(kind, "IDAT", 4)) {
                memcpy(packed + packed_size, body, length);
                packed_size += length;
            } else if (!memcmp(kind, "IEND", 4)) {
                break;
            }
            at += 12 + (size_t)length;
        }
    }
    const size_t stride = (size_t)w * (size_t)channels, raw_size = (stride + 1) * h;
    if (channels && w && h && w <= 8192 && h <= 8192) raw = malloc(raw_size);
    if (raw && tinfl_decompress_mem_to_mem(raw, raw_size, packed, packed_size, TINFL_FLAG_PARSE_ZLIB_HEADER) == raw_size)
        image = malloc((size_t)w * h * sizeof(*image));
    const size_t step = (size_t)channels;
    for (uint32_t y = 0; image && y < h; ++y) {
        unsigned char *line = raw + y * (stride + 1) + 1, *up = y ? line - stride - 1 : NULL;
        const int filter = line[-1];
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= step ? line[i - step] : 0, b = up ? up[i] : 0, c = up && i >= step ? up[i - step] : 0;
            int guess = 0;
            if (filter == 1) guess = a;
            else if (filter == 2) guess = b;
            else if (filter == 3) guess = (a + b) / 2;
            else if (filter == 4) {
                const int p = a + b - c, pa = abs(p - a), pb = abs(p - b), pc = abs(p - c);
                guess = pa <= pb && pa <= pc ? a : pb <= pc ? b : c;
            }
            line[i] = (unsigned char)(line[i] + guess);
        }
        for (uint32_t x = 0; x < w; ++x) {
            const unsigned char *p = line + x * step;
            unsigned r = p[0], g = p[0], b = p[0], alpha = 255;
            if (indexed) r = palette[p[0]][0], g = palette[p[0]][1], b = palette[p[0]][2], alpha = palette[p[0]][3];
            else if (channels >= 3) g = p[1], b = p[2];
            if (channels == 2) alpha = p[1];
            if (channels == 4) alpha = p[3];
            image[(size_t)y * w + x] = mix(UI_BACKGROUND, RGB(r, g, b), alpha);
        }
    }
    free(raw);
    free(packed);
    free(file);
    if (image) {
        *width = (int)w;
        *height = (int)h;
    }
    return image;
}
/* One axis of a resize: how much each source position counts for a destination one (a triangle as
 * wide as the ratio when shrinking: every source pixel counts). */
static void resize_line(const float *from, int from_n, int from_step, float *to, int to_n, int to_step) {
    const double ratio = (double)from_n / to_n, reach = ratio > 1 ? ratio : 1;
    for (int i = 0; i < to_n; ++i) {
        const double center = (i + 0.5) * ratio - 0.5;
        const int first = (int)ceil(center - reach), last = (int)floor(center + reach);
        double sum[3] = {0, 0, 0}, total = 0;
        for (int s = first; s <= last; ++s) {
            const double weight = 1 - fabs(s - center) / reach;
            if (weight <= 0) continue;
            const float *p = from + (ptrdiff_t)(s < 0 ? 0 : s >= from_n ? from_n - 1 : s) * from_step;
            for (int c = 0; c < 3; ++c) sum[c] += weight * p[c];
            total += weight;
        }
        for (int c = 0; c < 3; ++c) to[(ptrdiff_t)i * to_step + c] = (float)(sum[c] / total);
    }
}
/* The picture's rectangle (x, y, w, h) at another size, in a new image. */
static uint32_t *resize(const uint32_t *image, int image_w, int x, int y, int w, int h, int to_w, int to_h) {
    if (w <= 0 || h <= 0 || to_w <= 0 || to_h <= 0) return NULL;
    float *line = malloc((size_t)w * 3 * sizeof(float)), *wide = malloc((size_t)to_w * (size_t)h * 3 * sizeof(float));
    float *column = malloc((size_t)to_h * 3 * sizeof(float));
    uint32_t *result = malloc((size_t)to_w * (size_t)to_h * sizeof(*result));
    if (line && wide && column && result) {
        for (int row = 0; row < h; ++row) {
            const uint32_t *from = image + (size_t)(y + row) * (size_t)image_w + x;
            for (int i = 0; i < w; ++i) {
                line[i * 3] = (float)(from[i] >> 16 & 255);
                line[i * 3 + 1] = (float)(from[i] >> 8 & 255);
                line[i * 3 + 2] = (float)(from[i] & 255);
            }
            resize_line(line, w, 3, wide + (size_t)row * (size_t)to_w * 3, to_w, 3);
        }
        for (int i = 0; i < to_w; ++i) {
            resize_line(wide + (size_t)i * 3, h, to_w * 3, column, to_h, 3);
            for (int row = 0; row < to_h; ++row) {
                const float *c = column + (size_t)row * 3;
                result[(size_t)row * (size_t)to_w + (size_t)i] =
                    RGB((uint32_t)(c[0] + 0.5f), (uint32_t)(c[1] + 0.5f), (uint32_t)(c[2] + 0.5f));
            }
        }
    } else {
        free(result);
        result = NULL;
    }
    free(line);
    free(wide);
    free(column);
    return result;
}
static struct {
    uint32_t *picture, *icon;
    int picture_w, picture_h, icon_w, icon_h;
} art;
/* The dump's sce_sys art: the background (pic1.png, else pic0.png) and icon0.png. */
static void load_art(void) {
    char path[LONG_PATH + 32];
    free(art.picture);
    free(art.icon);
    memset(&art, 0, sizeof(art));
    if (!info.found || info.wrong) return;
    static const char *const pictures[] = {"pic1.png", "pic0.png"};
    for (int i = 0; i < 2 && !art.picture; ++i) {
        snprintf(path, sizeof(path), "%s/sce_sys/%s", game, pictures[i]);
        art.picture = load_png(path, &art.picture_w, &art.picture_h);
    }
    snprintf(path, sizeof(path), "%s/sce_sys/icon0.png", game);
    art.icon = load_png(path, &art.icon_w, &art.icon_h);
}

/* ---- Drawing: into `frame`, copied to the window ---- */

typedef struct {
    int left, top, right, bottom;
} Rect;
static uint32_t *frame, *banner;
static int frame_w, frame_h, banner_w, banner_h;
/* What layout sizes are multiplied by (/96), and where the layout starts in the frame (a screen of
 * another shape has room around it). */
static int scale = 96, origin_x, origin_y;
static int S(int value) { return (value * scale + 48) / 96; }
static Rect scaled(const Rect *r) {
    const Rect result = {origin_x + S(r->left), origin_y + S(r->top), origin_x + S(r->right), origin_y + S(r->bottom)};
    return result;
}
static void put(int x, int y, uint32_t color, float cover) {
    if (x < 0 || y < 0 || x >= frame_w || y >= frame_h || cover <= 0) return;
    uint32_t *p = frame + (size_t)y * (size_t)frame_w + x;
    *p = cover >= 1 ? color : mix(*p, color, (unsigned)(cover * 255 + 0.5f));
}
static void fill(Rect r, uint32_t color) {
    for (int y = r.top < 0 ? 0 : r.top; y < r.bottom && y < frame_h; ++y)
        for (int x = r.left < 0 ? 0 : r.left; x < r.right && x < frame_w; ++x) frame[(size_t)y * (size_t)frame_w + x] = color;
}
static void shade(Rect r, uint32_t color, unsigned alpha) {
    for (int y = r.top < 0 ? 0 : r.top; y < r.bottom && y < frame_h; ++y)
        for (int x = r.left < 0 ? 0 : r.left; x < r.right && x < frame_w; ++x) {
            uint32_t *p = frame + (size_t)y * (size_t)frame_w + x;
            *p = mix(*p, color, alpha);
        }
}
/* How much of the pixel at (x, y) a rounded rectangle covers (0-1). */
static float round_cover(const Rect *r, float radius, int x, int y) {
    const float half_w = (float)(r->right - r->left) / 2, half_h = (float)(r->bottom - r->top) / 2;
    if (radius > half_w) radius = half_w;
    if (radius > half_h) radius = half_h;
    const float dx = fabsf((float)x + 0.5f - (float)(r->left + r->right) / 2) - (half_w - radius);
    const float dy = fabsf((float)y + 0.5f - (float)(r->top + r->bottom) / 2) - (half_h - radius);
    const float outside = dx > 0 && dy > 0 ? sqrtf(dx * dx + dy * dy) : dx > dy ? dx : dy;
    const float cover = radius - outside + 0.5f;
    return cover < 0 ? 0 : cover > 1 ? 1 : cover;
}
/* `round` is the corner's diameter, as in the Windows launcher's RoundRect. */
static void round_rect(Rect r, int round, uint32_t color, uint32_t border) {
    const Rect inner = {r.left + 1, r.top + 1, r.right - 1, r.bottom - 1};
    const float radius = (float)round / 2;
    for (int y = r.top; y < r.bottom; ++y)
        for (int x = r.left; x < r.right; ++x) {
            put(x, y, border, round_cover(&r, radius, x, y));
            if (color != border) put(x, y, color, round_cover(&inner, radius - 1, x, y));
        }
}
/* The keyboard and controller focus: a gold outline around r. */
static void focus_ring(Rect r, int round) {
    const int gap = S(4), thick = S(2) > 2 ? S(2) : 2;
    const Rect outer = {r.left - gap, r.top - gap, r.right + gap, r.bottom + gap};
    const Rect inner = {outer.left + thick, outer.top + thick, outer.right - thick, outer.bottom - thick};
    const float radius = (float)(round + S(8)) / 2;
    for (int y = outer.top; y < outer.bottom; ++y)
        for (int x = outer.left; x < outer.right; ++x)
            put(x, y, UI_ACCENT, round_cover(&outer, radius, x, y) - round_cover(&inner, radius - (float)thick, x, y));
}

/* Fonts: Selawik, Microsoft's open font with Segoe UI's measures (the Windows launcher's font);
 * packaging/linux/fonts, SIL Open Font License. */
#define EMBED(name, file)                                                                                             \
    __asm__(".pushsection .rodata\n.balign 16\n.globl " #name "\n" #name ":\n.incbin \"" FONT_DIR "/" file            \
            "\"\n.byte 0\n.popsection\n");                                                                            \
    extern const unsigned char name[]
EMBED(kob_font_regular, "selawk.ttf");
EMBED(kob_font_semibold, "selawksb.ttf");
EMBED(kob_font_bold, "selawkb.ttf");
typedef struct {
    int face, size; /* face: 0 regular, 1 semibold, 2 bold; size in pixels at 96 DPI */
} Font;
static const Font font_title = {1, 30}, font_subtitle = {1, 15}, font_label = {0, 14}, font_body = {0, 15};
static const Font font_small = {0, 13}, font_button = {1, 15}, font_play = {2, 22}, font_arrow = {0, 24};
static stbtt_fontinfo faces[3];
static int load_fonts(void) {
    static int loaded;
    if (!loaded)
        loaded = stbtt_InitFont(&faces[0], kob_font_regular, 0) && stbtt_InitFont(&faces[1], kob_font_semibold, 0) &&
                 stbtt_InitFont(&faces[2], kob_font_bold, 0);
    return loaded;
}
/* Windows' line: from the font's winAscent (2210) to its winDescent (514), of 2048. */
static int line_height(Font font) { return (S(font.size) * (2210 + 514) + 1024) / 2048; }
static int line_ascent(Font font) { return (S(font.size) * 2210 + 1024) / 2048; }
/* The next character of UTF-8 text (a bad byte is taken as it is). */
static int next_char(const char **at) {
    const unsigned char *p = (const unsigned char *)*at;
    int code = p[0], more = code >= 0xF0 ? 3 : code >= 0xE0 ? 2 : code >= 0xC0 ? 1 : 0;
    if (more) {
        int value = code & (0x3F >> more);
        for (int i = 1; i <= more; ++i) {
            if ((p[i] & 0xC0) != 0x80) {
                more = 0;
                break;
            }
            value = value << 6 | (p[i] & 0x3F);
        }
        if (more) code = value;
    }
    *at += 1 + more;
    return code;
}
static float text_width(Font font, const char *s, const char *end) {
    const float size = stbtt_ScaleForMappingEmToPixels(&faces[font.face], (float)S(font.size));
    float width = 0;
    for (int before = 0; s < end && *s;) {
        const int glyph = stbtt_FindGlyphIndex(&faces[font.face], next_char(&s));
        int advance, bearing;
        stbtt_GetGlyphHMetrics(&faces[font.face], glyph, &advance, &bearing);
        if (before) advance += stbtt_GetGlyphKernAdvance(&faces[font.face], before, glyph);
        width += (float)advance * size;
        before = glyph;
    }
    return width;
}
/* One line of text from x, its line box from y, inside `clip`. */
static void draw_line(const char *s, const char *end, float x, int y, Font font, uint32_t color, const Rect *clip) {
    static unsigned char glyph_pixels[256 * 256];
    const stbtt_fontinfo *face = &faces[font.face];
    const float size = stbtt_ScaleForMappingEmToPixels(face, (float)S(font.size));
    const int baseline = y + line_ascent(font);
    for (int before = 0; s < end && *s;) {
        const int glyph = stbtt_FindGlyphIndex(face, next_char(&s));
        int advance, bearing, x0, y0, x1, y1;
        stbtt_GetGlyphHMetrics(face, glyph, &advance, &bearing);
        if (before) x += (float)stbtt_GetGlyphKernAdvance(face, before, glyph) * size;
        const float whole = floorf(x), part = floorf((x - whole) * 4) / 4;
        stbtt_GetGlyphBitmapBoxSubpixel(face, glyph, size, size, part, 0, &x0, &y0, &x1, &y1);
        const int w = x1 - x0, h = y1 - y0;
        if (w > 0 && h > 0 && w <= 256 && h <= 256) {
            stbtt_MakeGlyphBitmapSubpixel(face, glyph_pixels, w, h, 256, size, size, part, 0, glyph);
            for (int row = 0; row < h; ++row)
                for (int column = 0; column < w; ++column) {
                    const int px = (int)whole + x0 + column, py = baseline + y0 + row;
                    if (px >= clip->left && px < clip->right && py >= clip->top && py < clip->bottom)
                        put(px, py, color, (float)glyph_pixels[row * 256 + column] / 255);
                }
        }
        x += (float)advance * size;
        before = glyph;
    }
}
enum { LEFT = 0, CENTER = 1, MIDDLE = 2, ELLIPSIS = 4, PATH_ELLIPSIS = 8 };
/* The start of s that fits in `width` with `after` following it; cut at a character. */
static const char *fitting(Font font, const char *s, float width) {
    const char *end = s;
    while (*end) {
        const char *next = end;
        next_char(&next);
        if (text_width(font, s, next) > width) break;
        end = next;
    }
    return end;
}
/* One line in r (Windows' DrawText with DT_SINGLELINE). */
static void text(const char *s, Rect r, Font font, uint32_t color, int format) {
    char cut[LONG_PATH + 8];
    const float room = (float)(r.right - r.left);
    if ((format & (ELLIPSIS | PATH_ELLIPSIS)) && text_width(font, s, s + strlen(s)) > room) {
        const float dots = text_width(font, "...", "..." + 3);
        /* A path keeps its last part: "/home/deck/Jo.../CUSA08054". */
        const char *tail = format & PATH_ELLIPSIS ? strrchr(s, '/') : NULL;
        if (tail && text_width(font, tail, tail + strlen(tail)) + dots > room) tail = NULL;
        const float tail_width = tail ? text_width(font, tail, tail + strlen(tail)) : 0;
        const char *end = fitting(font, s, room - dots - tail_width);
        if (tail && end > tail) end = tail;
        snprintf(cut, sizeof(cut), "%.*s...%s", (int)(end - s), s, tail ? tail : "");
        s = cut;
    }
    const char *end = s + strlen(s);
    float x = (float)r.left;
    if (format & CENTER) x += floorf((room - text_width(font, s, end)) / 2 + 0.5f);
    const int y = format & MIDDLE ? r.top + (r.bottom - r.top - line_height(font)) / 2 : r.top;
    draw_line(s, end, x, y, font, color, &r);
}
static void shadow_text(const char *s, Rect r, Font font, uint32_t color) {
    const int x = S(1) > 1 ? S(1) : 1, y = S(2) > 1 ? S(2) : 1;
    const Rect shadow = {r.left + x, r.top + y, r.right + x, r.bottom + y};
    text(s, shadow, font, RGB(0, 0, 0), MIDDLE | ELLIPSIS);
    text(s, r, font, color, MIDDLE | ELLIPSIS);
}
/* Text broken at spaces to r's width ('\n' starts a line); returns its height. */
static int wrapped_text(const char *s, Rect r, Font font, uint32_t color, int draw) {
    const float room = (float)(r.right - r.left);
    int y = r.top;
    while (*s) {
        const char *stop = s + strcspn(s, "\n"), *end = stop;
        if (text_width(font, s, stop) > room) {
            const char *limit = fitting(font, s, room);
            end = limit;
            while (end > s && *end != ' ') --end;
            if (end == s) end = limit > s ? limit : s + 1; /* one long word */
        }
        if (draw) draw_line(s, end, (float)r.left, y, font, color, &r);
        y += line_height(font);
        s = end;
        if (*s == '\n') ++s;
        else
            while (*s == ' ') ++s;
    }
    return y - r.top;
}

/* Fades `r` of the banner into the background: its alpha goes from `from` to `to` (0-255,
 * smoothly) downwards (vertical) or rightwards. */
static void fade(Rect r, int vertical, int from, int to) {
    const int steps = vertical ? r.bottom - r.top : r.right - r.left;
    for (int i = 0; i < steps; ++i) {
        const double t = steps > 1 ? (double)i / (steps - 1) : 1.0, smooth = t * t * (3 - 2 * t);
        const unsigned alpha = (unsigned)(from + (to - from) * smooth + 0.5);
        const Rect line = {vertical ? r.left : r.left + i, vertical ? r.top + i : r.top,
                           vertical ? r.right : r.left + i + 1, vertical ? r.top + i + 1 : r.bottom};
        shade(line, UI_BACKGROUND, alpha);
    }
}
/* The top of the window at the current scale: the game's art faded into the background, its icon,
 * its name and the port's author. Made again when the dump or the size changes. */
static void build_banner(void) {
    uint32_t *const window_frame = frame;
    const int window_h = frame_h;
    free(banner);
    banner = NULL;
    banner_w = frame_w;
    banner_h = origin_y + S(BANNER_H);
    if (banner_w <= 0 || banner_h <= 0 || !(banner = malloc((size_t)banner_w * (size_t)banner_h * sizeof(*banner)))) return;
    /* The drawing functions draw in `frame`. */
    frame = banner;
    frame_h = banner_h;
    const Rect all = {0, 0, banner_w, banner_h};
    fill(all, UI_BACKGROUND);
    if (art.picture) {
        /* Fills the width; the band shown is a little above the middle (faces, titles). */
        int source_w = art.picture_w, source_h = (int)((long long)art.picture_w * banner_h / banner_w);
        if (source_h > art.picture_h) {
            source_h = art.picture_h;
            source_w = (int)((long long)art.picture_h * banner_w / banner_h);
        }
        uint32_t *picture = resize(art.picture, art.picture_w, (art.picture_w - source_w) / 2,
                                   (art.picture_h - source_h) * 2 / 5, source_w, source_h, banner_w, banner_h);
        if (picture) memcpy(banner, picture, (size_t)banner_w * (size_t)banner_h * sizeof(*banner));
        free(picture);
        const Rect bottom = {0, banner_h * 3 / 10, banner_w, banner_h}, left = {0, 0, banner_w * 3 / 5, banner_h};
        fade(bottom, 1, 0, 255);
        fade(left, 0, 150, 0);
    } else {
        for (int y = 0; y < banner_h; ++y) {
            const Rect line = {0, y, banner_w, y + 1};
            fill(line, mix(RGB(52, 40, 26), UI_BACKGROUND, (unsigned)(y * 255 / banner_h)));
        }
    }
    int left = 32;
    if (art.icon) {
        const Rect icon = scaled(&(Rect){32, 232, 32 + 84, 232 + 84});
        const int w = icon.right - icon.left, h = icon.bottom - icon.top;
        fill((Rect){icon.left - 1, icon.top - 1, icon.right + 1, icon.bottom + 1}, UI_BORDER);
        uint32_t *small = resize(art.icon, art.icon_w, 0, 0, art.icon_w, art.icon_h, w, h);
        for (int y = 0; small && y < h && icon.top + y < banner_h; ++y)
            memcpy(banner + (size_t)(icon.top + y) * (size_t)banner_w + icon.left, small + (size_t)y * (size_t)w,
                   (size_t)w * sizeof(*small));
        free(small);
        left = 32 + 84 + 20;
    }
    shadow_text(info.found && !info.wrong && info.title[0] ? info.title : "Knights of Britannia",
                scaled(&(Rect){left, 236, CLIENT_W - 32, 278}), font_title, UI_TEXT);
    shadow_text("Port para PC por " AUTHOR, scaled(&(Rect){left, 280, CLIENT_W - 32, 304}), font_subtitle, UI_ACCENT);
    frame = window_frame;
    frame_h = window_h;
}

/* ---- Widgets ---- */

enum { W_PLAY, W_FOLDER, W_RESOLUTION, W_DISPLAY, W_FSR, W_PRELOAD, W_LOGS, W_QUIT, W_COUNT };
static const Rect layout[W_COUNT] = {
    [W_PLAY] = {640, 356, 928, 428},       [W_FOLDER] = {176, 356, 600, 392}, [W_RESOLUTION] = {176, 404, 600, 440},
    [W_DISPLAY] = {176, 452, 600, 488},    [W_FSR] = {24, 504, 600, 540},     [W_PRELOAD] = {24, 548, 600, 584},
    [W_LOGS] = {640, 504, 928, 540},       [W_QUIT] = {640, 548, 928, 584},
};
static const Rect status_area = {640, 438, 928, 500};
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
static int hover = -1, pressed = -1, focus = W_PLAY, focus_visible, dirty = 1;

static int is_choice(int id) { return id == W_RESOLUTION || id == W_DISPLAY; }
static uint32_t control_color(int id) {
    return pressed == id ? UI_CONTROL_PRESSED : hover == id ? UI_CONTROL_HOVER : UI_CONTROL;
}
static void paint_folder(void) {
    const Rect box = scaled(&layout[W_FOLDER]);
    const int active = hover == W_FOLDER || pressed == W_FOLDER;
    round_rect(box, S(10), control_color(W_FOLDER), UI_BORDER);
    const Rect button = {box.right - S(108), box.top + S(5), box.right - S(5), box.bottom - S(5)};
    const uint32_t color = pressed == W_FOLDER ? UI_ACCENT_PRESSED : active ? UI_ACCENT_HOVER : UI_CONTROL_PRESSED;
    round_rect(button, S(8), color, color);
    text("Escolher...", button, font_small, active ? UI_ACCENT_TEXT : UI_TEXT, MIDDLE | CENTER);
    const Rect path = {box.left + S(12), box.top, button.left - S(8), box.bottom};
    text(game[0] ? game : "Nenhuma pasta escolhida", path, font_small, game[0] ? UI_TEXT : UI_TEXT_DIM, MIDDLE | PATH_ELLIPSIS);
    if (focus == W_FOLDER && focus_visible) focus_ring(box, S(10));
}
static void paint_choice(int id, const char *value) {
    const Rect box = scaled(&layout[id]);
    const int active = hover == id || pressed == id;
    round_rect(box, S(10), control_color(id), UI_BORDER);
    const Rect left = {box.left, box.top, box.left + S(44), box.bottom - S(3)};
    const Rect right = {box.right - S(44), box.top, box.right, box.bottom - S(3)};
    text("\u2039", left, font_arrow, active ? UI_ACCENT : UI_TEXT_DIM, MIDDLE | CENTER);
    text("\u203A", right, font_arrow, active ? UI_ACCENT : UI_TEXT_DIM, MIDDLE | CENTER);
    text(value, box, font_body, UI_TEXT, MIDDLE | CENTER);
    if (focus == id && focus_visible) focus_ring(box, S(10));
}
static void paint_toggle(int id, const char *label, const char *hint, int on) {
    const Rect row = scaled(&layout[id]);
    if (hover == id || pressed == id) round_rect(row, S(10), control_color(id), control_color(id));
    const int middle = (row.top + row.bottom) / 2, knob = S(16);
    const Rect pill = {row.left + S(8), middle - S(11), row.left + S(8) + S(40), middle + S(11)};
    const uint32_t back = on ? UI_ACCENT : UI_SWITCH_OFF, front = on ? UI_ACCENT_TEXT : UI_TEXT;
    round_rect(pill, S(22), back, back);
    const int x = on ? pill.right - S(3) - knob : pill.left + S(3), y = middle - knob / 2;
    round_rect((Rect){x, y, x + knob, y + knob}, knob, front, front);
    Rect label_rect = {pill.right + S(12), row.top, row.right - S(8), row.bottom};
    text(label, label_rect, font_body, UI_TEXT, MIDDLE | ELLIPSIS);
    if (hint) {
        label_rect.left += (int)ceilf(text_width(font_body, label, label + strlen(label))) + S(10);
        text(hint, label_rect, font_small, UI_TEXT_DIM, MIDDLE | ELLIPSIS);
    }
    if (focus == id && focus_visible) focus_ring(row, S(10));
}
static void paint_button(int id, const char *label) {
    const Rect box = scaled(&layout[id]);
    round_rect(box, S(10), control_color(id), UI_BORDER);
    text(label, box, font_button, UI_TEXT, MIDDLE | CENTER);
    if (focus == id && focus_visible) focus_ring(box, S(10));
}
static int port_ready(void) { return probe_ready && (image_ready || can_prepare); }
static void paint_play(void) {
    const Rect box = scaled(&layout[W_PLAY]);
    const int enabled = port_ready() && busy == IDLE;
    const char *label = busy == OPENING ? "ABRINDO..." : busy == PREPARING ? "PREPARANDO..."
                        : !info.found || info.wrong ? "ESCOLHER O JOGO" : "JOGAR";
    const uint32_t color = !enabled ? UI_DISABLED
                           : pressed == W_PLAY ? UI_ACCENT_PRESSED
                           : hover == W_PLAY   ? UI_ACCENT_HOVER
                                               : UI_ACCENT;
    round_rect(box, S(14), color, color);
    text(label, box, font_play, enabled ? UI_ACCENT_TEXT : UI_TEXT_DIM, MIDDLE | CENTER);
    if (focus == W_PLAY && focus_visible) focus_ring(box, S(14));
}
/* Under JOGAR: what is ready or wrong, then the dump's TITLE_ID. */
static void paint_status(void) {
    char line[512], detail[128] = "";
    uint32_t color = UI_GOOD;
    if (!port_ready()) {
        strcpy(line, "Faltam arquivos do port (bin/ ou data/). Extraia o pacote de novo.");
        color = UI_BAD;
    } else if (busy == OPENING) {
        strcpy(line, "Abrindo o jogo...");
        color = UI_ACCENT;
    } else if (busy == PREPARING) {
        strcpy(line, "Preparando o jogo a partir do seu dump (só na primeira vez)...");
        color = UI_ACCENT;
    } else if (!info.found) {
        strcpy(line, game[0] ? "O eboot.bin não está na pasta escolhida. Escolha a CUSA08054 do seu dump."
                             : "Escolha a pasta do jogo: a CUSA08054 do seu dump.");
        color = UI_WARN;
    } else if (info.wrong) {
        snprintf(line, sizeof(line), "Esta pasta é de outro jogo (%s). Escolha a CUSA08054.", info.id);
        color = UI_BAD;
    } else if (last_code) {
        snprintf(line, sizeof(line), "A última sessão fechou com um erro (código %d). Veja os logs.", last_code);
        color = UI_BAD;
    } else if (ini_error) {
        strcpy(line, "Não foi possível gravar o tlg.ini.");
        color = UI_BAD;
    } else if (info.other_build && image_ready) {
        strcpy(line, "Este eboot.bin não é o usado na montagem desta pasta: o jogo pode não abrir.");
        color = UI_WARN;
    } else {
        strcpy(line, "Pronto para jogar.");
    }
    if (info.found && !info.wrong) strcpy(detail, info.verified ? GAME_ID " · eboot.bin conferido" : GAME_ID);
    const Rect area = scaled(&status_area);
    const int height = wrapped_text(line, area, font_small, color, 1);
    const Rect below = {area.left, area.top + height + S(2), area.right, area.bottom};
    if (detail[0]) text(detail, below, font_small, UI_TEXT_DIM, ELLIPSIS);
}
static void paint_main(void) {
    fill((Rect){0, 0, frame_w, frame_h}, UI_BACKGROUND);
    if (banner && banner_w == frame_w && banner_h <= frame_h)
        memcpy(frame, banner, (size_t)banner_w * (size_t)banner_h * sizeof(*frame));
    static const char *const labels[] = {"Jogo", "Resolução", "Exibição"};
    static const int rows[] = {W_FOLDER, W_RESOLUTION, W_DISPLAY};
    for (int i = 0; i < 3; ++i) {
        const Rect *row = &layout[rows[i]];
        text(labels[i], scaled(&(Rect){32, row->top, 168, row->bottom}), font_label, UI_TEXT_DIM, MIDDLE);
    }
    paint_folder();
    paint_choice(W_RESOLUTION, resolution_names[resolution]);
    paint_choice(W_DISPLAY, display_names[display]);
    paint_toggle(W_FSR, "Ampliar com AMD FSR 1", "só tem efeito com resolução menor que a da janela", fsr1);
    paint_toggle(W_PRELOAD, "Carregar o cache de shaders antes de jogar", NULL, preload);
    paint_play();
    paint_status();
    paint_button(W_LOGS, "Abrir a pasta dos logs");
    paint_button(W_QUIT, "Sair");
}
static int inside(const Rect *r, int x, int y) { return x >= r->left && x < r->right && y >= r->top && y < r->bottom; }
static int hit(int x, int y) {
    for (int i = 0; i < W_COUNT; ++i) {
        const Rect r = scaled(&layout[i]);
        if (inside(&r, x, y)) return i;
    }
    return -1;
}

/* ---- The window ---- */

/* The frame for the window's size: the layout as large as fits, centered. */
static void fit_frame(void) {
    int w = 0, h = 0;
    if (!window || !SDL_GetWindowSizeInPixels(window, &w, &h) || w <= 0 || h <= 0) return;
    if (frame && w == frame_w && h == frame_h) return;
    uint32_t *next = malloc((size_t)w * (size_t)h * sizeof(*next));
    if (!next) return;
    free(frame);
    frame = next;
    frame_w = w;
    frame_h = h;
    scale = w * 96 / CLIENT_W < h * 96 / CLIENT_H ? w * 96 / CLIENT_W : h * 96 / CLIENT_H;
    if (scale < 48) scale = 48;
    origin_x = w > S(CLIENT_W) ? (w - S(CLIENT_W)) / 2 : 0;
    origin_y = h > S(CLIENT_H) ? (h - S(CLIENT_H)) / 2 : 0;
    build_banner();
    dirty = 1;
}
static void show_frame(void) {
    SDL_Surface *screen = window ? SDL_GetWindowSurface(window) : NULL;
    if (!screen || !frame) return;
    SDL_Surface *image = SDL_CreateSurfaceFrom(frame_w, frame_h, SDL_PIXELFORMAT_XRGB8888, frame, frame_w * 4);
    if (!image) return;
    SDL_BlitSurface(image, NULL, screen, NULL);
    SDL_DestroySurface(image);
    SDL_UpdateWindowSurface(window);
}
static void set_window_icon(void) {
    if (!window || !art.icon) return;
    uint32_t *small = resize(art.icon, art.icon_w, 0, 0, art.icon_w, art.icon_h, 128, 128);
    SDL_Surface *image = small ? SDL_CreateSurfaceFrom(128, 128, SDL_PIXELFORMAT_XRGB8888, small, 128 * 4) : NULL;
    if (image) SDL_SetWindowIcon(window, image);
    SDL_DestroySurface(image);
    free(small);
}
/* data/window_icon.bmp, the game window's icon, from the dump's when the package has none. */
static void make_game_icon(void) {
    char path[LONG_PATH];
    if (exists(in_dir(path, "data/window_icon.bmp"))) return;
    if (!art.icon) load_art();
    uint32_t *small = art.icon ? resize(art.icon, art.icon_w, 0, 0, art.icon_w, art.icon_h, 64, 64) : NULL;
    SDL_Surface *image = small ? SDL_CreateSurfaceFrom(64, 64, SDL_PIXELFORMAT_XRGB8888, small, 64 * 4) : NULL;
    if (image && !SDL_SaveBMP(image, path)) unlink(path);
    SDL_DestroySurface(image);
    free(small);
}
static int open_window(void) {
    if (window) return 1;
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    /* A plain window surface: no GPU device open next to the game's. */
    SDL_SetHint(SDL_HINT_FRAMEBUFFER_ACCELERATION, "0");
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
    SDL_SetHint(SDL_HINT_VIDEO_ALLOW_SCREENSAVER, "1");
    SDL_SetAppMetadata(TITLE, "1.0", APP_ID);
    if (!load_fonts() || !SDL_Init(SDL_INIT_VIDEO)) return 0;
    SDL_InitSubSystem(SDL_INIT_GAMEPAD);
    const SDL_DisplayID screen = SDL_GetPrimaryDisplay();
    float density = SDL_GetDisplayContentScale(screen);
    if (!(density >= 0.5f && density <= 4)) density = 1;
    int w = (int)(CLIENT_W * density), h = (int)(CLIENT_H * density);
    SDL_Rect room;
    if (game_mode) {
        /* The whole screen: as a full-screen window, and already of that size without one. */
        if (SDL_GetDisplayBounds(screen, &room) && room.w > 0 && room.h > 0) w = room.w, h = room.h;
    } else if (SDL_GetDisplayUsableBounds(screen, &room) && room.w > 0 && room.h > 0 && (w > room.w || h > room.h - 40)) {
        /* 40: a title bar. The same shape, smaller, when the screen has no room for it. */
        const double fit = SDL_min((double)room.w / w, (double)(room.h - 40) / h);
        w = (int)(w * fit);
        h = (int)(h * fit);
    }
    window = SDL_CreateWindow(TITLE, w, h, SDL_WINDOW_HIDDEN | (game_mode ? SDL_WINDOW_FULLSCREEN | SDL_WINDOW_BORDERLESS : 0));
    if (!window) {
        SDL_Quit();
        return 0;
    }
    load_art();
    set_window_icon();
    SDL_ShowWindow(window);
    SDL_SyncWindow(window);
    SDL_RaiseWindow(window);
    free(frame);
    frame = NULL;
    hover = pressed = -1;
    fit_frame();
    dirty = 1;
    return 1;
}

/* ---- Input: SDL events and every controller, as one kind of action ---- */

typedef enum { NOTHING, UP, DOWN, GO_LEFT, GO_RIGHT, TAB, BACK_TAB, ACCEPT, CANCEL, START, POINT, PRESS, RELEASE, WHEEL, CLOSE } Action;
typedef struct {
    Action action;
    int x, y; /* POINT, PRESS, RELEASE: in the frame (-1 when the pointer left); WHEEL: y rows */
    int pad;  /* from a controller */
} Input;
enum { PAD_UP = 1, PAD_DOWN = 2, PAD_LEFT = 4, PAD_RIGHT = 8, PAD_ACCEPT = 16, PAD_CANCEL = 32, PAD_START = 64 };
#define PADS 8
static struct {
    SDL_JoystickID ids[PADS];
    SDL_Gamepad *pads[PADS];
    unsigned held, fire;
    int primed;
    uint64_t repeat_at, next_look;
} pads;
/* Every controller, 30 times a second. A held direction repeats after 400 ms, every 120 ms. */
static void look_at_pads(uint64_t now) {
    int count = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&count);
    for (int i = 0; ids && i < count; ++i) {
        int known = 0, slot = -1;
        for (int p = 0; p < PADS; ++p) {
            if (pads.pads[p] && pads.ids[p] == ids[i]) known = 1;
            if (!pads.pads[p] && slot < 0) slot = p;
        }
        if (!known && slot >= 0 && (pads.pads[slot] = SDL_OpenGamepad(ids[i]))) pads.ids[slot] = ids[i];
    }
    SDL_free(ids);
    unsigned held = 0;
    for (int p = 0; p < PADS; ++p) {
        SDL_Gamepad *pad = pads.pads[p];
        if (!pad) continue;
        if (!SDL_GamepadConnected(pad)) {
            SDL_CloseGamepad(pad);
            pads.pads[p] = NULL;
            continue;
        }
        const int x = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTX), y = SDL_GetGamepadAxis(pad, SDL_GAMEPAD_AXIS_LEFTY);
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_UP) || y < -20000) held |= PAD_UP;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_DOWN) || y > 20000) held |= PAD_DOWN;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_LEFT) || x < -20000) held |= PAD_LEFT;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_DPAD_RIGHT) || x > 20000) held |= PAD_RIGHT;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_SOUTH)) held |= PAD_ACCEPT;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_EAST)) held |= PAD_CANCEL;
        if (SDL_GetGamepadButton(pad, SDL_GAMEPAD_BUTTON_START)) held |= PAD_START;
    }
    const unsigned directions = PAD_UP | PAD_DOWN | PAD_LEFT | PAD_RIGHT;
    unsigned fire = held & ~pads.held;
    if (held & directions) {
        if (fire & directions) pads.repeat_at = now + 400;
        else if (now >= pads.repeat_at) {
            fire |= held & directions;
            pads.repeat_at = now + 120;
        }
    }
    pads.held = held;
    /* The first look only learns what is already held (the button that ended the game). Outside
     * Game Mode, where Steam sends the controllers to one game, another window may be in use. */
    if (pads.primed && (game_mode || (SDL_GetWindowFlags(window) & SDL_WINDOW_INPUT_FOCUS))) pads.fire |= fire;
    pads.primed = 1;
}
static void close_window(void) {
    for (int p = 0; p < PADS; ++p)
        if (pads.pads[p]) SDL_CloseGamepad(pads.pads[p]);
    memset(&pads, 0, sizeof(pads));
    if (window) SDL_DestroyWindow(window);
    window = NULL;
    free(frame);
    free(banner);
    frame = banner = NULL;
    frame_w = frame_h = 0;
    SDL_Quit();
}
/* The next action within `wait` ms; NOTHING when there is none. */
static Input next_input(int wait) {
    const uint64_t until = SDL_GetTicks() + (uint64_t)wait;
    for (;;) {
        Input in = {NOTHING, -1, -1, 0};
        static const struct {
            unsigned pad;
            Action action;
        } of_pad[] = {{PAD_START, START}, {PAD_UP, UP}, {PAD_DOWN, DOWN}, {PAD_LEFT, GO_LEFT}, {PAD_RIGHT, GO_RIGHT},
                      {PAD_ACCEPT, ACCEPT}, {PAD_CANCEL, CANCEL}};
        for (size_t i = 0; i < sizeof(of_pad) / sizeof(*of_pad); ++i)
            if (pads.fire & of_pad[i].pad) {
                pads.fire &= ~of_pad[i].pad;
                in.action = of_pad[i].action;
                in.pad = 1;
                return in;
            }
        if (stop_signal) {
            in.action = CLOSE;
            return in;
        }
        if (raise_window) {
            raise_window = 0;
            SDL_RestoreWindow(window);
            SDL_RaiseWindow(window);
        }
        const uint64_t now = SDL_GetTicks();
        if (now >= pads.next_look) {
            pads.next_look = now + 33;
            look_at_pads(now);
            continue;
        }
        if (now >= until) return in;
        SDL_Event e;
        if (!SDL_WaitEventTimeout(&e, (int)SDL_min(until - now, pads.next_look - now))) continue;
        const float density = SDL_GetWindowPixelDensity(window) > 0 ? SDL_GetWindowPixelDensity(window) : 1;
        switch (e.type) {
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED: in.action = CLOSE; return in;
        case SDL_EVENT_WINDOW_EXPOSED: dirty = 1; return in;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED: fit_frame(); return in;
        case SDL_EVENT_MOUSE_MOTION:
            in = (Input){POINT, (int)(e.motion.x * density), (int)(e.motion.y * density), 0};
            return in;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE: in.action = POINT; return in;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (e.button.button != SDL_BUTTON_LEFT) break;
            in = (Input){e.button.down ? PRESS : RELEASE, (int)(e.button.x * density), (int)(e.button.y * density), 0};
            return in;
        case SDL_EVENT_MOUSE_WHEEL: in = (Input){WHEEL, 0, e.wheel.y > 0 ? -1 : 1, 0}; return in;
        case SDL_EVENT_KEY_DOWN:
            switch (e.key.key) {
            case SDLK_UP: in.action = UP; break;
            case SDLK_DOWN: in.action = DOWN; break;
            case SDLK_LEFT: in.action = GO_LEFT; break;
            case SDLK_RIGHT: in.action = GO_RIGHT; break;
            case SDLK_TAB: in.action = e.key.mod & SDL_KMOD_SHIFT ? BACK_TAB : TAB; break;
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            case SDLK_SPACE: in.action = e.key.repeat ? NOTHING : ACCEPT; break;
            case SDLK_ESCAPE: in.action = e.key.repeat ? NOTHING : CANCEL; break;
            default: break;
            }
            if (in.action != NOTHING) return in;
            break;
        default: break;
        }
    }
}
static void set_cursor(int hand) {
    static SDL_Cursor *cursors[2];
    static int shown = -1, for_window;
    /* SDL_Quit frees them: made again for each opening of the window. */
    if (for_window != (int)SDL_GetWindowID(window)) {
        for_window = (int)SDL_GetWindowID(window);
        cursors[0] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_DEFAULT);
        cursors[1] = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_POINTER);
        shown = -1;
    }
    if (shown != hand && cursors[hand]) SDL_SetCursor(cursors[hand]);
    shown = hand;
}

/* ---- Messages and the folder list, inside the window ---- */

/* A panel over the window, w x h in layout units. */
static Rect paint_panel(int w, int h) {
    paint_main();
    shade((Rect){0, 0, frame_w, frame_h}, RGB(0, 0, 0), 150);
    const Rect panel = scaled(&(Rect){(CLIENT_W - w) / 2, (CLIENT_H - h) / 2, (CLIENT_W + w) / 2, (CLIENT_H + h) / 2});
    round_rect(panel, S(20), RGB(22, 25, 33), UI_BORDER);
    return panel;
}
/* A message with one or two buttons (the first one has the focus); returns the button chosen, or
 * `closed` for Esc and B. */
static int message(const char *body, const char *first, const char *second, int closed) {
    const int opened_here = !window;
    if (!open_window()) {
        fprintf(stderr, "%s\n", body);
        return closed;
    }
    int chosen = 0, over = -1, down = -1, result = -1;
    const int count = second ? 2 : 1, old_focus = focus_visible;
    focus_visible = 0;
    hover = pressed = -1;
    dirty = 1;
    while (result < 0) {
        const Rect measure = scaled(&(Rect){0, 0, 640 - 64, 0});
        const int text_h = wrapped_text(body, measure, font_body, UI_TEXT, 0) * 96 / scale + 1;
        const int panel_h = SDL_min(28 + 34 + text_h + 24 + 40 + 24, 580);
        Rect button[2];
        for (int i = 0; i < count; ++i) {
            const int right = (CLIENT_W + 640) / 2 - 32 - (count - 1 - i) * 212;
            button[i] = scaled(&(Rect){right - 200, (CLIENT_H + panel_h) / 2 - 24 - 40, right, (CLIENT_H + panel_h) / 2 - 24});
        }
        if (dirty) {
            dirty = 0;
            const Rect panel = paint_panel(640, panel_h);
            const Rect head = {panel.left + S(32), panel.top + S(22), panel.right - S(32), panel.top + S(22) + S(30)};
            text(TITLE, head, font_button, UI_ACCENT, MIDDLE | ELLIPSIS);
            const Rect area = {head.left, panel.top + S(28 + 34), head.right, button[0].top - S(10)};
            wrapped_text(body, area, font_body, UI_TEXT, 1);
            for (int i = 0; i < count; ++i) {
                const int hot = down == i || over == i;
                const uint32_t color = down == i ? UI_ACCENT_PRESSED : hot ? UI_ACCENT_HOVER : i ? UI_CONTROL_PRESSED : UI_ACCENT;
                round_rect(button[i], S(10), color, color);
                text(i ? second : first, button[i], font_button, hot || !i ? UI_ACCENT_TEXT : UI_TEXT, MIDDLE | CENTER);
                if (chosen == i) focus_ring(button[i], S(10));
            }
            show_frame();
        }
        const Input in = next_input(500);
        int at = -1;
        for (int i = 0; i < count; ++i)
            if (inside(&button[i], in.x, in.y)) at = i;
        switch (in.action) {
        case CLOSE:
        case CANCEL: result = closed; break;
        case ACCEPT:
        case START: result = chosen; break;
        case UP:
        case GO_LEFT: chosen = 0; dirty = 1; break;
        case DOWN:
        case GO_RIGHT: chosen = count - 1; dirty = 1; break;
        case TAB:
        case BACK_TAB: chosen = (chosen + 1) % count; dirty = 1; break;
        case POINT:
            set_cursor(at >= 0);
            if (at != over) over = at, dirty = 1;
            break;
        case PRESS: down = at; dirty = 1; break;
        case RELEASE:
            if (down >= 0 && down == at) result = at;
            down = -1;
            dirty = 1;
            break;
        default: break;
        }
    }
    focus_visible = old_focus;
    dirty = 1;
    if (opened_here && (play_only || busy != IDLE)) close_window();
    return result;
}
static void notice(const char *body) { message(body, "OK", NULL, 0); }

/* "Escolher...": folders in a list, for the mouse, the touch screen, the keyboard and controllers.
 * A folder that holds a game is marked and chosen at once. */
typedef struct {
    char name[256], path[LONG_PATH];
    int game; /* 1 this port's, 2 another one's */
} Entry;
static Entry *entries;
static int entry_count, entry_room;
static void add_entry(const char *name, const char *path, int mark) {
    if (entry_count == entry_room) {
        const int room = entry_room ? entry_room * 2 : 64;
        Entry *more = realloc(entries, (size_t)room * sizeof(*more));
        if (!more) return;
        entries = more;
        entry_room = room;
    }
    Entry *e = &entries[entry_count++];
    snprintf(e->name, sizeof(e->name), "%s", name);
    snprintf(e->path, sizeof(e->path), "%s", path);
    e->game = 0;
    if (mark && has_eboot(path)) {
        char id[32];
        e->game = !sfo_read(path, "TITLE_ID", id, sizeof(id)) || !strcmp(id, GAME_ID) ? 1 : 2;
    }
}
static int by_name(const void *a, const void *b) {
    const Entry *x = a, *y = b;
    if ((x->game == 1) != (y->game == 1)) return x->game == 1 ? -1 : 1;
    const int order = strcasecmp(x->name, y->name);
    return order ? order : strcmp(x->name, y->name);
}
static int add_found(const char *folder) {
    add_entry(folder, folder, 1);
    return 0; /* all of them */
}
/* The start of the list: the dumps found, the home folder, SD cards and USB drives. */
static void list_places(void) {
    entry_count = 0;
    search_games(add_found);
    const char *home = getenv("HOME");
    if (home) add_entry("Pasta pessoal", home, 0);
    static const char *const drives[] = {"/run/media/*", "/run/media/*/*"};
    for (size_t i = 0; i < sizeof(drives) / sizeof(*drives); ++i) {
        glob_t found;
        if (glob(drives[i], GLOB_ONLYDIR, NULL, &found)) continue;
        for (size_t p = 0; p < found.gl_pathc; ++p) {
            /* A mounted drive is on another device than the folder it is in. */
            struct stat s, parent;
            char above[LONG_PATH + 8], name[256];
            snprintf(above, sizeof(above), "%s/..", found.gl_pathv[p]);
            if (stat(found.gl_pathv[p], &s) || stat(above, &parent) || s.st_dev == parent.st_dev) continue;
            snprintf(name, sizeof(name), "Cartão SD ou USB: %s", strrchr(found.gl_pathv[p], '/') + 1);
            add_entry(name, found.gl_pathv[p], 0);
        }
        globfree(&found);
    }
    char above[LONG_PATH + 8], real[PATH_MAX];
    snprintf(above, sizeof(above), "%s/..", dir);
    if (realpath(above, real)) add_entry("Ao lado do launcher", real, 0);
    add_entry("Todas as pastas", "/", 0);
}
static void list_folder(const char *folder) {
    entry_count = 0;
    DIR *open = opendir(folder);
    for (struct dirent *item; open && (item = readdir(open));) {
        char path[LONG_PATH];
        struct stat s;
        if (item->d_name[0] == '.') continue;
        if (snprintf(path, sizeof(path), "%s/%s", strcmp(folder, "/") ? folder : "", item->d_name) >= (int)sizeof(path)) continue;
        if (stat(path, &s) || !S_ISDIR(s.st_mode)) continue;
        add_entry(item->d_name, path, 1);
    }
    if (open) closedir(open);
    if (entry_count) qsort(entries, (size_t)entry_count, sizeof(*entries), by_name);
}
#define ROWS 9
/* The folder chosen, into out; 0 when it was closed. */
static int pick_folder(char *out) {
    char at[LONG_PATH] = ""; /* empty: the places */
    int chosen = 0, top = 0, over = -1, down = -1, drag_from = 0, dragged = 0, over_cancel = 0, result = -1;
    list_places();
    focus_visible = 0;
    hover = pressed = -1;
    dirty = 1;
    while (result < 0) {
        const Rect list = {120, 128, 840, 128 + ROWS * 40}, cancel = scaled(&(Rect){640, 510, 840, 550});
        if (chosen >= entry_count) chosen = entry_count ? entry_count - 1 : 0;
        if (top > entry_count - ROWS) top = entry_count - ROWS;
        if (top < 0) top = 0;
        if (dirty) {
            dirty = 0;
            paint_panel(784, 536);
            text("Escolha a pasta do jogo (CUSA08054)", scaled(&(Rect){120, 48, 840, 82}), font_subtitle, UI_ACCENT, MIDDLE);
            text(at[0] ? at : "Onde está o jogo?", scaled(&(Rect){120, 82, 840, 112}), font_small, UI_TEXT_DIM,
                 MIDDLE | PATH_ELLIPSIS);
            for (int i = 0; i < ROWS && top + i < entry_count; ++i) {
                const Entry *e = &entries[top + i];
                const Rect row = scaled(&(Rect){list.left, list.top + i * 40, list.right, list.top + i * 40 + 36});
                const int index = top + i;
                if (index == chosen || index == over)
                    round_rect(row, S(10), index == chosen ? UI_CONTROL_HOVER : UI_CONTROL, index == chosen ? UI_ACCENT : UI_BORDER);
                /* A folder: a tab and a body. */
                const int x = row.left + S(14), y = (row.top + row.bottom) / 2 - S(8);
                const uint32_t color = e->game == 1 ? UI_ACCENT : UI_TEXT_DIM;
                round_rect((Rect){x, y, x + S(10), y + S(8)}, S(4), color, color);
                round_rect((Rect){x, y + S(3), x + S(22), y + S(17)}, S(4), color, color);
                Rect name = {x + S(34), row.top, row.right - S(14), row.bottom};
                if (e->game) {
                    const char *mark = e->game == 1 ? "é este o jogo" : "outro jogo";
                    const int width = (int)ceilf(text_width(font_small, mark, mark + strlen(mark)));
                    text(mark, (Rect){name.right - width, name.top, name.right + 1, name.bottom}, font_small, color, MIDDLE);
                    name.right -= width + S(12);
                }
                text(e->name, name, font_body, UI_TEXT, MIDDLE | (e->name[0] == '/' ? PATH_ELLIPSIS : ELLIPSIS));
            }
            if (!entry_count)
                text("Não há pastas aqui.", scaled(&(Rect){134, list.top, 840, list.top + 36}), font_body, UI_TEXT_DIM, MIDDLE);
            if (entry_count > ROWS) { /* how far down the list is */
                const Rect bar = scaled(&(Rect){850, list.top, 854, list.top + ROWS * 40 - 4});
                const int height = bar.bottom - bar.top;
                round_rect(bar, S(4), UI_CONTROL, UI_CONTROL);
                round_rect((Rect){bar.left, bar.top + height * top / entry_count, bar.right,
                                  bar.top + height * (top + ROWS) / entry_count}, S(4), UI_SWITCH_OFF, UI_SWITCH_OFF);
            }
            text(at[0] ? "Enter ou A: abrir    Esc ou B: pasta acima" : "Enter ou A: abrir    Esc ou B: cancelar",
                 scaled(&(Rect){120, 510, 620, 550}), font_small, UI_TEXT_DIM, MIDDLE);
            round_rect(cancel, S(10), over_cancel ? UI_CONTROL_HOVER : UI_CONTROL, UI_BORDER);
            text("Cancelar", cancel, font_button, UI_TEXT, MIDDLE | CENTER);
            show_frame();
        }
        const Input in = next_input(500);
        int open = 0, up = 0, row = -1;
        for (int i = 0; i < ROWS && top + i < entry_count; ++i) {
            const Rect r = scaled(&(Rect){list.left, list.top + i * 40, list.right, list.top + i * 40 + 40});
            if (inside(&r, in.x, in.y)) row = top + i;
        }
        switch (in.action) {
        case CLOSE: result = 0; break;
        case CANCEL: up = 1; break;
        case GO_LEFT: up = at[0] != 0; break;
        case ACCEPT:
        case START:
        case GO_RIGHT: open = 1; break;
        case UP:
        case BACK_TAB:
        case DOWN:
        case TAB:
            chosen += in.action == UP || in.action == BACK_TAB ? -1 : 1;
            if (chosen < 0) chosen = 0;
            if (chosen >= entry_count) chosen = entry_count ? entry_count - 1 : 0;
            if (chosen < top) top = chosen;
            if (chosen >= top + ROWS) top = chosen - ROWS + 1;
            dirty = 1;
            break;
        case WHEEL: top += in.y * 3; dirty = 1; break;
        case POINT:
            if (down >= 0 && in.y >= 0 && abs(in.y - drag_from) >= S(40)) { /* a finger drags the list */
                const int rows = (drag_from - in.y) / S(40);
                top += rows;
                drag_from -= rows * S(40);
                dragged = 1;
                dirty = 1;
            }
            if (over != row || over_cancel != inside(&cancel, in.x, in.y)) dirty = 1;
            over = row;
            over_cancel = inside(&cancel, in.x, in.y);
            set_cursor(row >= 0 || over_cancel);
            break;
        case PRESS:
            down = row;
            drag_from = in.y;
            dragged = 0;
            break;
        case RELEASE:
            if (inside(&cancel, in.x, in.y) && down < 0) result = 0;
            else if (down >= 0 && row == down && !dragged) {
                chosen = row;
                open = 1;
            }
            down = -1;
            dirty = 1;
            break;
        default: break;
        }
        if (open && entry_count) {
            const Entry *e = &entries[chosen];
            if (e->game) {
                snprintf(out, LONG_PATH, "%s", e->path);
                result = 1;
            } else {
                snprintf(at, sizeof(at), "%s", e->path);
                list_folder(at);
                chosen = top = 0;
                over = -1;
                dirty = 1;
            }
        } else if (up && !at[0]) {
            result = 0;
        } else if (up) {
            char left[LONG_PATH];
            snprintf(left, sizeof(left), "%s", at);
            char *slash = strrchr(at, '/');
            if (!strcmp(at, "/")) at[0] = 0;
            else if (slash == at) at[1] = 0;
            else if (slash) *slash = 0;
            /* Above the home folder and the drives are the places again. */
            const char *home = getenv("HOME");
            if ((home && !strcmp(left, home)) || !strncmp(at, "/run", 4)) at[0] = 0;
            if (at[0]) list_folder(at);
            else list_places();
            chosen = top = 0;
            for (int i = 0; i < entry_count; ++i)
                if (!strcmp(entries[i].path, left)) chosen = i;
            if (chosen >= ROWS) top = chosen - ROWS / 2;
            over = -1;
            dirty = 1;
        }
    }
    dirty = 1;
    return result;
}

/* ---- The game ---- */

/* This environment without the libraries of this folder and of Steam, for the system's programs
 * (python3, xdg-open); to be freed. Made before the fork: the child only calls what it safely can. */
static char **system_environment(void) {
    size_t count = 0, kept = 0;
    while (environ[count]) ++count;
    char **result = calloc(count + 1, sizeof(*result));
    for (size_t i = 0; result && i < count; ++i)
        if (strncmp(environ[i], "LD_LIBRARY_PATH=", 16) && strncmp(environ[i], "LD_PRELOAD=", 11)) result[kept++] = environ[i];
    return result;
}
/* The child of a fork, before its program: only the standard files, its signals as new, and an end
 * with this launcher's (a launcher killed with -9 leaves no game behind). */
static void child_setup(int output) {
    const int input = open("/dev/null", O_RDONLY);
    if (input >= 0) dup2(input, 0);
    if (output >= 0) {
        dup2(output, 1);
        dup2(output, 2);
    }
    for (int file = 3; file < 1024; ++file) close(file);
    static const int signals[] = {SIGTERM, SIGINT, SIGHUP, SIGUSR1, SIGPIPE, SIGCHLD};
    for (size_t i = 0; i < sizeof(signals) / sizeof(*signals); ++i) signal(signals[i], SIG_DFL);
    sigset_t none;
    sigemptyset(&none);
    sigprocmask(SIG_SETMASK, &none, NULL);
    if (chdir(dir)) _exit(126);
}
/* Runs a program to its end; its output goes to `out` (at most size-1 bytes). Its exit code. */
static int run_quiet(char *const *argv, char *out, size_t size) {
    int ends[2];
    size_t used = 0;
    out[0] = 0;
    if (pipe2(ends, O_CLOEXEC)) return 127;
    const pid_t pid = fork();
    if (pid == 0) {
        child_setup(ends[1]);
        execv(argv[0], argv);
        _exit(127);
    }
    close(ends[1]);
    for (ssize_t n; pid > 0;) {
        char rest[512];
        n = used < size - 1 ? read(ends[0], out + used, size - 1 - used) : read(ends[0], rest, sizeof(rest));
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        if (used < size - 1) used += (size_t)n;
    }
    out[used] = 0;
    close(ends[0]);
    int status = 0;
    if (pid < 0) return 127;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
/* The game's own window is open: its log says so (the window's mode, or the GPU chosen for it). */
static int game_window_open(void) {
    static long at;
    static char tail[4096 + 64];
    static size_t kept;
    static pid_t of;
    if (of != child) of = child, at = 0, kept = 0;
    FILE *log = fopen(log_path, "rb");
    if (!log) return 0;
    int open = 0;
    fseek(log, at, SEEK_SET);
    for (size_t n; !open && (n = fread(tail + kept, 1, 4096, log)) > 0;) {
        at += (long)n;
        n += kept;
        tail[n] = 0;
        for (size_t i = 0; i < n; ++i)
            if (!tail[i]) tail[i] = ' ';
        open = strstr(tail, "\nWindow: ") || strstr(tail, "\nGPU 0: ") || strstr(tail, "\nGPU: using ");
        kept = n < 32 ? n : 32; /* a line cut between two reads */
        memmove(tail, tail + n - kept, kept);
    }
    fclose(log);
    return open;
}
/* Waits for `child`, drawing the window while it is open; watch: the window goes away when the
 * game's opens (or after a minute). Its exit code, 128 + n for a signal. */
static int wait_child(int watch) {
    const uint64_t started = (uint64_t)time(NULL);
    time_t asked = 0;
    int status = 0;
    for (;;) {
        const pid_t done = waitpid(child, &status, window || stop_signal ? WNOHANG : 0);
        if (done == child) break;
        if (done < 0 && errno != EINTR) {
            status = 0;
            break;
        }
        if (stop_signal) { /* Steam or the system asks: the game too, and firmly after 5 s */
            if (!asked) {
                asked = time(NULL);
                kill(child, SIGTERM);
            } else if (time(NULL) - asked > 5) {
                kill(child, SIGKILL);
            }
            usleep(50000);
            continue;
        }
        if (!window) continue;
        if (dirty) {
            dirty = 0;
            paint_main();
            show_frame();
        }
        const Input in = next_input(60);
        if (in.action == POINT) set_cursor(0);
        if (watch && (game_window_open() || (uint64_t)time(NULL) - started > 60)) close_window();
    }
    child = 0;
    return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
}
/* data/ from the dump, with the system's Python and the port's own scripts. 1 when made. */
static int prepare_image(void) {
    char script[LONG_PATH], out[LONG_PATH], report[LONG_PATH], body[1024 + LONG_PATH];
    in_dir(script, "prep/kob_prepare.py");
    in_dir(out, "data");
    in_dir(report, "logs/preparo.txt");
    const int file = open(report, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0644);
    char *const command[] = {"python3", "-I", "-B", script, game, out, NULL};
    char **environment = system_environment();
    child = fork();
    if (child == 0) {
        child_setup(file);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        execvpe(command[0], command, environment ? environment : environ);
        _exit(127);
    }
    free(environment);
    if (file >= 0) close(file);
    int code = 127;
    if (child > 0) {
        busy = PREPARING;
        dirty = 1;
        code = wait_child(0);
        busy = IDLE;
        dirty = 1;
    }
    check_port();
    check_game();
    if (!code && image_ready) return 1;
    if (stop_signal) return 0;
    if (code == 127)
        snprintf(body, sizeof(body), "Não foi possível preparar o jogo: falta o Python 3 neste sistema.\n\nInstale o python3, ou "
                 "copie a pasta data de um pacote já montado para:\n%s", out);
    else
        snprintf(body, sizeof(body), "Não foi possível preparar o jogo a partir deste dump (código %d).\n\nO relatório está em:\n%s",
                 code, report);
    notice(body);
    return 0;
}
/* tlg.ini: render_resolution back to one the game surely starts with (720p on a Steam Deck, else
 * the native one); a resolution it cannot start with would fail every start. 1 when it changed. */
static int revert_resolution(void) {
    char value[64];
    const char *safe = steam_deck ? "720p" : "native";
    if (!ini_get(config, "render_resolution", value, sizeof(value)) || !value[0] || !strcmp(value, safe)) return 0;
    return ini_set(config, "render_resolution", safe);
}
static int start_game(int restart) {
    char probe[LONG_PATH], image[LONG_PATH], table[LONG_PATH], content[LONG_PATH], patches[LONG_PATH], user[LONG_PATH];
    char line[LONG_PATH + 64], features[2048], value[16];
    /* What tlg.ini says now (the game's menu may have just changed it, before a restart). */
    setenv("TLG_PRELOAD_SHADERS", !ini_get(config, "preload_shaders", value, sizeof(value)) || atoi(value) ? "1" : "0", 1);
    make_game_icon();
    if (exists(in_dir(image, "data/window_icon.bmp"))) setenv("TLG_WINDOW_ICON", image, 0);
    if (!restart) rotate_logs();
    for (char *note = pending_notes; *note;) {
        char *end = strchr(note, '\n');
        *end = 0;
        log_line(note);
        note = end + 1;
    }
    pending_notes[0] = 0;
    snprintf(line, sizeof(line), "%s, game %s", restart ? "restart" : "start", game);
    log_line(line);
    unlink(restart_file);

    /* Instruction sets this CPU lacks (the Steam Deck has them all): the ISA table covers them when
     * the folder has one; 20 is a set nothing covers. */
    in_dir(probe, "bin/tlg-probe");
    in_dir(table, "data/isa-rewrite.bin");
    char *const ask[] = {probe, "--cpu-features", NULL};
    const int able = run_quiet(ask, features, sizeof(features));
    FILE *log = fopen(log_path, "ab");
    if (log) {
        fputs(features, log);
        fclose(log);
    }
    if (able == 20 || able == 126 || able == 127) {
        snprintf(line, sizeof(line), "bin/tlg-probe --cpu-features ended with %d", able);
        log_line(line);
        return -able;
    }
    const int lacking = strstr(features, "CPU: missing ") != NULL;

    char **argv = calloc((size_t)extra_count + 16, sizeof(*argv));
    if (!argv) return -127;
    int n = 0;
    argv[n++] = probe;
    argv[n++] = (char *)in_dir(image, "data/boot-linked.bin");
    argv[n++] = "--content-profile";
    argv[n++] = (char *)in_dir(content, "data/content.bin");
    argv[n++] = "--patches";
    argv[n++] = (char *)in_dir(patches, "data/patches.bin");
    argv[n++] = "--app0";
    argv[n++] = game;
    argv[n++] = "--user";
    argv[n++] = (char *)in_dir(user, "user");
    argv[n++] = "--timeout";
    argv[n++] = "0";
    if (lacking && exists(table)) {
        argv[n++] = "--isa-rewrite";
        argv[n++] = table;
    }
    for (int i = 0; i < extra_count; ++i) argv[n++] = extra[i];
    const int output = open(log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    child = fork();
    if (child == 0) {
        child_setup(output);
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        execv(probe, argv);
        _exit(127);
    }
    if (output >= 0) close(output);
    free(argv);
    return child > 0 ? 1 : -127;
}
static void lock_state(char state) { /* for a second start: 'W' this window shows, 'G' the game runs */
    if (lock_file >= 0 && pwrite(lock_file, &state, 1, 0) != 1) return;
}
/* The game from JOGAR to its end, with its restarts. Its exit code (0 when Steam closed it). */
static int play_game(void) {
    char line[256], body[2048 + LONG_PATH];
    int code = 0, restart = 0;
    long seconds = 0;
    busy = OPENING;
    dirty = 1;
    last_code = 0;
    lock_state('G');
    for (;;) {
        const time_t started = time(NULL);
        const int state = start_game(restart);
        if (state < 0) {
            code = -state;
            break;
        }
        code = wait_child(1);
        seconds = (long)(time(NULL) - started);
        if (code || !exists(restart_file) || stop_signal) break;
        /* A restart ends the game with 0 as well. */
        snprintf(line, sizeof(line), "the game ended after %ld s to start again (its settings menu)", seconds);
        log_line(line);
        restart = 1;
    }
    unlink(restart_file);
    /* Closed from outside (Steam's "Exit game", a shutdown): not an error. */
    const int closed = code == 128 + SIGTERM || code == 128 + SIGINT || code == 128 + SIGHUP || (stop_signal && code >= 128);
    const int error = code && !closed;
    const int reverted = error && seconds < 60 && revert_resolution();
    snprintf(line, sizeof(line), "the game ended after %ld s with exit code %d%s", seconds, code,
             error ? " (an error)" : closed ? " (closed from outside)" : "");
    log_line(line);
    if (reverted) {
        snprintf(line, sizeof(line), "render_resolution put back to %s in tlg.ini (the game failed in its first minute)",
                 steam_deck ? "720p" : "native");
        log_line(line);
    }
    busy = IDLE;
    load_settings();
    last_code = error ? code : 0;
    lock_state('W');
    if (stop_signal) return closed ? 0 : code;
    if (!play_only && !open_window()) return code;
    dirty = 1;
    if (code == 20) {
        notice("Este processador não tem instruções que o jogo usa.\n\nO log diz quais são: \"Abrir a pasta dos logs\".");
    } else if (error) {
        snprintf(body, sizeof(body),
                 "%s: %s (código %d).%s\n\nO log desta sessão está em:\n%s\n\nAs %d sessões anteriores ficam na mesma pasta, em "
                 "kob_log.1.txt (a mais recente) até kob_log.%d.txt.",
                 seconds < 20 ? "O jogo fechou logo depois de abrir" : "O jogo fechou por um erro", describe(code), code,
                 !reverted   ? ""
                 : steam_deck ? "\n\nA resolução de renderização voltou para 720p, para a próxima abertura."
                              : "\n\nA resolução de renderização voltou para 1080p (nativa), para a próxima abertura.",
                 log_path, KEPT_LOGS, KEPT_LOGS);
        notice(body);
    }
    return closed ? 0 : code;
}

/* ---- Actions ---- */

/* "Escolher...": the dump folder; another game's is refused. */
static void choose_folder(void) {
    static char picked[LONG_PATH];
    char id[32], title[256], body[1024];
    if (!pick_folder(picked)) return;
    if (sfo_read(picked, "TITLE_ID", id, sizeof(id)) && strcmp(id, GAME_ID)) {
        sfo_read(picked, "TITLE", title, sizeof(title));
        snprintf(body, sizeof(body), "Essa pasta é de outro jogo: %s (%s).\n\nEste port é do The Seven Deadly Sins: Knights of "
                 "Britannia (CUSA08054).", title[0] ? title : "sem nome", id);
        notice(body);
        return;
    }
    snprintf(game, sizeof(game), "%s", picked);
    if (!write_game_dir()) notice("Não foi possível gravar o game_dir.txt nesta pasta.");
    check_game();
    load_art();
    build_banner();
    set_window_icon();
    last_code = 0;
    dirty = 1;
}
static void play(void) {
    if (!port_ready()) {
        notice("Faltam arquivos nesta pasta (bin/tlg-probe ou data/). Extraia o pacote de novo, inteiro.");
        return;
    }
    if (!info.found || info.wrong) {
        choose_folder();
        return;
    }
    if (!image_ready && !prepare_image()) return;
    if (info.other_build &&
        message("Este eboot.bin não é o que foi usado para montar esta pasta (outra versão ou outro dump): o jogo pode não "
                "abrir.\n\nJogar assim mesmo?", "Não", "Jogar assim mesmo", 0) != 1)
        return;
    play_game();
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
static void open_logs(void) {
    char logs[LONG_PATH], body[LONG_PATH + 256];
    in_dir(logs, "logs");
    /* Game Mode has no file manager to show it. */
    char *const command[] = {"xdg-open", logs, NULL};
    char **environment = system_environment();
    const pid_t pid = game_mode ? -1 : fork();
    if (pid == 0) { /* a child of a child: nobody waits for the file manager */
        child_setup(-1);
        if (fork() == 0) {
            setsid();
            execvpe(command[0], command, environment ? environment : environ);
            _exit(127);
        }
        _exit(0);
    }
    free(environment);
    if (pid > 0) {
        waitpid(pid, NULL, 0);
        return;
    }
    snprintf(body, sizeof(body), "Os logs ficam em:\n%s\n\nPara abrir a pasta, use o Dolphin no Modo Desktop.", logs);
    notice(body);
}
static int quit;
static void activate(int id, int direction) {
    dirty = 1;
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
    case W_LOGS: open_logs(); break;
    case W_QUIT: quit = 1; break;
    default: break;
    }
}
/* The main window. The first arrow only shows the focus. */
static void handle(const Input *in) {
    const int moves = in->action == UP || in->action == DOWN || in->action == GO_LEFT || in->action == GO_RIGHT ||
                      in->action == TAB || in->action == BACK_TAB;
    if (moves && !focus_visible) {
        focus_visible = 1;
        dirty = 1;
        return;
    }
    if (moves) dirty = 1;
    switch (in->action) {
    case UP: focus = move_up[focus]; break;
    case DOWN: focus = move_down[focus]; break;
    case GO_LEFT:
        if (is_choice(focus)) change(focus, -1);
        else focus = move_left[focus];
        break;
    case GO_RIGHT:
        if (is_choice(focus)) change(focus, 1);
        else focus = move_right[focus];
        break;
    case TAB: focus = (focus + 1) % W_COUNT; break;
    case BACK_TAB: focus = (focus + W_COUNT - 1) % W_COUNT; break;
    case ACCEPT: activate(focus, 1); break;
    case START: activate(W_PLAY, 1); break;
    case CLOSE: quit = 1; break;
    case CANCEL:
        if (!in->pad) quit = 1; /* Esc closes, as on Windows; a stray B/Circle does not */
        break;
    case POINT: {
        const int over = hit(in->x, in->y);
        set_cursor(over >= 0);
        if (over != hover) hover = over, dirty = 1;
        break;
    }
    case PRESS:
        pressed = hit(in->x, in->y);
        if (pressed >= 0) focus = pressed;
        dirty = 1;
        break;
    case RELEASE: {
        const int was = pressed;
        pressed = -1;
        dirty = 1;
        if (was >= 0 && hit(in->x, in->y) == was) {
            const Rect box = scaled(&layout[was]);
            /* A choice goes back from its left arrow, forward from the rest. */
            activate(was, is_choice(was) && in->x < box.left + S(48) ? -1 : 1);
        }
        break;
    }
    default: break;
    }
}

static void on_signal(int signal) {
    if (signal == SIGUSR1) {
        raise_window = 1;
        return;
    }
    stop_signal = signal;
    /* Here too: wait_child may be past its look at stop_signal, in waitpid. */
    if (child > 0) kill(child, SIGTERM);
}
/* One launcher at a time (two games would write the same saves): the lock goes away with the
 * process. A second start shows the first one's window, or says that the game is open. */
static int only_one(void) {
    char path[LONG_PATH];
    lock_file = open(in_dir(path, "logs/.launcher"), O_RDWR | O_CREAT | O_CLOEXEC, 0644);
    struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
    if (lock_file < 0 || !fcntl(lock_file, F_SETLK, &lock) || (errno != EACCES && errno != EAGAIN)) {
        lock_state('W');
        return 1;
    }
    char state = 'G';
    if (pread(lock_file, &state, 1, 0) == 1 && state == 'W' && !fcntl(lock_file, F_GETLK, &lock) &&
        lock.l_type != F_UNLCK && lock.l_pid > 0 && !kill(lock.l_pid, SIGUSR1))
        return 0;
    play_only = 1; /* the message's window closes after it */
    notice("O jogo já está aberto.");
    return 0;
}
/* The Steam Deck's own first settings: 720p in full screen (its screen is 1280x800: 1080p would cost
 * GPU time for pixels it cannot show). tlg-do-pc.ini has the PC's settings: all of them but the
 * resolution. tlg.ini, or the game's menu, changes them later. */
static void first_settings(void) {
    char from[LONG_PATH];
    size_t size = 0;
    if (exists(config)) return;
    char *text = (char *)read_file(in_dir(from, "tlg-do-pc.ini"), &size, 1 << 20);
    FILE *file = text || steam_deck ? fopen(config, "wb") : NULL;
    if (file) {
        if (text) fwrite(text, 1, size, file);
        else fputs("# Steam Deck: 1280x720 em tela cheia (mude no launcher ou no menu do port: Insert ou R3+L2)\n"
                   "render_resolution=720p\ndisplay_mode=fullscreen\n", file);
        fclose(file);
        if (text && steam_deck) ini_set(config, "render_resolution", "720p");
        note_for_log(!text ? "tlg.ini made with render_resolution=720p and display_mode=fullscreen (Steam Deck)"
                     : steam_deck ? "tlg.ini made from tlg-do-pc.ini, with render_resolution=720p (Steam Deck)"
                                  : "tlg.ini made from tlg-do-pc.ini");
    }
    free(text);
}
/* Only when not set already: the player's environment (Steam's launch options) wins. */
static void set_default(const char *name, const char *value) { setenv(name, value, 0); }

int main(int argc, char **argv) {
    char path[LONG_PATH], quoted[LONG_PATH * 2], *to = quoted;
    const ssize_t length = readlink("/proc/self/exe", dir, sizeof(dir) - 1);
    if (length <= 0) return 1;
    dir[length] = 0;
    for (int i = 0; i < 2; ++i) { /* <folder>/bin/kob-launcher */
        char *slash = strrchr(dir, '/');
        if (!slash) return 1;
        *slash = 0;
    }
    if (argc == 2 && !strcmp(argv[1], "--version")) {
        puts(TITLE);
        return 0;
    }
    extra = calloc((size_t)argc + 1, sizeof(*extra));
    for (int i = 1; extra && i < argc; ++i) {
        if (!strcmp(argv[i], "--play")) play_only = 1;
        else extra[extra_count++] = argv[i];
    }
    /* Game Mode: gamescope is the screen's only window manager. */
    const char *desktop = getenv("XDG_CURRENT_DESKTOP");
    game_mode = (desktop && !strcasecmp(desktop, "gamescope")) || (getenv("SteamGamepadUI") && atoi(getenv("SteamGamepadUI")));
    size_t size = 0;
    char *product = (char *)read_file(getenv("KOB_TEST_PRODUCT") ? getenv("KOB_TEST_PRODUCT") : "/sys/devices/virtual/dmi/id/product_name",
                                      &size, 1 << 16);
    steam_deck = product && (!strncmp(product, "Jupiter", 7) || !strncmp(product, "Galileo", 7));
    free(product);

    struct sigaction action = {.sa_handler = on_signal};
    sigaction(SIGTERM, &action, NULL);
    sigaction(SIGINT, &action, NULL);
    sigaction(SIGHUP, &action, NULL);
    sigaction(SIGUSR1, &action, NULL);
    signal(SIGPIPE, SIG_IGN);

    mkdir(in_dir(path, "logs"), 0755);
    mkdir(in_dir(path, "user"), 0755);
    in_dir(log_path, "logs/kob_log.txt");
    in_dir(restart_file, "logs/.restart");
    check_port();
    find_game();
    check_game();
    set_default("TLG_CONFIG", in_dir(path, "tlg.ini"));
    snprintf(config, sizeof(config), "%s", getenv("TLG_CONFIG"));
    load_settings();
    if (!only_one()) return 0;

    /* What run.py sets for this game (graphics_options defaults, no upscaler, 60 Hz). */
    set_default("TLG_DEFERRED_READBACK", "1");
    set_default("TLG_STALE_READBACK", "1");
    set_default("TLG_ASYNC_SHADERS", "1");
    set_default("TLG_UPSCALER", "none");
    set_default("TLG_READBACK_LINEAR", "1");
    set_default("TLG_VBLANK_HZ", "60");
    set_default("TLG_ENGINE_FPS", "60");
    set_default("TLG_GPU_USER_DIR", in_dir(path, "user"));
    /* The game window's title: the game's own name, then the port's author. */
    set_default("TLG_WINDOW_TITLE_SUFFIX", " - " AUTHOR);
    /* The port's menu in this window's language: SteamOS keeps LANG=en_US whatever Steam speaks. */
    set_default("TLG_UI_LANG", "pt_BR");
    /* A value for /bin/sh -c: in single quotes, any ' inside closed and reopened. */
    to += sprintf(to, "touch '");
    for (const char *c = restart_file; *c && to < quoted + sizeof(quoted) - 8; ++c) {
        if (*c == '\'') to += sprintf(to, "'\\''");
        else *to++ = *c;
    }
    strcpy(to, "'");
    setenv("TLG_RESTART_COMMAND", quoted, 1);

    /* The saves a package brought from the PC: only while user/ has none, so a new version extracted
     * over this folder never replaces the saves made here. */
    char from[LONG_PATH];
    if (exists(in_dir(from, "saves-do-pc")) && !has_files(in_dir(path, "user/savedata"), 0))
        note_for_log(copy_tree(from, in_dir(path, "user"), 0) ? "the saves of saves-do-pc/ copied into user/"
                                                             : "the saves of saves-do-pc/ could not all be copied into user/");
    first_settings();
    load_settings();

    int code = 0;
    if (play_only) {
        if (port_ready() && info.found && !info.wrong) {
            code = image_ready || prepare_image() ? play_game() : 1;
        } else {
            notice(!port_ready() ? "Faltam arquivos nesta pasta (bin/tlg-probe ou data/). Extraia o pacote de novo, inteiro."
                   : !info.found ? "O jogo (eboot.bin) não foi encontrado. Abra o launcher sem --play e escolha a pasta CUSA08054."
                                 : "A pasta escolhida é de outro jogo. Abra o launcher sem --play e escolha a pasta CUSA08054.");
            code = 1;
        }
    } else if (!open_window()) {
        fprintf(stderr, "Could not open the launcher's window: %s\n", SDL_GetError());
        code = 1;
    } else {
        while (!quit && !stop_signal && window) {
            if (dirty) {
                dirty = 0;
                paint_main();
                show_frame();
            }
            const Input in = next_input(500);
            handle(&in);
        }
    }
    close_window();
    free(art.picture);
    free(art.icon);
    free(entries);
    free(extra);
    return code;
}
