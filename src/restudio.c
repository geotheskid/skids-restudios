// #1 Skids ReStudios - a tiny, fast launcher for Roblox Studio on Linux.
// Copyright (C) 2026 #1 Skids ReStudios contributors
//
// Based on TuxBlox (https://github.com/tuxblox/tuxblox), Copyright (C) 2026
// TuxBlox Developers. The launch, install and MCP logic follows TuxBlox's
// launcher and studio-mcp gateway; Roblox Studio runs through TuxBlox's
// compatibility layer, which this program downloads from TuxBlox's release
// server and does not modify.
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program. If not, see <https://www.gnu.org/licenses/>.

#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <netdb.h>
#include <sys/socket.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "icon_svg.h"

#define VERSION "2.4.0"
#define APP_NAME "#1 Skids ReStudios"
#define APP_ID "skids-restudios"
#define P PATH_MAX
#define RELEASE_BASE "https://setup.tuxblox.net/client"
#define ROBLOX_CDN "https://setup.rbxcdn.com/"

static char g_root[P], g_conf_dir[P], g_self[P];
static int g_color, g_notify;

static int cmd_integrate(int remove);

// ---------------------------------------------------------------- output
// In a terminal, messages go to the terminal. Started from the app menu there
// is no terminal, so the important ones become desktop notifications.
static void notify(const char *urgency, const char *body) {
    pid_t pid = fork();
    if (pid == 0) {
        int nul = open("/dev/null", O_WRONLY);
        if (nul >= 0) { dup2(nul, 1); dup2(nul, 2); }
        execl("/usr/bin/notify-send", "notify-send", "-a", APP_NAME, "-i", APP_ID, "-u", urgency,
              APP_NAME, body, (char *)NULL);
        _exit(127);
    }
    if (pid > 0) waitpid(pid, NULL, 0);
}
static void say(const char *mark, const char *color, const char *urgency, const char *fmt, va_list ap) {
    char msg[1024];
    vsnprintf(msg, sizeof msg, fmt, ap);
    if (g_color) fprintf(stderr, "%s%s\033[0m %s\n", color, mark, msg);
    else fprintf(stderr, "%s %s\n", mark, msg);
    if (g_notify && urgency) notify(urgency, msg);
}
static void ok(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("✔", "\033[32m", "low", fmt, ap); va_end(ap); }
static void warn(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("!", "\033[33m", "normal", fmt, ap); va_end(ap); }
static void info(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("·", "\033[36m", NULL, fmt, ap); va_end(ap); }
static _Noreturn void die(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("✘", "\033[31m", "critical", fmt, ap); va_end(ap); exit(1); }

// ---------------------------------------------------------------- helpers
static int exists(const char *p) { struct stat st; return stat(p, &st) == 0; }
static int is_dir(const char *p) { struct stat st; return stat(p, &st) == 0 && S_ISDIR(st.st_mode); }
static int is_exec(const char *p) { return access(p, X_OK) == 0; }

static void mkdir_p(const char *path) {
    char tmp[P];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *s = tmp + 1; *s; s++)
        if (*s == '/') { *s = 0; mkdir(tmp, 0755); *s = '/'; }
    mkdir(tmp, 0755);
}

// Runs a program (no shell) and waits. Returns its exit code, or -1.
static int run(char *const argv[], const char *out_file) {
    pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        if (out_file) {
            int fd = open(out_file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
            if (fd >= 0) { dup2(fd, 1); close(fd); }
        }
        execvp(argv[0], argv);
        _exit(127);
    }
    int st;
    while (waitpid(pid, &st, 0) < 0) if (errno != EINTR) return -1;
    return WIFEXITED(st) ? WEXITSTATUS(st) : -1;
}

static char *read_file(const char *path, size_t *len) {
    FILE *f = fopen(path, "rb");
    if (!f) return NULL;
    size_t cap = 4096, n = 0;
    char *buf = malloc(cap);
    size_t r;
    while (buf && (r = fread(buf + n, 1, cap - n - 1, f)) > 0) {
        n += r;
        if (cap - n < 2) { char *nb = realloc(buf, cap *= 2); if (!nb) { free(buf); buf = NULL; } else buf = nb; }
    }
    fclose(f);
    if (buf) buf[n] = 0;
    if (len) *len = n;
    return buf;
}

static int write_file(const char *path, const char *data) {
    char tmp[P];
    snprintf(tmp, sizeof tmp, "%s.tmp", path);
    FILE *f = fopen(tmp, "wb");
    if (!f) return -1;
    fputs(data, f);
    if (fclose(f) != 0) return -1;
    return rename(tmp, path);
}

static int curl_get(const char *url, const char *out) {
    char *argv[] = {"curl", "-fsSL", "--retry", "3", "--proto", "=https", "-o", (char *)out, (char *)url, NULL};
    return run(argv, NULL);
}

static void trim(char *s) {
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    char *b = s;
    while (isspace((unsigned char)*b)) b++;
    memmove(s, b, strlen(b) + 1);
}

// Finds "key" in text and copies its string value (no escape handling needed
// for the simple values we read). Returns pointer just past the value or NULL.
static const char *json_str(const char *text, const char *key, char *out, size_t outsz) {
    char pat[128];
    snprintf(pat, sizeof pat, "\"%s\"", key);
    const char *p = strstr(text, pat);
    if (!p) return NULL;
    p += strlen(pat);
    while (isspace((unsigned char)*p)) p++;
    if (*p++ != ':') return NULL;
    while (isspace((unsigned char)*p)) p++;
    if (*p++ != '"') return NULL;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < outsz) {
        if (*p == '\\' && p[1]) p++;
        out[i++] = *p++;
    }
    out[i] = 0;
    return *p == '"' ? p + 1 : NULL;
}

// ---------------------------------------------------------------- config
typedef struct {
    char profile[32];
    int fps_cap, vsync, parallel_shaders, webview_gpu, quiet_logs, gamemode, priority, protect_studio, home, vram_mb;
} Config;

static const char *k_potato_flags =
    "{\n"
    "  \"DFIntTaskSchedulerTargetFps\": \"30\",\n"
    "  \"FIntDebugForceMSAASamples\": \"0\",\n"
    "  \"DFFlagTextureQualityOverrideEnabled\": \"True\",\n"
    "  \"DFIntTextureQualityOverride\": \"0\",\n"
    "  \"FIntRenderShadowIntensity\": \"0\",\n"
    "  \"FFlagDisablePostFx\": \"True\",\n"
    "  \"FIntFRMMinGrassDistance\": \"0\",\n"
    "  \"FIntFRMMaxGrassDistance\": \"0\",\n"
    "  \"DFIntDebugFRMQualityLevelOverride\": \"1\"\n"
    "}\n";
static const char *k_low_flags =
    "{\n"
    "  \"DFIntTaskSchedulerTargetFps\": \"45\",\n"
    "  \"FIntDebugForceMSAASamples\": \"0\",\n"
    "  \"FIntFRMMinGrassDistance\": \"0\",\n"
    "  \"FIntFRMMaxGrassDistance\": \"0\",\n"
    "  \"DFIntDebugFRMQualityLevelOverride\": \"3\"\n"
    "}\n";

static const char *k_default_conf =
    "# #1 Skids ReStudios settings. Save, then run: restudio studio\n"
    "#\n"
    "# profile: potato (4 GB laptops) | low (6-8 GB) | normal (no tweaks)\n"
    "profile = potato\n"
    "\n"
    "# Leave a line commented out to use the profile's value.\n"
    "# fps_cap = 30            # Studio viewport FPS cap, 0 = off\n"
    "# vsync = 1\n"
    "# parallel_shaders = 0    # 1 = compile shaders on every core (faster first load, more lag)\n"
    "# webview_gpu = 0         # 1 = web panels (Toolbox, start page) use the GPU\n"
    "# quiet_logs = 1          # 1 = the compatibility layer writes almost no logs\n"
    "# priority = 1            # 1 = Studio gets more CPU and disk time than other apps\n"
    "# gamemode = 1            # 1 = use Feral GameMode when it's installed\n"
    "# protect_studio = 1      # 1 = when memory runs out, Linux closes other apps before Studio\n"
    "# home = 1                # 1 = the app opens the home window first, 0 = straight into Studio\n"
    "# vram_mb = 512           # video memory Studio may use (0 = all it wants). Less = fewer crashes\n"
    "#\n"
    "# Your own FastFlags: create flags.json next to this file, e.g.\n"
    "#   { \"DFIntTaskSchedulerTargetFps\": \"60\" }\n"
    "# It replaces the profile's FastFlags completely.\n";

static void apply_profile(Config *c) {
    // vram_mb: the video memory Studio is told it has. On laptops without a
    // graphics card that "video memory" is ordinary RAM, and Studio sizes its
    // texture caches to fit it (1.5 GB by default), which is what runs a 4 GB
    // laptop out of memory while a place loads.
    if (!strcmp(c->profile, "low")) { c->fps_cap = 45; c->vsync = 1; c->parallel_shaders = 0; c->webview_gpu = 1; c->vram_mb = 768; }
    else if (!strcmp(c->profile, "normal")) { c->fps_cap = 0; c->vsync = 1; c->parallel_shaders = 1; c->webview_gpu = 1; c->vram_mb = 0; }
    else { snprintf(c->profile, sizeof c->profile, "potato"); c->fps_cap = 30; c->vsync = 1; c->parallel_shaders = 0; c->webview_gpu = 0; c->vram_mb = 512; }
    c->quiet_logs = 1; c->gamemode = 1; c->priority = 1; c->protect_studio = 1; c->home = 1;
}

