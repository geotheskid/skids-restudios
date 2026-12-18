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

#define VERSION "1.0.0"
#define P PATH_MAX
#define RELEASE_BASE "https://setup.tuxblox.net/client"
#define ROBLOX_CDN "https://setup.rbxcdn.com/"

static char g_root[P], g_conf_dir[P], g_self[P];
static int g_color;

// ---------------------------------------------------------------- output
static void say(const char *mark, const char *color, const char *fmt, va_list ap) {
    if (g_color) fprintf(stderr, "%s%s\033[0m ", color, mark);
    else fprintf(stderr, "%s ", mark);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
}
static void ok(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("✔", "\033[32m", fmt, ap); va_end(ap); }
static void warn(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("!", "\033[33m", fmt, ap); va_end(ap); }
static void info(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("·", "\033[36m", fmt, ap); va_end(ap); }
static _Noreturn void die(const char *fmt, ...) { va_list ap; va_start(ap, fmt); say("✘", "\033[31m", fmt, ap); va_end(ap); exit(1); }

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
    int fps_cap, vsync, parallel_shaders, webview_gpu, quiet_logs;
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
    "#\n"
    "# Your own FastFlags: create flags.json next to this file, e.g.\n"
    "#   { \"DFIntTaskSchedulerTargetFps\": \"60\" }\n"
    "# It replaces the profile's FastFlags completely.\n";

static void apply_profile(Config *c) {
    if (!strcmp(c->profile, "low")) { c->fps_cap = 45; c->vsync = 1; c->parallel_shaders = 0; c->webview_gpu = 1; }
    else if (!strcmp(c->profile, "normal")) { c->fps_cap = 0; c->vsync = 1; c->parallel_shaders = 1; c->webview_gpu = 1; }
    else { snprintf(c->profile, sizeof c->profile, "potato"); c->fps_cap = 30; c->vsync = 1; c->parallel_shaders = 0; c->webview_gpu = 0; }
    c->quiet_logs = 1;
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
            else if (!strcmp(k, "vsync")) c->vsync = n;
            else if (!strcmp(k, "parallel_shaders")) c->parallel_shaders = n;
            else if (!strcmp(k, "webview_gpu")) c->webview_gpu = n;
            else if (!strcmp(k, "quiet_logs")) c->quiet_logs = n;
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
    snprintf(v, sizeof v, "dxgi.enableDummyCompositionSwapchain=True%s%s",
             c->vsync ? ";dxgi.syncInterval=1" : "",
             c->parallel_shaders ? "" : ";dxvk.numCompilerThreads=1");
    setenv("DXVK_CONFIG", v, 1);
    setenv("TUXBLOX_WEBVIEW_GPU", c->webview_gpu ? "1" : "0", 1);
    setenv("TUXBLOX_FLAGS_CHANNEL", "stable", 1);
    if (c->fps_cap > 0) { snprintf(v, sizeof v, "%d", c->fps_cap); setenv("DXVK_FRAME_RATE", v, 1); }
    if (c->quiet_logs) setenv("TUXBLOX_LOG_LIMIT", "1048576", 1);
}