static void load_config(Config *c) {
    char path[P];
    snprintf(path, sizeof path, "%s/config", g_conf_dir);
    if (!exists(path)) { mkdir_p(g_conf_dir); write_file(path, k_default_conf); }
    snprintf(c->profile, sizeof c->profile, "potato");
    FILE *f = fopen(path, "r");
    char line[512];
    // Two passes: profile first, then overrides on top of it.
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1) apply_profile(c);
        if (!f) continue;
        rewind(f);
        while (fgets(line, sizeof line, f)) {
            char *h = strchr(line, '#'); if (h) *h = 0;
            char *eq = strchr(line, '='); if (!eq) continue;
            *eq = 0;
            char *k = line, *v = eq + 1;
            trim(k); trim(v);
            if (pass == 0) { if (!strcmp(k, "profile")) snprintf(c->profile, sizeof c->profile, "%s", v); continue; }
            int n = atoi(v);
            if (!strcmp(k, "fps_cap")) c->fps_cap = n;
            else if (!strcmp(k, "vram_mb")) c->vram_mb = n;
            else if (!strcmp(k, "vsync")) c->vsync = n;
            else if (!strcmp(k, "parallel_shaders")) c->parallel_shaders = n;
            else if (!strcmp(k, "webview_gpu")) c->webview_gpu = n;
            else if (!strcmp(k, "quiet_logs")) c->quiet_logs = n;
            else if (!strcmp(k, "gamemode")) c->gamemode = n;
            else if (!strcmp(k, "priority")) c->priority = n;
            else if (!strcmp(k, "protect_studio")) c->protect_studio = n;
            else if (!strcmp(k, "home")) c->home = n;
        }
    }
    if (f) fclose(f);
}

// ---------------------------------------------------------------- paths
static void path_of(char *out, const char *rel) { snprintf(out, P, "%s/%s", g_root, rel); }

// drive_c/users/<name>, skipping Public. Returns 0 if found.
static int prefix_user_dir(char *out) {
    char users[P];
    path_of(users, "runtime/pfx/drive_c/users");
    DIR *d = opendir(users);
    if (!d) return -1;
    struct dirent *e;
    int found = -1;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.' || !strcmp(e->d_name, "Public")) continue;
        snprintf(out, P, "%s/%s", users, e->d_name);
        found = 0;
        break;
    }
    closedir(d);
    return found;
}

static int versions_dir(char *out) {
    char user[P];
    if (prefix_user_dir(user)) return -1;
    snprintf(out, P, "%s/AppData/Local/Roblox/Versions", user);
    return is_dir(out) ? 0 : -1;
}

// Newest version folder that contains `exe`. Writes full path of exe.
static int newest_version_file(const char *exe, char *out, char *dir_out) {
    char vdir[P];
    if (versions_dir(vdir)) return -1;
    DIR *d = opendir(vdir);
    if (!d) return -1;
    struct dirent *e;
    time_t best = 0;
    int found = -1;
    while ((e = readdir(d))) {
        if (e->d_name[0] == '.') continue;
        char p[P]; struct stat st;
        snprintf(p, sizeof p, "%s/%s/%s", vdir, e->d_name, exe);
        if (stat(p, &st) == 0 && (found || st.st_mtime > best)) {
            best = st.st_mtime; found = 0;
            snprintf(out, P, "%s", p);
            if (dir_out) snprintf(dir_out, P, "%s/%s", vdir, e->d_name);
        }
    }
    closedir(d);
    return found;
}

static void compat_main(char *out) { path_of(out, "compat/main"); }

static void need_compat(void) {
    char c[P]; compat_main(c);
    if (!is_exec(c)) die("Not installed yet. Run: restudio install");
}

// ---------------------------------------------------------------- environment
static void set_launch_env(const Config *c) {
    char v[P];
    path_of(v, "runtime"); setenv("TUXBLOX_PREFIX", v, 1);
    path_of(v, "logs"); mkdir_p(v); setenv("TUXBLOX_LOG_DIR", v, 1);
    char vram[96] = "";
    if (c->vram_mb > 0)
        snprintf(vram, sizeof vram, ";dxgi.maxDeviceMemory=%d;dxgi.maxSharedMemory=%d;dxgi.maxFrameLatency=1",
                 c->vram_mb, c->vram_mb);
    snprintf(v, sizeof v, "dxgi.enableDummyCompositionSwapchain=True%s%s%s",
             c->vsync ? ";dxgi.syncInterval=1" : "",
             c->parallel_shaders ? "" : ";dxvk.numCompilerThreads=1", vram);
    setenv("DXVK_CONFIG", v, 1);
    setenv("TUXBLOX_WEBVIEW_GPU", c->webview_gpu ? "1" : "0", 1);
    setenv("TUXBLOX_FLAGS_CHANNEL", "stable", 1);
    if (c->fps_cap > 0) { snprintf(v, sizeof v, "%d", c->fps_cap); setenv("DXVK_FRAME_RATE", v, 1); }
    if (c->quiet_logs) setenv("TUXBLOX_LOG_LIMIT", "1048576", 1);
}

// Writes ClientSettings/ClientAppSettings.json into every Studio version.
static int write_fastflags(void) {
    Config c; load_config(&c);
    char user_flags[P], vdir[P], user[P];
    snprintf(user_flags, sizeof user_flags, "%s/flags.json", g_conf_dir);
    char *custom = read_file(user_flags, NULL);
    const char *flags = custom ? custom
                       : !strcmp(c.profile, "potato") ? k_potato_flags
                       : !strcmp(c.profile, "low") ? k_low_flags : "{}";
    int empty = strspn(flags, " \t\r\n{}") == strlen(flags);
    int n = 0;
    // Current Studio reads AppData/Local/Roblox/ClientSettings/ClientAppSettings.json
    // (its log calls the per-version folder a "legacy location"). The old
    // copies are removed so Studio never sees two different sets of flags.
    if (prefix_user_dir(user) == 0) {
        char dir[P], file[P];
        snprintf(dir, sizeof dir, "%s/AppData/Local/Roblox/ClientSettings", user);
        snprintf(file, sizeof file, "%s/ClientAppSettings.json", dir);
        if (empty) unlink(file);
        else { mkdir_p(dir); if (write_file(file, flags) == 0) n++; }
    }
    if (versions_dir(vdir) == 0) {
        DIR *d = opendir(vdir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char legacy[P];
            snprintf(legacy, sizeof legacy, "%s/%s/ClientSettings/ClientAppSettings.json", vdir, e->d_name);
            unlink(legacy);
        }
        if (d) closedir(d);
    }
    free(custom);
    return n;
}

// Studio updates itself by running the installer that sits in its version
// folder, so make sure one is there (same as TuxBlox's launcher does).
static void ensure_self_update(void) {
    char vdir[P];
    if (versions_dir(vdir)) return;
    DIR *d = opendir(vdir);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (strncmp(e->d_name, "version-", 8)) continue;
        char exe[P], inst[P], part[P], url[512];
        snprintf(exe, sizeof exe, "%s/%s/RobloxStudioBeta.exe", vdir, e->d_name);
        snprintf(inst, sizeof inst, "%s/%s/RobloxStudioInstaller.exe", vdir, e->d_name);
        if (!exists(exe) || exists(inst)) continue;
        snprintf(part, sizeof part, "%s.part", inst);
        snprintf(url, sizeof url, ROBLOX_CDN "%s-RobloxStudioInstaller.exe", e->d_name);
        if (curl_get(url, part) == 0) rename(part, inst); else unlink(part);
    }
    if (d) closedir(d);
}

// Under the layer a Windows program's process name is not its .exe name
// (Studio shows up as "Main"), so match on the command line instead.
static int cmdline_has(const char *pid, const char *exe) {
    // True when the process's own program (argv[0]) is `exe`, e.g.
    // C:\...\RobloxStudioBeta.exe. Only argv[0] counts, so a terminal running
    // "grep RobloxStudioBeta.exe" is not mistaken for Studio.
    char p[64], buf[4096];
    snprintf(p, sizeof p, "/proc/%s/cmdline", pid);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    buf[n] = 0;
    // Wine may pack a program's whole command line into argv[0]
    // ("C:\\...\\RobloxStudioBeta.exe -startEvent ..."), so accept the name
    // followed by the end, a space or a quote, and preceded by a path separator.
    size_t el = strlen(exe);
    for (const char *at = strcasestr(buf, exe); at; at = strcasestr(at + 1, exe)) {
        char before = at == buf ? '/' : at[-1], after = at[el];
        if ((before == '\\' || before == '/') && (after == 0 || after == ' ' || after == '"')) return 1;
    }
    return 0;
}

// True if this process runs in our Wine prefix (not TuxBlox's or another one).
static int in_our_prefix(const char *pid) {
    char path[64], want[P + 16];
    static char env[65536];
    snprintf(path, sizeof path, "/proc/%s/environ", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, env, sizeof env - 1);
    close(fd);
    if (n <= 0) return 0;
    env[n] = 0;
    int len = snprintf(want, sizeof want, "WINEPREFIX=%s/runtime/pfx", g_root);
    for (ssize_t i = 0; i < n; i += strlen(env + i) + 1)
        if (!strncmp(env + i, want, len) && (env[i + len] == 0 || env[i + len] == '/')) return 1;
    return 0;
}

static int studio_running(void) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        found = cmdline_has(e->d_name, "RobloxStudioBeta.exe") && in_our_prefix(e->d_name);
    }
    if (d) closedir(d);
    return found;
}

// Detaches and replaces this process with the compatibility layer.
// Studio runs in its own systemd scope named restudio-studio-<pid>. The scope
// is kept after it fails, so the next launch can tell whether Linux's
// out-of-memory guard closed Studio, say so, and clear it.
static void check_last_exit(void) {
    if (!is_exec("/usr/bin/systemctl")) return;
    char list[P];
    path_of(list, "cache/failed-units.txt");
    char *argv[] = {"systemctl", "--user", "list-units", "--all", "--plain", "--no-legend",
                    "--state=failed", "restudio-studio-*", NULL};
    if (run(argv, list)) return;
    char *text = read_file(list, NULL);
    if (!text) return;
    int oom = 0, other = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        char unit[128];
        if (sscanf(line, "%127s", unit) != 1 || strncmp(unit, "restudio-studio-", 16)) continue;
        char res[P];
        path_of(res, "cache/unit-result.txt");
        char *show[] = {"systemctl", "--user", "show", "-p", "Result", "--value", unit, NULL};
        run(show, res);
        char *r = read_file(res, NULL);
        if (r && !strncmp(r, "oom-kill", 8)) oom++; else other++;
        free(r);
        char *reset[] = {"systemctl", "--user", "reset-failed", unit, NULL};
        run(reset, "/dev/null");
    }
    free(text);
    if (oom) warn("Last time, Linux closed Studio because memory ran out. Close your browser or the Claude app while you use Studio, and run 'restudio tune-system' once.");
    else if (other) warn("Last time, Studio closed unexpectedly. Logs: %s/logs", g_root);
}

// Detaches and replaces this process with the compatibility layer.
// 1 when Roblox has published a Studio version that isn't installed yet.
// Studio then updates itself on launch and restarts on its start page,
// dropping the place or link it was asked to open. Quick (3 s max) and
// quiet: offline or an odd reply counts as "no update".
static int studio_update_pending(char *latest, size_t lsz) {
    char out[P], vdir[P], exe[P];
    path_of(out, "cache"); mkdir_p(out);
    path_of(out, "cache/client-version.json");
    char *argv[] = {"curl", "-fsS", "--max-time", "3", "--proto", "=https", "-o", out,
                    "https://clientsettingscdn.roblox.com/v2/client-version/WindowsStudio64", NULL};
    if (run(argv, "/dev/null")) return 0;
    char *t = read_file(out, NULL);
    if (!t) return 0;
    char v[96] = "";
    json_str(t, "clientVersionUpload", v, sizeof v);
    free(t);
    if (strncmp(v, "version-", 8) || versions_dir(vdir)) return 0;
    if (latest) snprintf(latest, lsz, "%s", v);
    snprintf(exe, sizeof exe, "%s/%s/RobloxStudioBeta.exe", vdir, v);
    return !exists(exe);
}

static int udp_works(void);
static int g_check_network;
static int g_open_file; // cmd_studio's uri is a Windows path to a place file // set when Studio is opening: warn if this Wi-Fi blocks Team Create

static _Noreturn void launch_detached(const Config *c, const char *target, char *const *args) {
    char compat[P], log[P], logdir[P];
    compat_main(compat);
    path_of(logdir, "logs"); mkdir_p(logdir);
    snprintf(log, sizeof log, "%s/last-launch.log", logdir);
    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid > 0) {
        // Studio is already starting in the child; checking the network now
        // costs it nothing.
        const char *nc = getenv("RESTUDIO_NETCHECK");
        if (g_check_network && !(nc && !strcmp(nc, "0")) && udp_works() == 0)
            warn("This Wi-Fi blocks the connection Team Create uses, so shared places won't open on it. "
                 "Local .rbxl files work. For Team Create, switch networks (your phone's hotspot works).");
        exit(0);
    }
    setsid();
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int nul = open("/dev/null", O_RDONLY);
    if (nul >= 0) { dup2(nul, 0); close(nul); }
    if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }

    char *argv[40];
    int n = 0;
    char unit[64], cpu[32], io[32];
    // Its own scope: when Linux's out-of-memory guard closes another app (a
    // browser, the Claude app), Studio is not taken down with it. Higher CPU and
    // disk weight keep Studio smooth when other apps are busy at the same time.
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && rt[0] == '/' && is_exec("/usr/bin/systemd-run")) {
        snprintf(unit, sizeof unit, "--unit=restudio-studio-%ld", (long)getpid());
        snprintf(cpu, sizeof cpu, "CPUWeight=%d", c->priority ? 400 : 100);
        snprintf(io, sizeof io, "IOWeight=%d", c->priority ? 400 : 100);
        char *pre[] = {"/usr/bin/systemd-run", "--user", "--scope", "--quiet", unit,
                       "--description=Roblox Studio (" APP_NAME ")", "-p", cpu, "-p", io};
        for (size_t i = 0; i < sizeof pre / sizeof *pre; i++) argv[n++] = pre[i];
        // systemd-oomd picks the app using the most swap. "avoid" makes it close
        // other apps first and Studio only as a last resort.
        if (c->protect_studio) { argv[n++] = "-p"; argv[n++] = "ManagedOOMPreference=avoid"; }
        argv[n++] = "--";
    }
    // Feral GameMode, when installed: performance CPU governor and I/O priority while Studio runs.
    if (c->gamemode && is_exec("/usr/bin/gamemoderun")) argv[n++] = "/usr/bin/gamemoderun";
    argv[n++] = compat; argv[n++] = "run"; argv[n++] = (char *)target;
    for (int i = 0; args && args[i] && n < 38; i++) argv[n++] = args[i];
    argv[n] = NULL;
    execv(argv[0], argv);
    char *plain[48] = {compat, "run", (char *)target};
    int m = 3;
    for (int i = 0; args && args[i] && m < 46; i++) plain[m++] = args[i];
    plain[m] = NULL;
    execv(compat, plain);
    _exit(127);
}

// ---------------------------------------------------------------- commands
static long meminfo_kb(const char *key) {
    char line[128]; long v = 0; size_t kl = strlen(key);
    FILE *f = fopen("/proc/meminfo", "r");
    while (f && fgets(line, sizeof line, f)) if (!strncmp(line, key, kl)) { v = atol(line + kl); break; }
    if (f) fclose(f);
    return v;
}

static int proc_named(const char *prefix) {
    DIR *d = opendir("/proc");
    struct dirent *e; int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], comm[64] = {0};
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(comm, sizeof comm, f) && !strncmp(comm, prefix, strlen(prefix))) found = 1;
        fclose(f);
    }
    if (d) closedir(d);
    return found;
}

// Memory the Claude desktop app (or a browser) holds, RAM + swap, in MB.
static long app_mb(const char *comm_prefix) {
    DIR *d = opendir("/proc");
    struct dirent *e; long kb = 0;
    while (d && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], comm[64] = {0};
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (fgets(comm, sizeof comm, f) && !strncmp(comm, comm_prefix, strlen(comm_prefix))) {
            char st[64], line[256];
            snprintf(st, sizeof st, "/proc/%s/status", e->d_name);
            FILE *g = fopen(st, "r");
            while (g && fgets(line, sizeof line, g))
                if (!strncmp(line, "VmRSS:", 6) || !strncmp(line, "VmSwap:", 7)) kb += atol(strchr(line, ':') + 1);
            if (g) fclose(g);
        }
        fclose(f);
    }
    if (d) closedir(d);
    return kb / 1024;
}

// 0 = never tuned, 1 = first version (swap + hotspot fix), 2 = current.
#define TUNING_LEVEL 2
static int tuning_level(void) {
    char *t = read_file("/etc/sysctl.d/90-skids-restudios.conf", NULL);
    int lvl = !t ? 0 : strstr(t, "tuning 2") ? 2 : 1;
    free(t);
    return lvl;
}

static int has_overflow_swap(void) {
    char *t = read_file("/proc/swaps", NULL);
    int yes = t && strstr(t, "/swap/swapfile");
    free(t);
    return yes;
}

// Studio peaks around 2.2 GB (RAM + swap) while a place loads. Warn when that
// won't fit, because then Linux's out-of-memory guard force-closes whole apps.
static void memory_preflight(void) {
    long free_mb = (meminfo_kb("MemAvailable:") + meminfo_kb("SwapFree:")) / 1024;
    if (!has_overflow_swap()) warn("Run 'restudio tune-system' once (or press Fix crashes in the app): it stops Linux closing Studio while places load.");
    else if (tuning_level() < TUNING_LEVEL) info("New Linux tuning is available: run 'restudio tune-system' (or use the button in the app).");
    if (free_mb >= 2300) return;
    warn("Only %ld MB of memory left (RAM + swap). Loading a place needs about 2200 MB.", free_mb);
    if (proc_named("chrome") || proc_named("firefox")) warn("Close your web browser, or Linux will force-close it (that's what closes all your tabs).");
    if (proc_named("claude-desktop") || proc_named("claude-deskto")) warn("The Claude desktop app uses ~1 GB. Claude Code in a terminal does the same MCP work with far less.");
}

static int cmd_studio(const char *uri) {
    need_compat();
    check_last_exit();
    memory_preflight();
    if (studio_running()) { warn("Studio is already open."); if (!uri) return 0; }
    Config c; load_config(&c);
    char exe[P];
    if (newest_version_file("RobloxStudioBeta.exe", exe, NULL)) {
        // First run: fetch Roblox's own installer, which installs Studio and opens it.
        char cache[P], inst[P], part[P], stage[P], staged[P];
        path_of(cache, "cache"); mkdir_p(cache);
        snprintf(inst, sizeof inst, "%s/RobloxStudioInstaller.exe", cache);
        if (!exists(inst)) {
            info("Downloading Roblox Studio's installer from Roblox…");
            snprintf(part, sizeof part, "%s.part", inst);
            if (curl_get(ROBLOX_CDN "RobloxStudioInstaller.exe", part)) { unlink(part); die("Download failed. Check your internet."); }
            rename(part, inst);
        }
        path_of(stage, "runtime/pfx/drive_c/SkidsStaging"); mkdir_p(stage);
        snprintf(staged, sizeof staged, "%s/RobloxStudioInstaller.exe", stage);
        char *cp[] = {"cp", "-f", inst, staged, NULL};
        if (run(cp, NULL)) die("Could not stage the installer.");
        set_launch_env(&c);
        ok("Installing Roblox Studio (first time only, a few minutes on a slow laptop). It opens by itself when done.");
        launch_detached(&c, staged, NULL);
    }
    int n = write_fastflags();
    ensure_self_update();
    char latest[96];
    if (uri && studio_update_pending(latest, sizeof latest))
        info("Roblox released a Studio update: it installs first (a minute or two), then your %s opens.",
             g_open_file ? "place" : "link");
    set_launch_env(&c);
    char cap[16];
    if (c.fps_cap > 0) snprintf(cap, sizeof cap, "%d", c.fps_cap); else snprintf(cap, sizeof cap, "off");
    ok("Starting Roblox Studio · profile %s · fps cap %s · %d version(s) flagged", c.profile, cap, n);
    g_check_network = 1;
    // A place file has to be passed as Studio's own launch intent; a bare path
    // is ignored and Studio just shows its start page.
    char *args[6] = {NULL};
    if (uri && g_open_file) { args[0] = "-task"; args[1] = "EditFile"; args[2] = "-localPlaceFile"; args[3] = (char *)uri; }
    else if (uri) args[0] = (char *)uri;
    launch_detached(&c, exe, args);
}