// Writes ClientSettings/ClientAppSettings.json into every Studio version.
static int write_fastflags(void) {
    Config c; load_config(&c);
    char user_flags[P], vdir[P];
    snprintf(user_flags, sizeof user_flags, "%s/flags.json", g_conf_dir);
    char *custom = read_file(user_flags, NULL);
    const char *flags = custom ? custom
                       : !strcmp(c.profile, "potato") ? k_potato_flags
                       : !strcmp(c.profile, "low") ? k_low_flags : "{}";
    int n = 0;
    if (versions_dir(vdir) == 0) {
        DIR *d = opendir(vdir);
        struct dirent *e;
        while (d && (e = readdir(d))) {
            if (e->d_name[0] == '.') continue;
            char exe[P], dir[P], file[P];
            snprintf(exe, sizeof exe, "%s/%s/RobloxStudioBeta.exe", vdir, e->d_name);
            if (!exists(exe)) continue;
            snprintf(dir, sizeof dir, "%s/%s/ClientSettings", vdir, e->d_name);
            snprintf(file, sizeof file, "%s/ClientAppSettings.json", dir);
            int empty = strspn(flags, " \t\r\n{}") == strlen(flags);
            if (empty) { unlink(file); continue; }
            mkdir_p(dir);
            if (write_file(file, flags) == 0) n++;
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
static int cmdline_has(const char *pid, const char *needle) {
    char p[64], buf[4096];
    snprintf(p, sizeof p, "/proc/%s/cmdline", pid);
    int fd = open(p, O_RDONLY);
    if (fd < 0) return 0;
    ssize_t n = read(fd, buf, sizeof buf - 1);
    close(fd);
    if (n <= 0) return 0;
    for (ssize_t i = 0; i < n; i++) if (!buf[i]) buf[i] = ' ';
    buf[n] = 0;
    return strcasestr(buf, needle) != NULL;
}

static int studio_running(void) {
    DIR *d = opendir("/proc");
    struct dirent *e;
    int found = 0;
    while (d && !found && (e = readdir(d))) {
        if (!isdigit((unsigned char)e->d_name[0])) continue;
        found = cmdline_has(e->d_name, "RobloxStudioBeta.exe");
    }
    if (d) closedir(d);
    return found;
}

// Detaches and replaces this process with the compatibility layer.
static _Noreturn void launch_detached(const char *target, const char *arg) {
    char compat[P], log[P], logdir[P];
    compat_main(compat);
    path_of(logdir, "logs"); mkdir_p(logdir);
    snprintf(log, sizeof log, "%s/last-launch.log", logdir);
    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid > 0) exit(0);
    setsid();
    int fd = open(log, O_WRONLY | O_CREAT | O_TRUNC, 0644);
    int nul = open("/dev/null", O_RDONLY);
    if (nul >= 0) { dup2(nul, 0); close(nul); }
    if (fd >= 0) { dup2(fd, 1); dup2(fd, 2); close(fd); }
    // Give Studio its own systemd scope. Otherwise it belongs to whatever app
    // started it (a terminal, the Claude app...), and when Linux's out-of-memory
    // guard closes that app it takes Studio down too.
    if (getenv("XDG_RUNTIME_DIR") && is_exec("/usr/bin/systemd-run")) {
        char unit[64];
        snprintf(unit, sizeof unit, "--unit=restudio-studio-%ld", (long)getpid());
        char *argv[] = {"/usr/bin/systemd-run", "--user", "--scope", "--collect", "--quiet", unit,
                        "--description=Roblox Studio (#1 Skids ReStudios)", "--",
                        compat, "run", (char *)target, (char *)arg, NULL};
        execv(argv[0], argv);
    }
    char *argv[] = {compat, "run", (char *)target, (char *)arg, NULL};
    execv(compat, argv);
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

// Studio needs roughly 1.2 GB (RAM + swap). Warn when that won't fit, because
// then Linux's out-of-memory guard starts force-closing whole apps.
static void memory_preflight(void) {
    long free_mb = (meminfo_kb("MemAvailable:") + meminfo_kb("SwapFree:")) / 1024;
    if (free_mb >= 1500) return;
    warn("Only %ld MB of memory left (RAM + swap). Studio needs about 1200 MB.", free_mb);
    if (proc_named("chrome") || proc_named("firefox")) warn("Close your web browser, or Linux will force-close it (that's what closes all your tabs).");
    if (proc_named("claude-desktop") || proc_named("claude-deskto")) warn("The Claude desktop app uses ~1 GB. Claude Code in a terminal does the same MCP work with far less.");
}

static int cmd_studio(const char *uri) {
    need_compat();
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
        launch_detached(staged, NULL);
    }
    int n = write_fastflags();
    ensure_self_update();
    set_launch_env(&c);
    char cap[16];
    if (c.fps_cap > 0) snprintf(cap, sizeof cap, "%d", c.fps_cap); else snprintf(cap, sizeof cap, "off");
    ok("Starting Roblox Studio · profile %s · fps cap %s · %d version(s) flagged", c.profile, cap, n);
    launch_detached(exe, uri);
}

static int cmd_open(const char *file) {
    char real[P], user[P], win[P * 2], rel[P];
    if (!realpath(file, real)) die("Can't find %s", file);
    need_compat();
    if (prefix_user_dir(user)) die("Start Studio once first: restudio studio");
    const char *home = getenv("HOME");
    size_t hl = home ? strlen(home) : 0;
    if (home && !strncmp(real, home, hl) && real[hl] == '/') {
        snprintf(rel, sizeof rel, "%s", real + hl + 1);
    } else {
        // Outside home: link it into the prefix so Windows can see it.
        char link_dir[P], link_path[P];
        path_of(link_dir, "runtime/pfx/drive_c/SkidsOpen"); mkdir_p(link_dir);
        const char *base = strrchr(real, '/') + 1;
        snprintf(link_path, sizeof link_path, "%s/%s", link_dir, base);
        unlink(link_path);
        if (symlink(real, link_path)) die("Can't link %s into Studio's drive", real);
        snprintf(win, sizeof win, "C:\\SkidsOpen\\%s", base);
        goto launch;
    }
    snprintf(win, sizeof win, "C:\\users\\%s\\files\\%s", strrchr(user, '/') + 1, rel);
    for (char *s = win; *s; s++) if (*s == '/') *s = '\\';
launch:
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
        info("Next: restudio studio");
        return 0;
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
    info("Next: restudio studio");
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

static int cmd_mcp(int argc, char **argv) {
    need_compat();
    char exe[P];
    if (newest_version_file("StudioMCP.exe", exe, NULL))
        die("Roblox's Studio MCP server isn't installed. Open Studio (restudio studio), then Assistant → … → Manage MCP Servers → Enable Studio as MCP server.");
    Config c; load_config(&c);
    set_launch_env(&c);
    setenv("TUXBLOX_LOG", "-1", 1); // stdout is the protocol: keep the layer silent
    signal(SIGPIPE, SIG_IGN);

    int to_child[2], from_child[2];
    if (pipe(to_child) || pipe(from_child)) die("pipe failed");
    pid_t pid = fork();
    if (pid < 0) die("fork failed");
    if (pid == 0) {
        dup2(to_child[0], 0); dup2(from_child[1], 1);
        close(to_child[0]); close(to_child[1]); close(from_child[0]); close(from_child[1]);
        char compat[P]; compat_main(compat);
        char **args = calloc(argc + 4, sizeof *args);
        int i = 0;
        args[i++] = compat; args[i++] = "run"; args[i++] = exe;
        for (int a = 0; a < argc; a++) args[i++] = argv[a];
        execv(compat, args);
        _exit(127);
    }
    close(to_child[0]); close(from_child[1]);
    int child_in = to_child[1], child_out = from_child[0];
    Buf cb = {0}, sb = {0};
    char tmp[65536];
    struct pollfd fds[2] = {{0, POLLIN, 0}, {child_out, POLLIN, 0}};
    int stdin_open = 1;
    for (;;) {
        fds[0].fd = stdin_open ? 0 : -1;
        if (poll(fds, 2, -1) < 0) { if (errno == EINTR) continue; break; }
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
    int st = 0;
    for (int i = 0; i < 50 && waitpid(pid, &st, WNOHANG) == 0; i++) usleep(100000);
    if (waitpid(pid, &st, WNOHANG) == 0) { kill(pid, SIGTERM); waitpid(pid, &st, 0); }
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
    printf("\nOne-time step inside Studio: Assistant → … → Manage MCP Servers →\n"
           "turn on \"Enable Studio as MCP server\". Keep Studio open with a place loaded.\n"
           "Then restart Claude Code. Other MCP clients: command \"%s\", args [\"mcp\"].\n", g_self);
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

static int cmd_status(void) {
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
    printf("Memory in use (RAM + swap):\n");
    printf("  Roblox Studio        %6ld MB\n", studio / 1024);
    printf("  Studio web panels    %6ld MB\n", web / 1024);
    printf("  Studio MCP server    %6ld MB\n", mcp / 1024);
    printf("  Layer helpers        %6ld MB\n", layer / 1024);
    printf("  Claude               %6ld MB\n", claude / 1024);
    printf("  restudio itself           0 MB  (it exits after launching)\n");
    FILE *m = fopen("/proc/meminfo", "r");
    long total = 0, avail = 0, stot = 0, sfree = 0; char line[128];
    while (m && fgets(line, sizeof line, m)) {
        if (!strncmp(line, "MemTotal:", 9)) total = atol(line + 9);
        if (!strncmp(line, "MemAvailable:", 13)) avail = atol(line + 13);
        if (!strncmp(line, "SwapTotal:", 10)) stot = atol(line + 10);
        if (!strncmp(line, "SwapFree:", 9)) sfree = atol(line + 9);
    }
    if (m) fclose(m);
    printf("  System: %ld MB free of %ld MB · swap %ld of %ld MB used\n", avail / 1024, total / 1024,
           (stot - sfree) / 1024, stot / 1024);
    if (stot && sfree * 10 < stot) printf("  ! Swap is almost full: close the Claude desktop app or browser tabs to avoid freezes.\n");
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
    char *z[] = {"sh", "-c", "command -v zstd >/dev/null && command -v curl >/dev/null", NULL};
    if (run(z, NULL) == 0) ok("curl and zstd found"); else warn("Install curl and zstd");
    printf("Profile %s · fps cap %d · vsync %d · parallel shaders %d · web panel GPU %d\n",
           c.profile, c.fps_cap, c.vsync, c.parallel_shaders, c.webview_gpu);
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

static int cmd_desktop(void) {
    const char *home = getenv("HOME");
    char dir[P], file[P], text[P * 2];
    snprintf(dir, sizeof dir, "%s/.local/share/applications", home);
    mkdir_p(dir);
    snprintf(file, sizeof file, "%s/skids-restudios.desktop", dir);
    snprintf(text, sizeof text,
             "[Desktop Entry]\nType=Application\nName=#1 Skids ReStudios\n"
             "Comment=Roblox Studio on Linux, super light\nExec=\"%s\" studio\n"
             "Icon=applications-games\nTerminal=false\nCategories=Development;Game;\n", g_self);
    if (write_file(file, text)) die("Couldn't write %s", file);
    ok("Added \"#1 Skids ReStudios\" to your app menu.");
    return 0;
}

static void usage(void) {
    printf("#1 Skids ReStudios %s: Roblox Studio on Linux, super light\n\n"
           "  restudio install         set up (one time; reuses TuxBlox's files if present)\n"
           "  restudio update          get the newest compatibility layer\n"
           "  restudio studio          start Roblox Studio\n"
           "  restudio open FILE.rbxl  open a place file\n"
           "  restudio stop            force-close Studio if it hangs\n"
           "  restudio profile [NAME]  show or set: potato, low, normal\n"
           "  restudio mcp-setup       connect Claude Code to Studio (one time)\n"
           "  restudio mcp             the MCP server itself (your AI client runs this)\n"
           "  restudio status          memory use\n"
           "  restudio doctor          check your setup\n"
           "  restudio desktop         add an app menu entry\n\n"
           "Settings: %s/config\n", VERSION, g_conf_dir);
}

int main(int argc, char **argv) {
    const char *home = getenv("HOME");
    if (!home || home[0] != '/') { fprintf(stderr, "HOME is not set\n"); return 1; }
    if (getuid() == 0) { fprintf(stderr, "Don't run this as root.\n"); return 1; }
    g_color = isatty(2);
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
    if (!strcmp(cmd, "open")) { if (argc < 3) die("Usage: restudio open FILE.rbxl"); return cmd_open(argv[2]); }
    if (!strcmp(cmd, "install")) return cmd_install(argc > 2 && !strcmp(argv[2], "--download"));
    if (!strcmp(cmd, "update")) return cmd_install(1);
    if (!strcmp(cmd, "mcp")) return cmd_mcp(argc - 2, argv + 2);
    if (!strcmp(cmd, "mcp-setup")) return cmd_mcp_setup();
    if (!strcmp(cmd, "status")) return cmd_status();
    if (!strcmp(cmd, "doctor")) return cmd_doctor();
    if (!strcmp(cmd, "stop")) return cmd_stop();
    if (!strcmp(cmd, "profile")) return cmd_profile(argc > 2 ? argv[2] : NULL);
    if (!strcmp(cmd, "desktop")) return cmd_desktop();
    if (!strcmp(cmd, "--version") || !strcmp(cmd, "version")) { printf("%s\n", VERSION); return 0; }
    usage();
    return strcmp(cmd, "help") && strcmp(cmd, "--help") && strcmp(cmd, "-h") ? 1 : 0;
}