// Maps a Linux file to a path Studio (Windows) can open and save.
//  · Desktop, Documents, Downloads, Music, Pictures, Videos are already linked
//    into the Windows profile: use C:\users\<you>\Documents\... directly.
//  · Anything else: link its *folder* into C:\SkidsOpen. Linking the folder,
//    not the file, matters because Studio saves by writing a new file and
//    renaming it over the old one, which would replace a file link with a
//    copy and leave your real file unchanged.
static int cmd_open(const char *file) {
    char real[P], user[P], win[P * 2];
    if (!realpath(file, real)) die("Can't find %s", file);
    need_compat();
    if (prefix_user_dir(user)) die("Start Studio once first: restudio studio");
    const char *uname = strrchr(user, '/') + 1;
    const char *home = getenv("HOME");
    size_t hl = home ? strlen(home) : 0;
    static const char *shared[] = {"Desktop", "Documents", "Downloads", "Music", "Pictures", "Videos", NULL};
    win[0] = 0;
    for (int i = 0; home && shared[i] && !win[0]; i++) {
        size_t sl = strlen(shared[i]);
        char link[P], target[P];
        snprintf(link, sizeof link, "%s/%s", user, shared[i]);
        ssize_t n = readlink(link, target, sizeof target - 1);
        if (n <= 0) continue;
        target[n] = 0;
        size_t tl = strlen(target);
        // the profile folder must really point at ~/<Folder>, and the file be inside it
        if (strncmp(target, home, hl) || strcmp(target + hl, "/") == 0 || strncmp(target + hl + 1, shared[i], sl)) continue;
        if (!strncmp(real, target, tl) && real[tl] == '/')
            snprintf(win, sizeof win, "C:\\users\\%s\\%s\\%s", uname, shared[i], real + tl + 1);
    }
    if (!win[0]) {
        char dir[P], link_dir[P], link_path[P];
        snprintf(dir, sizeof dir, "%s", real);
        char *slash = strrchr(dir, '/');
        const char *base = slash + 1;
        char name[P];
        snprintf(name, sizeof name, "%s", real + (slash - dir) + 1);
        *slash = 0;
        if (!*dir) snprintf(dir, sizeof dir, "/");
        // a stable, readable folder name: <folder>-<hash of its full path>
        unsigned h = 2166136261u;
        for (const char *c = dir; *c; c++) h = (h ^ (unsigned char)*c) * 16777619u;
        const char *dbase = strrchr(dir, '/') ? strrchr(dir, '/') + 1 : dir;
        char linkname[P];
        snprintf(linkname, sizeof linkname, "%s-%08x", *dbase ? dbase : "root", h);
        path_of(link_dir, "runtime/pfx/drive_c/SkidsOpen"); mkdir_p(link_dir);
        snprintf(link_path, sizeof link_path, "%s/%s", link_dir, linkname);
        unlink(link_path);
        if (symlink(dir, link_path)) die("Can't link %s into Studio's drive", dir);
        snprintf(win, sizeof win, "C:\\SkidsOpen\\%s\\%s", linkname, name);
        (void)base;
    }
    for (char *c = win; *c; c++) if (*c == '/') *c = '\\';
    g_open_file = 1;
    return cmd_studio(win);
}

// --- install / update ------------------------------------------------------
static int fetch_release(char *version, size_t vsz, char *path, char *sha) {
    char tmp[P], url[512];
    path_of(tmp, "cache"); mkdir_p(tmp);
    strncat(tmp, "/latest.txt", sizeof tmp - strlen(tmp) - 1);
    if (curl_get(RELEASE_BASE "/releases/stable/latest", tmp)) return -1;
    char *v = read_file(tmp, NULL);
    if (!v) return -1;
    trim(v);
    for (char *s = v; *s; s++) if (!isdigit((unsigned char)*s) && *s != '.') { free(v); return -1; }
    snprintf(version, vsz, "%s", v);
    free(v);
    snprintf(url, sizeof url, RELEASE_BASE "/releases/stable/%s.json", version);
    path_of(tmp, "cache/release.json");
    if (curl_get(url, tmp)) return -1;
    char *j = read_file(tmp, NULL);
    if (!j) return -1;
    const char *c = strstr(j, "\"compat\"");
    int bad = !c || !json_str(c, "path", path, 256) || !json_str(c, "sha256", sha, 80)
              || strstr(path, "..") || strncmp(path, "releases/", 9);
    free(j);
    return bad ? -1 : 0;
}

static int cmd_install(int force_download) {
    mkdir_p(g_root);
    char compat_dir[P], tux[P];
    path_of(compat_dir, "compat");
    const char *home = getenv("HOME");
    snprintf(tux, sizeof tux, "%s/.tuxblox/compat/main", home ? home : "");

    if (!force_download && is_exec(tux) && !exists(compat_dir)) {
        // Reuse layer files already on disk as hard links: no download, no extra space.
        char src[P];
        snprintf(src, sizeof src, "%s/.tuxblox/compat", home);
        info("Found TuxBlox's compatibility layer on this computer, reusing it (no download).");
        char *cpal[] = {"cp", "-al", src, compat_dir, NULL};
        char *cpa[] = {"cp", "-a", src, compat_dir, NULL};
        if (run(cpal, NULL) && run(cpa, NULL)) die("Copy failed.");
        ok("Installed to %s", g_root);
        return cmd_integrate(0);
    }

    char version[64], rel[256], sha[80], url[512], arc[P], marker[P];
    info("Checking the latest compatibility layer…");
    if (fetch_release(version, sizeof version, rel, sha)) die("Couldn't read the release list. Check your internet.");
    path_of(marker, "compat/.release");
    char *have = read_file(marker, NULL);
    if (have) { trim(have); if (!strcmp(have, version) && !force_download) { ok("Already up to date (%s).", version); free(have); return 0; } free(have); }

    path_of(arc, "cache/compat.tar.zst");
    snprintf(url, sizeof url, RELEASE_BASE "/%s", rel);
    info("Downloading compatibility layer %s (about 330 MB, resumes if interrupted)…", version);
    char *dl[] = {"curl", "-fL", "--retry", "3", "--proto", "=https", "-C", "-", "-#", "-o", arc, url, NULL};
    if (run(dl, NULL)) die("Download failed. Run the same command again to resume.");

    info("Checking the download…");
    char sumf[P]; path_of(sumf, "cache/sum.txt");
    char *sum[] = {"sha256sum", arc, NULL};
    if (run(sum, sumf)) die("sha256sum failed");
    char *got = read_file(sumf, NULL);
    if (!got || strncmp(got, sha, 64)) { unlink(arc); free(got); die("Download was damaged, deleted it. Run the command again."); }
    free(got);

    char fresh[P], old[P];
    path_of(fresh, "compat.new"); path_of(old, "compat.old");
    char *rmf[] = {"rm", "-rf", fresh, NULL}; run(rmf, NULL);
    mkdir_p(fresh);
    info("Unpacking…");
    char *tar[] = {"tar", "--zstd", "-xf", arc, "-C", fresh, NULL};
    if (run(tar, NULL)) die("Unpacking failed (is zstd installed?)");
    char *rmo[] = {"rm", "-rf", old, NULL}; run(rmo, NULL);
    if (exists(compat_dir) && rename(compat_dir, old)) die("Couldn't replace the old layer.");
    if (rename(fresh, compat_dir)) die("Couldn't move the new layer into place.");
    run(rmo, NULL);
    char mk[P]; snprintf(mk, sizeof mk, "%s/.release", compat_dir);
    char vline[80]; snprintf(vline, sizeof vline, "%s\n", version);
    write_file(mk, vline);
    unlink(arc);
    ok("Compatibility layer %s installed.", version);
    if (!force_download) return cmd_integrate(0);
    return 0;
}

// --- MCP gateway -----------------------------------------------------------
// Bridges an MCP client's stdio to Roblox's StudioMCP.exe running through the
// layer. It also fixes one handshake problem: when the client asks for an MCP
// protocol version and Studio answers with a newer one the client rejects,
// the answer is rewritten to the version the client asked for.
typedef struct { char *b; size_t n, cap; } Buf;
static void buf_add(Buf *x, const char *d, size_t n) {
    if (x->n + n + 1 > x->cap) {
        size_t nc = x->cap ? x->cap : 65536;
        while (nc < x->n + n + 1) nc *= 2;
        char *nb = realloc(x->b, nc);
        if (!nb) die("out of memory");
        x->b = nb; x->cap = nc;
    }
    memcpy(x->b + x->n, d, n); x->n += n; x->b[x->n] = 0;
}
static int write_all(int fd, const char *d, size_t n) {
    while (n) { ssize_t w = write(fd, d, n); if (w < 0) { if (errno == EINTR) continue; return -1; } d += w; n -= w; }
    return 0;
}

static char g_want_ver[64];
static int g_fixed;

static void client_line(char *line) {
    if (g_want_ver[0] || !strstr(line, "\"initialize\"")) return;
    char method[32];
    if (json_str(line, "method", method, sizeof method) && !strcmp(method, "initialize"))
        json_str(line, "protocolVersion", g_want_ver, sizeof g_want_ver);
}

// Returns a newly built line if it was rewritten, else NULL.
static char *server_line(const char *line, size_t len) {
    if (g_fixed || !g_want_ver[0] || !strstr(line, "\"result\"")) return NULL;
    const char *k = strstr(line, "\"protocolVersion\"");
    if (!k) return NULL;
    char got[64];
    const char *end = json_str(k, "protocolVersion", got, sizeof got);
    g_fixed = 1;
    if (!end || !strcmp(got, g_want_ver)) return NULL;
    const char *vstart = end - 1 - strlen(got); // opening of the value text
    size_t head = vstart - line, tail = len - (end - 1 - line);
    char *out = malloc(head + strlen(g_want_ver) + tail + 1);
    if (!out) return NULL;
    memcpy(out, line, head);
    strcpy(out + head, g_want_ver);
    memcpy(out + head + strlen(g_want_ver), end - 1, tail);
    out[head + strlen(g_want_ver) + tail] = 0;
    fprintf(stderr, "restudio: Studio answered MCP %s, using %s that the client asked for\n", got, g_want_ver);
    return out;
}

static void pump_lines(Buf *b, int out_fd, int from_client) {
    char *start = b->b, *nl;
    while ((nl = memchr(start, '\n', b->n - (start - b->b)))) {
        size_t len = nl - start + 1;
        char save = nl[1]; nl[1] = 0;
        char *fixed = NULL;
        if (from_client) client_line(start); else fixed = server_line(start, len);
        nl[1] = save;
        if (fixed) { write_all(out_fd, fixed, strlen(fixed)); free(fixed); }
        else write_all(out_fd, start, len);
        start = nl + 1;
    }
    size_t rest = b->n - (start - b->b);
    memmove(b->b, start, rest); b->n = rest;
}

static volatile pid_t g_mcp_group;

// Closes this gateway's Studio MCP server. Wine starts each Windows program in
// a session of its own, so a process-group kill can't reach StudioMCP.exe;
// instead every process started here carries RESTUDIO_MCP_GATEWAY=<our pid>
// in its environment, and exactly those are closed. Studio and the shared
// wineserver were started elsewhere and never carry the tag.
static int signal_tagged(int sig) {
    char tag[64];
    int len = snprintf(tag, sizeof tag, "RESTUDIO_MCP_GATEWAY=%ld", (long)getpid());
    int found = 0;
    DIR *d = opendir("/proc");
    struct dirent *e;
    static char env[65536];
    while (d && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        pid_t p = (pid_t)atol(e->d_name);
        if (p == getpid()) continue;
        char path[64];
        snprintf(path, sizeof path, "/proc/%s/environ", e->d_name);
        int fd = open(path, O_RDONLY);
        if (fd < 0) continue;
        ssize_t n = read(fd, env, sizeof env - 1);
        close(fd);
        for (ssize_t i = 0; n > len && i + len <= n; i += strlen(env + i) + 1)
            if (!memcmp(env + i, tag, len) && (env[i + len] == 0)) { kill(p, sig); found++; break; }
    }
    if (d) closedir(d);
    return found;
}

static void stop_mcp_group(pid_t pid) {
    int st;
    signal_tagged(SIGTERM);
    for (int i = 0; i < 20; i++) {
        waitpid(pid, &st, WNOHANG);
        if (!signal_tagged(0)) return;
        usleep(100000);
    }
    signal_tagged(SIGKILL);
    waitpid(pid, &st, WNOHANG);
}

static void on_mcp_signal(int sig) {
    signal_tagged(SIGTERM);
    _exit(128 + sig);
}

static int cmd_mcp(int argc, char **argv) {
    need_compat();
    char exe[P];
    if (newest_version_file("StudioMCP.exe", exe, NULL))
        die("Roblox's Studio MCP server isn't installed. Open Studio (restudio studio), then Assistant → … → Manage MCP Servers → Enable Studio as MCP server.");
    Config c; load_config(&c);
    set_launch_env(&c);
    setenv("TUXBLOX_LOG", "-1", 1); // stdout is the protocol: keep the layer silent
    char tagv[32]; snprintf(tagv, sizeof tagv, "%ld", (long)getpid());
    setenv("RESTUDIO_MCP_GATEWAY", tagv, 1);
    signal(SIGPIPE, SIG_IGN);

    int to_child[2], from_child[2];
    if (pipe(to_child) || pipe(from_child)) die("pipe failed");
    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid == 0) {
        dup2(to_child[0], 0); dup2(from_child[1], 1);
        close(to_child[0]); close(to_child[1]); close(from_child[0]); close(from_child[1]);
        char compat[P]; compat_main(compat);
        char **args = calloc(argc + 5, sizeof *args);
        int i = 0;
        // --immediate: start beside a running Studio without waiting for the
        // shared prefix to drain (what TuxBlox's own gateway does).
        args[i++] = compat; args[i++] = "run"; args[i++] = "--immediate"; args[i++] = exe;
        for (int a = 0; a < argc; a++) args[i++] = argv[a];
        execv(compat, args);
        _exit(127);
    }
    g_mcp_group = pid;
    signal(SIGTERM, on_mcp_signal); signal(SIGINT, on_mcp_signal); signal(SIGHUP, on_mcp_signal);
    close(to_child[0]); close(from_child[1]);
    int child_in = to_child[1], child_out = from_child[0];
    Buf cb = {0}, sb = {0};
    char tmp[65536];
    struct pollfd fds[2] = {{0, POLLIN, 0}, {child_out, POLLIN, 0}};
    int stdin_open = 1;
    long waited_ms = 0;
    for (;;) {
        fds[0].fd = stdin_open ? 0 : -1;
        // Once the client has gone, give the server 3 s to finish, then close it.
        int pr = poll(fds, 2, stdin_open ? -1 : 250);
        if (pr < 0) { if (errno == EINTR) continue; break; }
        if (pr == 0) { if ((waited_ms += 250) >= 3000) break; continue; }
        if (stdin_open && (fds[0].revents & (POLLIN | POLLHUP | POLLERR))) {
            ssize_t r = read(0, tmp, sizeof tmp);
            if (r <= 0) {
                if (cb.n) write_all(child_in, cb.b, cb.n);
                close(child_in); stdin_open = 0;
            } else { buf_add(&cb, tmp, r); pump_lines(&cb, child_in, 1); }
        }
        if (fds[1].revents & (POLLIN | POLLHUP | POLLERR)) {
            ssize_t r = read(child_out, tmp, sizeof tmp);
            if (r <= 0) { if (sb.n) write_all(1, sb.b, sb.n); break; }
            buf_add(&sb, tmp, r); pump_lines(&sb, 1, 0);
        }
    }
    if (stdin_open) close(child_in);
    stop_mcp_group(pid);
    return 0;
}

static int cmd_mcp_setup(void) {
    // Register with Claude Code (user scope). Uses the official CLI when present.
    char *claude_rm[] = {"claude", "mcp", "remove", "--scope", "user", "roblox-studio", NULL};
    char *claude_add[] = {"claude", "mcp", "add", "--scope", "user", "roblox-studio", "--", g_self, "mcp", NULL};
    int done = 0;
    if (run((char *[]){"sh", "-c", "command -v claude >/dev/null", NULL}, NULL) == 0) {
        run(claude_rm, "/dev/null");
        done = run(claude_add, NULL) == 0;
    }
    if (!done) {
        static const char *py =
            "import json,os,shutil,sys\n"
            "p=os.path.expanduser('~/.claude.json'); d={}\n"
            "if os.path.exists(p):\n"
            "  d=json.load(open(p)); shutil.copy2(p,p+'.restudio-backup')\n"
            "d.setdefault('mcpServers',{})['roblox-studio']={'type':'stdio','command':sys.argv[1],'args':['mcp'],'env':{}}\n"
            "t=p+'.restudio-tmp'; json.dump(d,open(t,'w'),indent=2); os.replace(t,p)\n";
        char *argv[] = {"python3", "-I", "-c", (char *)py, g_self, NULL};
        done = run(argv, NULL) == 0;
    }
    if (!done) {
        warn("Couldn't edit Claude's settings automatically. Add this to your MCP client config:");
        printf("{ \"mcpServers\": { \"roblox-studio\": { \"command\": \"%s\", \"args\": [\"mcp\"] } } }\n", g_self);
        return 1;
    }
    ok("Claude Code is connected to Roblox Studio (server name: roblox-studio).");
    // Turn on Studio's own "Enable Studio as MCP server" switch. It lives in
    // AssistantSettings/<userId>.json, which Studio rewrites while it runs, so
    // this is only done when Studio is closed.
    int switched = 0;
    char user[P];
    if (!studio_running() && prefix_user_dir(user) == 0) {
        static const char *py =
            "import glob,json,os,sys\n"
            "n=0\n"
            "for p in glob.glob(os.path.join(sys.argv[1],'AppData/Local/Roblox/AssistantSettings/*.json')):\n"
            "  try: d=json.load(open(p))\n"
            "  except Exception: continue\n"
            "  if (d.get('mcp-server') or {}).get('enabled') is True: n+=1; continue\n"
            "  d.setdefault('mcp-server',{})['enabled']=True\n"
            "  t=p+'.tmp'; json.dump(d,open(t,'w')); os.replace(t,p); n+=1\n"
            "sys.exit(0 if n else 3)\n";
        char *argv[] = {"python3", "-I", "-c", (char *)py, user, NULL};
        switched = run(argv, NULL) == 0;
    }
    if (switched) ok("Turned on \"Enable Studio as MCP server\" in Studio.");
    else printf("\nOne-time step inside Studio: Assistant → … → Manage MCP Servers →\n"
                "turn on \"Enable Studio as MCP server\" (or close Studio and run this again).\n");
    printf("Open a place and keep Studio open while Claude works, then restart Claude Code.\n"
           "Other MCP clients: command \"%s\", args [\"mcp\"].\n", g_self);
    return 0;
}

// --- status / doctor / stop -------------------------------------------------
static long rss_kb(const char *pid) {
    char p[64], line[256]; long kb = 0;
    snprintf(p, sizeof p, "/proc/%s/status", pid);
    FILE *f = fopen(p, "r");
    if (!f) return 0;
    while (fgets(line, sizeof line, f))
        if (!strncmp(line, "VmRSS:", 6) || !strncmp(line, "VmSwap:", 7)) kb += atol(strchr(line, ':') + 1);
    fclose(f);
    return kb;
}

static int cmd_status(int as_notify) {
    long studio = 0, web = 0, mcp = 0, layer = 0, claude = 0;
    DIR *d = opendir("/proc");
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        char p[64], comm[64] = {0};
        snprintf(p, sizeof p, "/proc/%s/comm", e->d_name);
        FILE *f = fopen(p, "r");
        if (!f) continue;
        if (!fgets(comm, sizeof comm, f)) comm[0] = 0;
        fclose(f);
        comm[strcspn(comm, "\n")] = 0;
        long kb = rss_kb(e->d_name);
        if (cmdline_has(e->d_name, "RobloxStudioBeta.exe")) studio += kb;
        else if (strstr(comm, "WebKit") || strstr(comm, "webview2")) web += kb;
        else if (cmdline_has(e->d_name, "StudioMCP.exe")) mcp += kb;
        else if (!strcmp(comm, "wineserver") || !strcmp(comm, "main") || strstr(comm, ".exe")) layer += kb;
        else if (!strncmp(comm, "claude", 6)) claude += kb;
    }
    if (d) closedir(d);
    FILE *m = fopen("/proc/meminfo", "r");
    long total = 0, avail = 0, stot = 0, sfree = 0; char line[128];
    while (m && fgets(line, sizeof line, m)) {
        if (!strncmp(line, "MemTotal:", 9)) total = atol(line + 9);
        if (!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
        if (!strncmp(line, "SwapTotal:", 10)) stot = atol(line + 10);
        if (!strncmp(line, "SwapFree:", 9)) sfree = atol(line + 9);
    }
    if (m) fclose(m);
    char out[1024];
    int n = snprintf(out, sizeof out,
        "Memory in use (RAM + swap):\n"
        "  Roblox Studio        %6ld MB\n"
        "  Studio web panels    %6ld MB\n"
        "  Studio MCP server    %6ld MB\n"
        "  Layer helpers        %6ld MB\n"
        "  Claude               %6ld MB\n"
        "  restudio itself           0 MB  (it exits after launching)\n"
        "  System: %ld MB free of %ld MB · swap %ld of %ld MB used\n",
        studio / 1024, web / 1024, mcp / 1024, layer / 1024, claude / 1024,
        avail / 1024, total / 1024, (stot - sfree) / 1024, stot / 1024);
    if (stot && sfree * 10 < stot && n > 0 && (size_t)n < sizeof out)
        snprintf(out + n, sizeof out - n, "  ! Swap is almost full: Linux will soon close an app. Close your browser or the Claude app.\n");
    if (as_notify) notify(stot && sfree * 10 < stot ? "critical" : "low", out);
    else fputs(out, stdout);
    return 0;
}

static int cmd_stop(void) {
    char ws[P], pfx[P];
    path_of(ws, "compat/files/bin/wineserver");
    path_of(pfx, "runtime/pfx");
    if (!is_exec(ws)) die("Not installed.");
    setenv("WINEPREFIX", pfx, 1);
    char *argv[] = {ws, "-k", NULL};
    run(argv, NULL);
    ok("Stopped Roblox Studio and everything it started.");
    return 0;
}

static int cmd_doctor(void) {
    char p[P], exe[P];
    Config c; load_config(&c);
    compat_main(p);
    if (is_exec(p)) ok("Compatibility layer installed"); else warn("Layer missing: run 'restudio install'");
    if (newest_version_file("RobloxStudioBeta.exe", exe, NULL) == 0) ok("Roblox Studio installed"); else warn("Studio not installed yet: run 'restudio studio'");
    if (newest_version_file("StudioMCP.exe", exe, NULL) == 0) ok("Roblox Studio MCP server present"); else warn("StudioMCP.exe missing: enable it in Studio (Assistant → … → Manage MCP Servers)");
    if (exists("/dev/ntsync")) ok("NTSYNC available (faster)"); else warn("No /dev/ntsync: kernel 6.14+ is faster");
    int zram = 0; char *sw = read_file("/proc/swaps", NULL);
    if (sw) { zram = strstr(sw, "zram") != NULL; free(sw); }
    if (zram) ok("zram swap on"); else warn("No zram swap: strongly recommended on 4 GB RAM");
    sw = read_file("/proc/swaps", NULL);
    if (sw && strstr(sw, "/swap/swapfile")) ok("Overflow swap file on (apps won't be force-closed as early)");
    else warn("No overflow swap: run 'restudio tune-system' once so Linux stops closing apps when memory runs out");
    free(sw);
    int u = udp_works();
    if (u == 1) ok("Network lets Team Create through (UDP works)");
    else if (u == 0) warn("This network blocks UDP: Team Create places won't open here (local .rbxl files will)");
    else info("Offline: can't check the network");
    if (tuning_level() >= TUNING_LEVEL) ok("Linux tuning is up to date");
    else if (tuning_level() > 0) warn("Newer Linux tuning available: run 'restudio tune-system'");
    char *ops = read_file("/sys/kernel/sched_ext/root/ops", NULL);
    if (ops) { trim(ops); ok("CPU scheduler: %s", ops); free(ops); }
    if (is_exec("/usr/bin/gamemoderun")) ok("GameMode installed (used while Studio runs)");
    else info("Optional: install 'gamemode' for a faster CPU while Studio runs");
    char de[P]; snprintf(de, sizeof de, "%s/.local/share/applications/" APP_ID ".desktop", getenv("HOME"));
    if (exists(de)) ok("Installed as an app"); else warn("Not in your app menu yet: run 'restudio integrate'");
    char *z[] = {"sh", "-c", "command -v zstd >/dev/null && command -v curl >/dev/null", NULL};
    if (run(z, NULL) == 0) ok("curl and zstd found"); else warn("Install curl and zstd");
    printf("Profile %s · fps cap %d · vsync %d · parallel shaders %d · web panel GPU %d · priority %d · gamemode %d\n",
           c.profile, c.fps_cap, c.vsync, c.parallel_shaders, c.webview_gpu, c.priority, c.gamemode);
    printf("Data: %s\nSettings: %s/config\n", g_root, g_conf_dir);
    return 0;
}

static int cmd_profile(const char *name) {
    char path[P];
    Config c; load_config(&c);
    snprintf(path, sizeof path, "%s/config", g_conf_dir);
    if (!name) { printf("Profile: %s  (choices: potato, low, normal)\n", c.profile); return 0; }
    if (strcmp(name, "potato") && strcmp(name, "low") && strcmp(name, "normal")) die("Choose potato, low or normal.");
    char *text = read_file(path, NULL);
    if (!text) die("Can't read %s", path);
    Buf out = {0};
    int replaced = 0;
    for (char *line = strtok(text, "\n"); line; line = strtok(NULL, "\n")) {
        char tmp[512]; snprintf(tmp, sizeof tmp, "%s", line); trim(tmp);
        if (!replaced && !strncmp(tmp, "profile", 7) && strchr(tmp, '=')) {
            char nl[64]; snprintf(nl, sizeof nl, "profile = %s", name);
            buf_add(&out, nl, strlen(nl)); replaced = 1;
        } else buf_add(&out, line, strlen(line));
        buf_add(&out, "\n", 1);
    }
    if (!replaced) { char nl[64]; snprintf(nl, sizeof nl, "profile = %s\n", name); buf_add(&out, nl, strlen(nl)); }
    write_file(path, out.b);
    ok("Profile is now %s. Used the next time Studio starts.", name);
    return 0;
}

// ---------------------------------------------------------------- network check
// Team Create (and playtesting with a server) talk to Roblox over UDP. Some
// networks, school ones especially, block UDP while web traffic still works,
// so Studio sits on "connecting" and then fails to open the place. One STUN
// request (a single small UDP round trip) tells whether UDP gets out.
static int stun_once(const char *host, const char *port, int timeout_ms) {
    struct addrinfo hints = {0}, *ai = NULL;
    hints.ai_family = AF_INET; hints.ai_socktype = SOCK_DGRAM;
    if (getaddrinfo(host, port, &hints, &ai) || !ai) return -1; // no DNS: can't tell
    int fd = socket(ai->ai_family, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    int ok = 0;
    if (fd >= 0) {
        unsigned char req[20] = {0x00, 0x01, 0x00, 0x00, 0x21, 0x12, 0xA4, 0x42};
        for (int i = 8; i < 20; i++) req[i] = (unsigned char)(rand() & 0xff);
        if (sendto(fd, req, sizeof req, 0, ai->ai_addr, ai->ai_addrlen) == (ssize_t)sizeof req) {
            struct pollfd pf = {fd, POLLIN, 0};
            unsigned char buf[512];
            if (poll(&pf, 1, timeout_ms) > 0 && recv(fd, buf, sizeof buf, 0) >= 20 && buf[0] == 0x01 && buf[1] == 0x01) ok = 1;
        }
        close(fd);
    }
    freeaddrinfo(ai);
    return ok;
}

// 1 = UDP works, 0 = blocked, -1 = offline / unknown
static int udp_works(void) {
    srand((unsigned)time(NULL) ^ (unsigned)getpid());
    int a = stun_once("stun.cloudflare.com", "3478", 1500);
    if (a == 1) return 1;
    int b = stun_once("stun.l.google.com", "19302", 1500);
    if (b == 1) return 1;
    return (a == -1 && b == -1) ? -1 : 0;
}

static int cmd_netcheck(void) {
    int u = udp_works();
    printf("udp=%d\n", u);
    if (isatty(1)) {
        if (u == 1) ok("This network lets Team Create through.");
        else if (u == 0) warn("This network blocks UDP, which Team Create needs: shared places won't open here.\n"
                              "  Local .rbxl files still open. For Team Create, use a different network (like your phone's hotspot).");
        else warn("Offline, or DNS isn't working.");
    }
    return u == 1 ? 0 : 1;
}

// Did the last Studio session fail to open a place because it couldn't connect?
static int last_open_failed_network(void) {
    char user[P], logs[P], newest[P] = "";
    time_t best = 0;
    if (prefix_user_dir(user)) return 0;
    snprintf(logs, sizeof logs, "%s/AppData/Local/Roblox/logs", user);
    DIR *d = opendir(logs);
    struct dirent *e;
    while (d && (e = readdir(d))) {
        if (!strstr(e->d_name, "_Studio_")) continue;
        char f[P]; struct stat st;
        snprintf(f, sizeof f, "%s/%s", logs, e->d_name);
        if (stat(f, &st) == 0 && st.st_mtime > best) { best = st.st_mtime; snprintf(newest, sizeof newest, "%s", f); }
    }
    if (d) closedir(d);
    if (!*newest) return 0;
    char *t = read_file(newest, NULL);
    int failed = t && strstr(t, "Open Place failure") && strstr(t, "Connection error");
    free(t);
    return failed;
}

// ---------------------------------------------------------------- home window
// Facts for the home window, one key=value per line.
static int cmd_info(void) {
    Config c; load_config(&c);
    char exe[P], dir[P], comp[P], rel[P], user[P];
    int installed = newest_version_file("RobloxStudioBeta.exe", exe, dir) == 0;
    compat_main(comp);
    path_of(rel, "compat/.release");
    char *r = read_file(rel, NULL); if (r) trim(r);
    int mcp = 0;
    if (prefix_user_dir(user) == 0) {
        char ad[P]; snprintf(ad, sizeof ad, "%s/AppData/Local/Roblox/AssistantSettings", user);
        DIR *d = opendir(ad); struct dirent *e;
        while (d && (e = readdir(d))) {
            if (!strstr(e->d_name, ".json")) continue;
            char f[P]; snprintf(f, sizeof f, "%s/%s", ad, e->d_name);
            char *t = read_file(f, NULL);
            if (t) { char *m = strstr(t, "\"mcp-server\""); if (m && strstr(m, "true") && strstr(m, "true") < m + 60) mcp = 1; free(t); }
        }
        if (d) closedir(d);
    }
    const char *slash = strrchr(dir, '/');
    printf("version=%s\nlayer_installed=%d\nlayer_release=%s\nstudio_installed=%d\nstudio_version=%s\n"
           "studio_running=%d\nprofile=%s\nmem_free_mb=%ld\nswap_free_mb=%ld\nmcp_enabled=%d\n"
           "root=%s\nconfig=%s/config\noverflow_swap=%d\nclaude_app_mb=%ld\nbrowser_mb=%ld\n"
           "tuning=%d\ntuning_latest=%d\nlast_open_failed_network=%d\n",
           VERSION, is_exec(comp), r ? r : "", installed, installed && slash ? slash + 1 : "",
           studio_running(), c.profile, meminfo_kb("MemAvailable:") / 1024, meminfo_kb("SwapFree:") / 1024,
           mcp, g_root, g_conf_dir, has_overflow_swap(), app_mb("claude-desktop"),
           app_mb("chrome") + app_mb("firefox") + app_mb("Isolated Web") + app_mb("zen"),
           tuning_level(), TUNING_LEVEL, last_open_failed_network());
    free(r);
    return 0;
}

// The app menu opens the home window when there's a screen and it's installed.
static int open_home(void) {
    char home[P];
    snprintf(home, sizeof home, "%s", g_self);
    char *sl = strrchr(home, '/');
    if (!sl) return -1;
    snprintf(sl + 1, sizeof home - (size_t)(sl + 1 - home), "restudio-home");
    const char *w = getenv("WAYLAND_DISPLAY"), *x = getenv("DISPLAY");
    if (!is_exec(home) || (!(w && *w) && !(x && *x))) return -1;
    char *argv[] = {home, NULL};
    execv(home, argv);
    return -1;
}

// ---------------------------------------------------------------- desktop app
static const char *k_mime_types[] = {
    "x-scheme-handler/roblox-studio", "x-scheme-handler/roblox-studio-auth",
    "application/x-roblox-place", "application/x-roblox-place+xml", "application/x-roblox-model", NULL};

static const char *k_mime_xml =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
    "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
    "  <mime-type type=\"application/x-roblox-place\">\n"
    "    <comment>Roblox place</comment><glob pattern=\"*.rbxl\"/>\n"
    "    <icon name=\"" APP_ID "\"/>\n"
    "  </mime-type>\n"
    "  <mime-type type=\"application/x-roblox-place+xml\">\n"
    "    <comment>Roblox place (XML)</comment><glob pattern=\"*.rbxlx\"/>\n"
    "    <icon name=\"" APP_ID "\"/>\n"
    "  </mime-type>\n"
    "  <mime-type type=\"application/x-roblox-model\">\n"
    "    <comment>Roblox model</comment><glob pattern=\"*.rbxm\"/><glob pattern=\"*.rbxmx\"/>\n"
    "    <icon name=\"" APP_ID "\"/>\n"
    "  </mime-type>\n"
    "</mime-info>\n";

static void quiet_run(char *const argv[]) { if (is_exec(argv[0]) || argv[0][0] != '/') run(argv, "/dev/null"); }

// Installs ReStudios as a desktop app: logo, menu entry with actions, and the
// handlers for Roblox sign-in links, "Edit in Studio" links and place files.
static int cmd_integrate(int remove) {
    const char *home = getenv("HOME");
    const char *xdg = getenv("XDG_DATA_HOME");
    char data[P], apps[P], icons[P], mime[P], file[P];
    if (xdg && xdg[0] == '/') snprintf(data, sizeof data, "%s", xdg);
    else snprintf(data, sizeof data, "%s/.local/share", home);
    snprintf(apps, sizeof apps, "%s/applications", data);
    snprintf(icons, sizeof icons, "%s/icons/hicolor/scalable/apps", data);
    snprintf(mime, sizeof mime, "%s/mime/packages", data);
    char desktop[P], svg[P], xml[P];
    snprintf(desktop, sizeof desktop, "%s/" APP_ID ".desktop", apps);
    snprintf(svg, sizeof svg, "%s/" APP_ID ".svg", icons);
    snprintf(xml, sizeof xml, "%s/" APP_ID ".xml", mime);

    if (remove) {
        unlink(desktop); unlink(svg); unlink(xml);
        ok("Removed " APP_NAME " from your apps. Your Studio and settings are kept.");
    } else {
        mkdir_p(apps); mkdir_p(icons); mkdir_p(mime);
        if (write_file(svg, k_icon_svg)) die("Couldn't write %s", svg);
        if (write_file(xml, k_mime_xml)) die("Couldn't write %s", xml);
        char text[P * 3];
        snprintf(text, sizeof text,
            "[Desktop Entry]\n"
            "Type=Application\n"
            "Name=" APP_NAME "\n"
            "GenericName=Roblox Studio\n"
            "Comment=Roblox Studio on Linux, super light\n"
            "Exec=\"%s\" launch %%u\n"
            "Icon=" APP_ID "\n"
            "Terminal=false\n"
            "StartupNotify=true\n"
            "StartupWMClass=robloxstudiobeta.exe\n"
            "Categories=Development;IDE;\n"
            "Keywords=roblox;studio;rbxl;luau;mcp;\n"
            "MimeType=x-scheme-handler/roblox-studio;x-scheme-handler/roblox-studio-auth;"
            "application/x-roblox-place;application/x-roblox-place+xml;application/x-roblox-model;\n"
            "Actions=studio;memory;stop;settings;\n\n"
            "[Desktop Action studio]\nName=Launch Studio now\nExec=\"%s\" studio\n\n"
            "[Desktop Action memory]\nName=Memory use\nExec=\"%s\" status --notify\n\n"
            "[Desktop Action stop]\nName=Force close Studio\nExec=\"%s\" stop\n\n"
            "[Desktop Action settings]\nName=Settings\nExec=xdg-open \"%s/config\"\n",
            g_self, g_self, g_self, g_self, g_conf_dir);
        if (write_file(desktop, text)) die("Couldn't write %s", desktop);
        for (int i = 0; k_mime_types[i]; i++) {
            char *def[] = {"xdg-mime", "default", APP_ID ".desktop", (char *)k_mime_types[i], NULL};
            quiet_run(def);
        }
    }
    char mimedir[P]; snprintf(mimedir, sizeof mimedir, "%s/mime", data);
    char *upm[] = {"update-mime-database", mimedir, NULL}; quiet_run(upm);
    char *upd[] = {"update-desktop-database", apps, NULL}; quiet_run(upd);
    char hicolor[P]; snprintf(hicolor, sizeof hicolor, "%s/icons/hicolor", data);
    snprintf(file, sizeof file, "%s/index.theme", hicolor);
    if (exists(file)) { char *gtk[] = {"gtk-update-icon-cache", "-f", "-t", hicolor, NULL}; quiet_run(gtk); }
    if (!remove) {
        ok(APP_NAME " is now an app: find it in your app menu.");
        info("Roblox sign-in links, \"Edit in Studio\" buttons and .rbxl/.rbxlx files now open in ReStudios.");
    }
    return 0;
}

// --- one-time system tuning (needs your password) ----------------------------
// Adds a low-priority swap file on disk as overflow behind zram. Linux's
// out-of-memory guard closes apps when swap is 90% full; with overflow space
// it rarely gets there, so Studio, your browser and Claude stop being closed.
static int g_pause;
static int cmd_tune_system(int undo, const char *size) {
    if (!isatty(0)) {
        // Started from the app: reopen in a terminal, which can ask for the password.
        const char *terms[] = {"kitty", "alacritty", "foot", "konsole", "gnome-terminal", "xterm", NULL};
        for (int i = 0; terms[i]; i++) {
            char t[P];
            snprintf(t, sizeof t, "/usr/bin/%s", terms[i]);
            if (!is_exec(t)) continue;
            char *argv[] = {t, "-e", g_self, "tune-system", undo ? "--undo" : (char *)(size ? size : "4G"), "--pause", NULL};
            if (!strcmp(terms[i], "gnome-terminal")) argv[1] = "--";
            execv(t, argv);
        }
        die("Open a terminal and run: restudio tune-system");
    }
    char gb[16];
    snprintf(gb, sizeof gb, "%s", size && *size ? size : "4G");
    for (char *c = gb; *c; c++) if (!isdigit((unsigned char)*c) && !(c[1] == 0 && (*c == 'G' || *c == 'g'))) die("Size looks like 4G or 6G.");
    const char *script_add =
        "set -e\n"
        "# 1. Overflow swap behind zram\n"
        "fs=$(findmnt -no FSTYPE /)\n"
        "if swapon --show=NAME --noheadings | grep -qx /swap/swapfile; then :; elif [ \"$fs\" = btrfs ]; then\n"
        "  [ -d /swap ] || btrfs subvolume create /swap\n"
        "  [ -f /swap/swapfile ] || btrfs filesystem mkswapfile --size \"$1\" /swap/swapfile\n"
        "else\n"
        "  mkdir -p /swap\n"
        "  if [ ! -f /swap/swapfile ]; then fallocate -l \"$1\" /swap/swapfile; chmod 600 /swap/swapfile; mkswap /swap/swapfile; fi\n"
        "fi\n"
        "swapon --show=NAME --noheadings | grep -qx /swap/swapfile || swapon -p 10 /swap/swapfile\n"
        "grep -q '^/swap/swapfile ' /etc/fstab || echo '/swap/swapfile none swap defaults,pri=10 0 0' >> /etc/fstab\n"
        "# 2. Kernel settings: hotspot fix, earlier background reclaim\n"
        "printf '# #1 Skids ReStudios tuning 2\\nnet.ipv4.tcp_mtu_probing = 1\\nvm.watermark_scale_factor = 125\\n' > /etc/sysctl.d/90-skids-restudios.conf\n"
        "sysctl -q -p /etc/sysctl.d/90-skids-restudios.conf\n"
        "# 3. Huge pages only for programs that ask for them\n"
        "printf 'w /sys/kernel/mm/transparent_hugepage/enabled - - - - madvise\\n' > /etc/tmpfiles.d/skids-restudios.conf\n"
        "echo madvise > /sys/kernel/mm/transparent_hugepage/enabled || true\n"
        "# 4. ananicy: give the layer's wineserver the boost Wine's normally gets\n"
        "if [ -d /etc/ananicy.d ]; then\n"
        "  printf '# #1 Skids ReStudios: the layer renames wineserver\\n{ \"name\": \"tuxblox-server\", \"type\": \"LowLatency_RT\" }\\n' > /etc/ananicy.d/skids-restudios.rules\n"
        "  systemctl try-restart ananicy-cpp.service 2>/dev/null || true\n"
        "fi\n"
        "# 5. LAVD CPU scheduler (only if installed and not configured by you)\n"
        "if [ -x /usr/bin/scx_loader ] && [ -x /usr/bin/scx_lavd ] && [ ! -f /etc/scx_loader.toml ]; then\n"
        "  printf '# Written by #1 Skids ReStudios (restudio tune-system --undo removes it)\\ndefault_sched = \"scx_lavd\"\\ndefault_mode = \"Auto\"\\n' > /etc/scx_loader.toml\n"
        "  systemctl enable scx_loader.service >/dev/null 2>&1\n"
        "  systemctl restart scx_loader.service\n"
        "fi\n"
        "echo 'Done.'; swapon --show\n"
        "[ -r /sys/kernel/sched_ext/root/ops ] && echo \"CPU scheduler: $(cat /sys/kernel/sched_ext/root/ops)\" || true\n";
    const char *script_undo =
        "set -e\n"
        "swapoff /swap/swapfile 2>/dev/null || true\n"
        "sed -i '\\#^/swap/swapfile #d' /etc/fstab\n"
        "rm -f /swap/swapfile\n"
        "if [ \"$(findmnt -no FSTYPE /)\" = btrfs ] && [ -d /swap ]; then btrfs subvolume delete /swap; else rmdir /swap 2>/dev/null || true; fi\n"
        "rm -f /etc/sysctl.d/90-skids-restudios.conf\n"
        "sysctl -q -w net.ipv4.tcp_mtu_probing=0 vm.watermark_scale_factor=10\n"
        "rm -f /etc/tmpfiles.d/skids-restudios.conf\n"
        "echo always > /sys/kernel/mm/transparent_hugepage/enabled || true\n"
        "if [ -f /etc/ananicy.d/skids-restudios.rules ]; then rm -f /etc/ananicy.d/skids-restudios.rules; systemctl try-restart ananicy-cpp.service 2>/dev/null || true; fi\n"
        "if grep -qs 'Skids ReStudios' /etc/scx_loader.toml; then\n"
        "  rm -f /etc/scx_loader.toml\n"
        "  systemctl disable --now scx_loader.service >/dev/null 2>&1 || true\n"
        "fi\n"
        "echo 'Removed.'; swapon --show\n";
    if (undo) {
        printf("This undoes everything 'restudio tune-system' set up: the overflow swap file,\n"
               "the kernel settings, the huge-pages setting, the ananicy rule and the LAVD\n"
               "scheduler (only if ReStudios turned it on).\n");
    } else {
        long avail = 0;
        char *df[] = {"sh", "-c", "df -Pk / | awk 'NR==2{print $4}'", NULL};
        char out[P]; path_of(out, "cache/df.txt"); mkdir_p(g_root); { char c2[P]; path_of(c2, "cache"); mkdir_p(c2); }
        if (run(df, out) == 0) { char *t = read_file(out, NULL); if (t) { avail = atol(t) / 1024 / 1024; free(t); } }
        printf("This tunes Linux for Studio on a low-memory laptop:\n\n"
               "  · a %s overflow swap file at /swap/swapfile, used only after zram is full,\n"
               "    so Linux stops closing apps when memory runs out (skipped if present)\n"
               "  · TCP MTU probing, so Studio doesn't hang on phone hotspots\n"
               "  · earlier background memory reclaim (fewer freezes when RAM fills up)\n"
               "  · huge pages only for programs that ask for them (less wasted memory)\n"
               "  · ananicy: Studio's wineserver gets the priority boost Wine's normally has\n"
               "  · the LAVD CPU scheduler, which keeps Studio and typing smooth when both\n"
               "    cores are busy (only if installed and you haven't set one up)\n\n"
               "Free disk space on /: %ld GB. Undo any time: restudio tune-system --undo\n"
               "It needs your password (sudo).\n", gb, avail);
    }
    printf("\nContinue? [y/N] ");
    fflush(stdout);
    char ans[8] = {0};
    int rc = 0;
    if (!fgets(ans, sizeof ans, stdin) || (ans[0] != 'y' && ans[0] != 'Y')) printf("Nothing changed.\n");
    else {
        char *argv[] = {"sudo", "sh", "-c", (char *)(undo ? script_undo : script_add), "restudio-tune", gb, NULL};
        rc = run(argv, NULL);
        if (rc) printf("Something went wrong (exit %d).\n", rc);
        else if (!undo) ok("Done. Linux now has room to load your places.");
    }
    if (g_pause) { printf("\nPress Enter to close."); fflush(stdout); char x[8]; if (!fgets(x, sizeof x, stdin)) {} }
    return rc;
}

static void usage(void) {
    printf(APP_NAME " %s: Roblox Studio on Linux, super light\n\n"
           "  restudio install         set up (one time; reuses TuxBlox's files if present)\n"
           "  restudio studio          start Roblox Studio (or click the app in your menu)\n"
           "  restudio open FILE.rbxl  open a place file\n"
           "  restudio stop            force-close Studio if it hangs\n"
           "  restudio status          memory use\n"
           "  restudio doctor          check your setup\n"
           "  restudio profile [NAME]  show or set: potato, low, normal\n"
           "  restudio mcp-setup       connect Claude Code to Studio (one time)\n"
           "  restudio tune-system     stop Linux closing apps when memory runs out (one time, sudo)\n"
           "  restudio integrate       add the app, logo and Roblox link handlers (--remove to undo)\n"
           "  restudio update          get the newest compatibility layer\n"
           "  restudio mcp             the MCP server itself (your AI client runs this)\n\n"
           "Settings: %s/config\n", VERSION, g_conf_dir);
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    if (!home || home[0] != '/') { fprintf(stderr, "HOME is not set\n"); return 1; }
    if (getuid() == 0) { fprintf(stderr, "Don't run this as root.\n"); return 1; }
    g_color = isatty(2);
    const char *nv = getenv("RESTUDIO_NOTIFY");
    g_notify = !isatty(2) && is_exec("/usr/bin/notify-send") && !(nv && !strcmp(nv, "0"));
    const char *root = getenv("RESTUDIO_ROOT");
    const char *xdg_data = getenv("XDG_DATA_HOME"), *xdg_conf = getenv("XDG_CONFIG_HOME");
    if (root && root[0] == '/') snprintf(g_root, sizeof g_root, "%s", root);
    else if (xdg_data && xdg_data[0] == '/') snprintf(g_root, sizeof g_root, "%s/skids-restudios", xdg_data);
    else snprintf(g_root, sizeof g_root, "%s/.local/share/skids-restudios", home);
    if (xdg_conf && xdg_conf[0] == '/') snprintf(g_conf_dir, sizeof g_conf_dir, "%s/skids-restudios", xdg_conf);
    else snprintf(g_conf_dir, sizeof g_conf_dir, "%s/.config/skids-restudios", home);
    ssize_t n = readlink("/proc/self/exe", g_self, sizeof g_self - 1);
    g_self[n > 0 ? n : 0] = 0;

    const char *cmd = argc > 1 ? argv[1] : "help";
    if (!strcmp(cmd, "studio")) return cmd_studio(argc > 2 ? argv[2] : NULL);
    // "launch" is what the app menu entry runs: no argument starts Studio, a
    // roblox-studio: / roblox-studio-auth: link (sign-in, "Edit" buttons on the
    // website) is handed to Studio, and a place file is opened.
    if (!strcmp(cmd, "launch")) {
        const char *a = argc > 2 ? argv[2] : NULL;
        if (!a || !*a) {
            Config c; load_config(&c);
            if (c.home) open_home();   // only returns if the window can't open
            return cmd_studio(NULL);
        }
        if (!strncmp(a, "roblox-studio", 13)) return cmd_studio(a);
        static char path[P];
        if (!strncmp(a, "file://", 7)) { // file:///home/x/My%20Place.rbxl
            size_t j = 0;
            for (const char *q = a + 7; *q && j + 1 < sizeof path; q++) {
                if (*q == '%' && isxdigit((unsigned char)q[1]) && isxdigit((unsigned char)q[2])) {
                    char hex[3] = {q[1], q[2], 0};
                    path[j++] = (char)strtol(hex, NULL, 16); q += 2;
                } else path[j++] = *q;
            }
            path[j] = 0; a = path;
        }
        return cmd_open(a);
    }
    if (!strncmp(cmd, "roblox-studio", 13)) return cmd_studio(cmd);
    if (!strcmp(cmd, "home")) { open_home(); die("The home window isn't installed: run 'make install'."); }
    if (!strcmp(cmd, "info")) return cmd_info();
    if (!strcmp(cmd, "netcheck")) return cmd_netcheck();
    if (!strcmp(cmd, "open")) { if (argc < 3) die("Usage: restudio open FILE.rbxl"); return cmd_open(argv[2]); }
    if (!strcmp(cmd, "install")) return cmd_install(argc > 2 && !strcmp(argv[2], "--download"));
    if (!strcmp(cmd, "update")) return cmd_install(1);
    if (!strcmp(cmd, "mcp")) return cmd_mcp(argc - 2, argv + 2);
    if (!strcmp(cmd, "mcp-setup")) return cmd_mcp_setup();
    if (!strcmp(cmd, "status")) return cmd_status(argc > 2 && !strcmp(argv[2], "--notify"));
    if (!strcmp(cmd, "doctor")) return cmd_doctor();
    if (!strcmp(cmd, "stop")) return cmd_stop();
    if (!strcmp(cmd, "profile")) return cmd_profile(argc > 2 ? argv[2] : NULL);
    if (!strcmp(cmd, "integrate") || !strcmp(cmd, "desktop")) return cmd_integrate(argc > 2 && !strcmp(argv[2], "--remove"));
    if (!strcmp(cmd, "tune-system")) {
        int undo = 0; const char *size = NULL;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--undo")) undo = 1;
            else if (!strcmp(argv[i], "--pause")) g_pause = 1;
            else size = argv[i];
        }
        return cmd_tune_system(undo, undo ? NULL : size);
    }
    if (!strcmp(cmd, "--version") || !strcmp(cmd, "version")) { printf("%s\n", VERSION); return 0; }
    usage();
    return strcmp(cmd, "help") && strcmp(cmd, "--help") && strcmp(cmd, "-h") ? 1 : 0;
}
