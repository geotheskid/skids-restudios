// #1 Skids ReStudios: home window.
//
// A small GTK 4 window with Home, Logs and About tabs. Pressing Launch hands
// over to `restudio studio` (which detaches Studio into its own systemd scope)
// and this process exits right away, so the window uses no memory while you
// work in Studio.
//
// Copyright (C) 2026 geotheskid. GPL-3.0-or-later.

#include <gtk/gtk.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define REPO_URL "https://github.com/geotheskid/skids-restudios"

static char g_restudio[4096];
static GHashTable *g_info;
static GtkWidget *g_window, *g_log_view, *g_log_pick, *g_status, *g_mem;
static GPtrArray *g_log_paths;

static const char *k_css =
    "window { background: #0f0d16; color: #ece6ff; }"
    "headerbar { background: #0f0d16; box-shadow: none; border: none; min-height: 34px; padding: 0 4px; }"
    "stackswitcher button { background: transparent; color: #8d84a8; border: none; box-shadow: none;"
    "  padding: 2px 12px; min-height: 0; border-radius: 999px; font-weight: 600; font-size: 13px; }"
    "stackswitcher button:checked { background: #241f35; color: #ece6ff; }"
    "stackswitcher button:hover { color: #ece6ff; }"
    ".title { font-size: 18px; font-weight: 800; }"
    ".subtitle { color: #8d84a8; font-size: 11px; }"
    ".chip { background: #1a1626; border: 1px solid #2a2440; border-radius: 999px; padding: 2px 9px;"
    "  font-size: 11px; color: #cfc6ea; }"
    ".chip.good { color: #9be3a8; } .chip.warn { color: #ffd27a; } .chip.bad { color: #ff8f8f; }"
    ".launch { background: linear-gradient(135deg, #b48cff, #6f8dff); color: #0f0d16; font-size: 15px;"
    "  font-weight: 800; border-radius: 12px; padding: 8px 34px; border: none; box-shadow: 0 6px 24px alpha(#9a7cff,0.35); }"
    ".launch:hover { background: linear-gradient(135deg, #c3a3ff, #85a0ff); }"
    ".launch:disabled { background: #2a2440; color: #8d84a8; box-shadow: none; }"
    ".soft { background: #1a1626; color: #cfc6ea; border: 1px solid #2a2440; border-radius: 9px; box-shadow: none; padding: 2px 10px; min-height: 0; font-size: 12px; }"
    ".soft:hover { background: #241f35; }"
    ".card { background: #15121f; border: 1px solid #241f35; border-radius: 12px; padding: 10px 12px; font-size: 12px; }"
    ".log, .log text { background: #0b0a10; color: #cfc6ea; font-family: monospace; font-size: 11px; }"
    ".note { color: #8d84a8; font-size: 11px; }"
    ".warning { color: #ffd27a; font-size: 11px; }"
    "dropdown button { background: #1a1626; color: #cfc6ea; border: 1px solid #2a2440; border-radius: 9px; box-shadow: none;"
    "  padding: 2px 8px; min-height: 0; font-size: 12px; }"
    "popover contents { background: #1a1626; color: #ece6ff; }"
    ".fix { color: #ffd27a; border-color: #4a3d1e; }"
    "button.link, button.link label { color: #b48cff; }"
    "button.link:hover label { color: #d9ccff; }";

// ---------------------------------------------------------------- helpers
static const char *info(const char *key) {
    const char *v = g_info ? g_hash_table_lookup(g_info, key) : NULL;
    return v ? v : "";
}

static void load_info(void) {
    if (g_info) g_hash_table_destroy(g_info);
    g_info = g_hash_table_new_full(g_str_hash, g_str_equal, g_free, g_free);
    char *out = NULL;
    const char *argv[] = {g_restudio, "info", NULL};
    if (!g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_STDERR_TO_DEV_NULL, NULL, NULL, &out, NULL, NULL, NULL))
        return;
    char **lines = g_strsplit(out, "\n", -1);
    for (char **l = lines; *l; l++) {
        char *eq = strchr(*l, '=');
        if (eq) g_hash_table_insert(g_info, g_strndup(*l, eq - *l), g_strdup(eq + 1));
    }
    g_strfreev(lines);
    g_free(out);
}

static GtkWidget *label(const char *text, const char *cls) {
    GtkWidget *l = gtk_label_new(text);
    if (cls) gtk_widget_add_css_class(l, cls);
    return l;
}

static GtkWidget *chip(const char *text, const char *state) {
    GtkWidget *l = label(text, "chip");
    if (state) gtk_widget_add_css_class(l, state);
    return l;
}

static GtkWidget *logo(int size) {
    GtkWidget *img = gtk_image_new_from_icon_name("skids-restudios");
    gtk_image_set_pixel_size(GTK_IMAGE(img), size);
    return img;
}

// ---------------------------------------------------------------- home tab
static void on_launch(GtkButton *b, gpointer data) {
    const char *argv[] = {g_restudio, "studio", NULL};
    GError *err = NULL;
    // restudio forks Studio into its own scope and reports through
    // notifications, so nothing here needs to stay alive.
    if (!g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                       NULL, NULL, NULL, &err)) {
        gtk_label_set_text(GTK_LABEL(g_status), err->message);
        g_error_free(err);
        return;
    }
    gtk_window_destroy(GTK_WINDOW(g_window)); // last window closed: the app exits
}

// Network chip: filled in by `restudio netcheck` running in the background.
static GtkWidget *g_net;
static void on_netcheck_done(GObject *src, GAsyncResult *res, gpointer data) {
    char *out = NULL;
    if (!g_subprocess_communicate_utf8_finish(G_SUBPROCESS(src), res, &out, NULL, NULL) || !g_net) { g_free(out); return; }
    const char *text = "● Offline", *state = "warn";
    if (out && strstr(out, "udp=1")) { text = "● Team Create OK"; state = "good"; }
    else if (out && strstr(out, "udp=0")) {
        text = "● Wi-Fi blocks Team Create"; state = "bad";
        gtk_widget_set_tooltip_text(g_net, "This network blocks UDP, which Team Create uses. Local .rbxl files still open; "
                                           "for shared places, switch networks (your phone's hotspot works).");
    }
    gtk_label_set_text(GTK_LABEL(g_net), text);
    gtk_widget_remove_css_class(g_net, "warn");
    gtk_widget_add_css_class(g_net, state);
    g_free(out);
}

static void start_netcheck(void) {
    GSubprocess *p = g_subprocess_new(G_SUBPROCESS_FLAGS_STDOUT_PIPE | G_SUBPROCESS_FLAGS_STDERR_SILENCE, NULL,
                                      g_restudio, "netcheck", NULL);
    if (p) { g_subprocess_communicate_utf8_async(p, NULL, NULL, on_netcheck_done, NULL); g_object_unref(p); }
}

static void on_fix(GtkButton *b, gpointer data) {
    const char *argv[] = {g_restudio, "tune-system", NULL};
    g_spawn_async(NULL, (char **)argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                  NULL, NULL, NULL, NULL);
    gtk_button_set_label(b, "Finish in the terminal window, then reopen this app");
    gtk_widget_set_sensitive(GTK_WIDGET(b), FALSE);
}

static void on_profile(GObject *dd, GParamSpec *ps, gpointer data) {
    static const char *names[] = {"potato", "low", "normal"};
    guint i = gtk_drop_down_get_selected(GTK_DROP_DOWN(dd));
    if (i > 2 || !strcmp(info("profile"), names[i])) return;
    const char *argv[] = {g_restudio, "profile", names[i], NULL};
    g_spawn_sync(NULL, (char **)argv, NULL, G_SPAWN_STDOUT_TO_DEV_NULL | G_SPAWN_STDERR_TO_DEV_NULL,
                 NULL, NULL, NULL, NULL, NULL, NULL);
    g_hash_table_insert(g_info, g_strdup("profile"), g_strdup(names[i]));
}

static GtkWidget *build_home(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_top(box, 2);
    gtk_widget_set_margin_bottom(box, 14);
    gtk_widget_set_margin_start(box, 16);
    gtk_widget_set_margin_end(box, 16);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);

    gtk_box_append(GTK_BOX(box), logo(72));
    gtk_box_append(GTK_BOX(box), label("#1 Skids ReStudios", "title"));
    char sub[128];
    snprintf(sub, sizeof sub, "Roblox Studio for Linux · v%s", info("version"));
    gtk_box_append(GTK_BOX(box), label(sub, "subtitle"));

    // Status chips
    GtkWidget *chips = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(chips, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(chips, 4);
    int installed = !strcmp(info("studio_installed"), "1");
    gtk_box_append(GTK_BOX(chips), installed ? chip("● Studio ready", "good") : chip("● Installs on first launch", "warn"));
    gtk_box_append(GTK_BOX(chips), !strcmp(info("mcp_enabled"), "1") ? chip("● Claude MCP on", "good") : chip("● MCP off", NULL));
    long free_mb = atol(info("mem_free_mb")) + atol(info("swap_free_mb"));
    char mem[64];
    snprintf(mem, sizeof mem, "● %.1f GB free", free_mb / 1024.0);
    // Loading a place peaks around 2.2 GB (RAM + swap).
    g_mem = chip(mem, free_mb < 2300 ? "bad" : free_mb < 3000 ? "warn" : "good");
    gtk_box_append(GTK_BOX(chips), g_mem);
    gtk_box_append(GTK_BOX(box), chips);
    // Second row: network, checked in the background.
    GtkWidget *chips2 = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    gtk_widget_set_halign(chips2, GTK_ALIGN_CENTER);
    g_net = chip("● Checking network…", "warn");
    gtk_box_append(GTK_BOX(chips2), g_net);
    gtk_box_append(GTK_BOX(box), chips2);
    start_netcheck();

    // Launch
    GtkWidget *launch = gtk_button_new_with_label(installed ? "Launch Studio" : "Install & Launch Studio");
    gtk_widget_add_css_class(launch, "launch");
    gtk_widget_set_halign(launch, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(launch, 8);
    g_signal_connect(launch, "clicked", G_CALLBACK(on_launch), NULL);
    g_object_set_data(G_OBJECT(box), "launch", launch);
    gtk_box_append(GTK_BOX(box), launch);

    // Say what will stop a place from loading, biggest problem first.
    char status[200] = "Closes when Studio starts, so it uses no memory.";
    long claude_mb = atol(info("claude_app_mb")), browser_mb = atol(info("browser_mb"));
    int tight = free_mb < 2300;
    if (!strcmp(info("studio_running"), "1")) snprintf(status, sizeof status, "Studio is already open.");
    else if (tight && claude_mb > 400)
        snprintf(status, sizeof status, "Low memory: the Claude app is using %.1f GB. Close it (or use ReClaude) so places can load.", claude_mb / 1024.0);
    else if (tight && browser_mb > 300)
        snprintf(status, sizeof status, "Low memory: your browser is using %.1f GB. Close it so places can load.", browser_mb / 1024.0);
    else if (tight)
        snprintf(status, sizeof status, "Low memory: close other apps so places can load.");
    else if (!strcmp(info("last_open_failed_network"), "1"))
        snprintf(status, sizeof status, "Last time your place couldn't connect to Roblox. Check the network chip below.");
    g_status = label(status, tight ? "warning" : "note");
    gtk_label_set_wrap(GTK_LABEL(g_status), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(g_status), 40);
    gtk_label_set_justify(GTK_LABEL(g_status), GTK_JUSTIFY_CENTER);
    gtk_box_append(GTK_BOX(box), g_status);

    // Without overflow swap, Linux closes Studio while big places load.
    // Without overflow swap Linux closes Studio while big places load; a
    // tuning older than this version's is offered as an update.
    int no_swap = strcmp(info("overflow_swap"), "1") != 0;
    int outdated = atoi(info("tuning")) < atoi(info("tuning_latest"));
    if (no_swap || outdated) {
        GtkWidget *fix = gtk_button_new_with_label(no_swap ? "Fix crashes (one time, asks for your password)"
                                                           : "Speed up Linux (new tuning, asks for your password)");
        gtk_widget_add_css_class(fix, "soft");
        gtk_widget_add_css_class(fix, "fix");
        gtk_widget_set_halign(fix, GTK_ALIGN_CENTER);
        g_signal_connect(fix, "clicked", G_CALLBACK(on_fix), NULL);
        gtk_box_append(GTK_BOX(box), fix);
    }

    // Profile
    GtkWidget *row = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(row, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(row, 4);
    gtk_box_append(GTK_BOX(row), label("Performance", "note"));
    const char *names[] = {"Potato (smoothest)", "Low", "Normal (best looking)", NULL};
    GtkWidget *dd = gtk_drop_down_new_from_strings(names);
    const char *p = info("profile");
    gtk_drop_down_set_selected(GTK_DROP_DOWN(dd), !strcmp(p, "low") ? 1 : !strcmp(p, "normal") ? 2 : 0);
    g_signal_connect(dd, "notify::selected", G_CALLBACK(on_profile), NULL);
    gtk_box_append(GTK_BOX(row), dd);
    gtk_box_append(GTK_BOX(box), row);
    return box;
}

// ---------------------------------------------------------------- logs tab
static gint by_mtime(gconstpointer a, gconstpointer b) {
    struct stat sa, sb;
    const char *pa = *(const char **)a, *pb = *(const char **)b;
    if (stat(pa, &sa) || stat(pb, &sb)) return 0;
    return (sb.st_mtime > sa.st_mtime) - (sb.st_mtime < sa.st_mtime);
}

static void collect_logs(const char *dir) {
    GDir *d = g_dir_open(dir, 0, NULL);
    if (!d) return;
    const char *n;
    while ((n = g_dir_read_name(d)))
        if (g_str_has_suffix(n, ".log") || g_str_has_suffix(n, ".txt"))
            g_ptr_array_add(g_log_paths, g_build_filename(dir, n, NULL));
    g_dir_close(d);
}

static void show_log(guint i) {
    GtkTextBuffer *buf = gtk_text_view_get_buffer(GTK_TEXT_VIEW(g_log_view));
    if (i >= g_log_paths->len) {
        gtk_text_buffer_set_text(buf, "No logs yet. They appear after Studio has started once.", -1);
        return;
    }
    char *text = NULL; gsize len = 0;
    if (!g_file_get_contents(g_ptr_array_index(g_log_paths, i), &text, &len, NULL)) {
        gtk_text_buffer_set_text(buf, "Can't read this log.", -1);
        return;
    }
    // The end is what matters: show the last 64 KB.
    const char *start = len > 65536 ? text + len - 65536 : text;
    if (start != text) { const char *nl = strchr(start, '\n'); if (nl) start = nl + 1; }
    char *valid = g_utf8_make_valid(start, -1);
    gtk_text_buffer_set_text(buf, valid, -1);
    g_free(valid); g_free(text);
    GtkTextIter end; gtk_text_buffer_get_end_iter(buf, &end);
    GtkTextMark *m = gtk_text_buffer_create_mark(buf, NULL, &end, FALSE);
    gtk_text_view_scroll_to_mark(GTK_TEXT_VIEW(g_log_view), m, 0, FALSE, 0, 1);
}

static void on_log_pick(GObject *dd, GParamSpec *ps, gpointer data) {
    show_log(gtk_drop_down_get_selected(GTK_DROP_DOWN(dd)));
}

static void fill_logs(void) {
    if (g_log_paths) g_ptr_array_free(g_log_paths, TRUE);
    g_log_paths = g_ptr_array_new_with_free_func(g_free);
    char *ours = g_build_filename(info("root"), "logs", NULL);
    collect_logs(ours);
    char *pfx = g_build_filename(info("root"), "runtime", "pfx", "drive_c", "users", g_get_user_name(),
                                 "AppData", "Local", "Roblox", "logs", NULL);
    collect_logs(pfx);
    g_free(ours); g_free(pfx);
    g_ptr_array_sort(g_log_paths, by_mtime);
    if (g_log_paths->len > 12) g_ptr_array_set_size(g_log_paths, 12);

    GtkStringList *names = gtk_string_list_new(NULL);
    for (guint i = 0; i < g_log_paths->len; i++) {
        const char *path = g_ptr_array_index(g_log_paths, i);
        char *base = g_path_get_basename(path);
        const char *kind = !strcmp(base, "last-launch.log") ? "ReStudios launch"
                         : strstr(base, "_Studio_") ? "Studio session"
                         : strstr(base, "Installer") ? "Studio installer"
                         : strstr(base, "MCP") ? "MCP server" : NULL;
        struct stat st;
        char when[32] = "";
        if (stat(path, &st) == 0) {
            GDateTime *dt = g_date_time_new_from_unix_local(st.st_mtime);
            char *f = g_date_time_format(dt, "%b %e, %l:%M %p");
            snprintf(when, sizeof when, "%s", f);
            g_free(f); g_date_time_unref(dt);
        }
        char *item = g_strdup_printf("%s  ·  %s", kind ? kind : base, when);
        gtk_string_list_append(names, item);
        g_free(item); g_free(base);
    }
    if (!g_log_paths->len) gtk_string_list_append(names, "No logs yet");
    gtk_drop_down_set_model(GTK_DROP_DOWN(g_log_pick), G_LIST_MODEL(names));
    g_object_unref(names);
    gtk_drop_down_set_selected(GTK_DROP_DOWN(g_log_pick), 0);
    show_log(0);
}

static void on_refresh(GtkButton *b, gpointer data) { fill_logs(); }

static void on_open_folder(GtkButton *b, gpointer data) {
    char *dir = g_build_filename(info("root"), "logs", NULL);
    char *uri = g_filename_to_uri(dir, NULL, NULL);
    if (uri) {
        GtkUriLauncher *l = gtk_uri_launcher_new(uri);
        gtk_uri_launcher_launch(l, GTK_WINDOW(g_window), NULL, NULL, NULL);
        g_object_unref(l);
    }
    g_free(uri); g_free(dir);
}

static GtkWidget *build_logs(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_set_margin_start(box, 10);
    gtk_widget_set_margin_end(box, 10);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_margin_top(box, 2);

    GtkWidget *bar = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 4);
    g_log_pick = gtk_drop_down_new(NULL, NULL);
    gtk_widget_set_hexpand(g_log_pick, TRUE);
    g_signal_connect(g_log_pick, "notify::selected", G_CALLBACK(on_log_pick), NULL);
    gtk_box_append(GTK_BOX(bar), g_log_pick);
    GtkWidget *refresh = gtk_button_new_with_label("Refresh");
    gtk_widget_add_css_class(refresh, "soft");
    g_signal_connect(refresh, "clicked", G_CALLBACK(on_refresh), NULL);
    gtk_box_append(GTK_BOX(bar), refresh);
    GtkWidget *folder = gtk_button_new_with_label("Folder");
    gtk_widget_add_css_class(folder, "soft");
    g_signal_connect(folder, "clicked", G_CALLBACK(on_open_folder), NULL);
    gtk_box_append(GTK_BOX(bar), folder);
    gtk_box_append(GTK_BOX(box), bar);

    g_log_view = gtk_text_view_new();
    gtk_text_view_set_editable(GTK_TEXT_VIEW(g_log_view), FALSE);
    gtk_text_view_set_monospace(GTK_TEXT_VIEW(g_log_view), TRUE);
    gtk_text_view_set_wrap_mode(GTK_TEXT_VIEW(g_log_view), GTK_WRAP_CHAR);
    gtk_text_view_set_left_margin(GTK_TEXT_VIEW(g_log_view), 6);
    gtk_text_view_set_top_margin(GTK_TEXT_VIEW(g_log_view), 4);
    gtk_widget_add_css_class(g_log_view, "log");
    GtkWidget *scroll = gtk_scrolled_window_new();
    gtk_scrolled_window_set_child(GTK_SCROLLED_WINDOW(scroll), g_log_view);
    gtk_widget_set_vexpand(scroll, TRUE);
    gtk_widget_add_css_class(scroll, "card");
    gtk_widget_set_size_request(scroll, -1, 260);
    gtk_box_append(GTK_BOX(box), scroll);

    fill_logs();
    return box;
}

// ---------------------------------------------------------------- about tab
static GtkWidget *build_about(void) {
    GtkWidget *box = gtk_box_new(GTK_ORIENTATION_VERTICAL, 4);
    gtk_widget_set_margin_start(box, 12);
    gtk_widget_set_margin_end(box, 12);
    gtk_widget_set_margin_bottom(box, 10);
    gtk_widget_set_valign(box, GTK_ALIGN_CENTER);

    GtkWidget *head = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 10);
    gtk_widget_set_halign(head, GTK_ALIGN_CENTER);
    gtk_box_append(GTK_BOX(head), logo(48));
    GtkWidget *names = gtk_box_new(GTK_ORIENTATION_VERTICAL, 2);
    gtk_widget_set_valign(names, GTK_ALIGN_CENTER);
    GtkWidget *t = label("#1 Skids ReStudios", "title");
    gtk_label_set_xalign(GTK_LABEL(t), 0);
    gtk_box_append(GTK_BOX(names), t);
    char v[160];
    snprintf(v, sizeof v, "Version %s · Studio %s", info("version"),
             *info("studio_version") ? info("studio_version") + (g_str_has_prefix(info("studio_version"), "version-") ? 8 : 0) : "not installed");
    GtkWidget *vl = label(v, "subtitle");
    gtk_label_set_xalign(GTK_LABEL(vl), 0);
    gtk_box_append(GTK_BOX(names), vl);
    gtk_box_append(GTK_BOX(head), names);
    gtk_box_append(GTK_BOX(box), head);

    GtkWidget *card = gtk_box_new(GTK_ORIENTATION_VERTICAL, 6);
    gtk_widget_add_css_class(card, "card");
    gtk_widget_set_margin_top(card, 6);
    GtkWidget *about = label(
        "Roblox Studio on Linux for cheap laptops running Studio and Claude together.\n\n"
        "•  Tiny launcher; this window closes when Studio opens\n"
        "•  Linux closes other apps before Studio\n"
        "•  Low-end profiles and a 30 FPS cap\n"
        "•  Built-in Claude MCP gateway\n"
        "•  Opens sign-in links and .rbxl files\n\n"
        "Built on TuxBlox's open-source layer. Runs the official Roblox Studio. "
        "Not affiliated with Roblox or TuxBlox. GPL-3.0-or-later.", NULL);
    gtk_label_set_wrap(GTK_LABEL(about), TRUE);
    gtk_label_set_max_width_chars(GTK_LABEL(about), 46);
    gtk_label_set_xalign(GTK_LABEL(about), 0);
    gtk_box_append(GTK_BOX(card), about);
    gtk_box_append(GTK_BOX(box), card);

    GtkWidget *links = gtk_box_new(GTK_ORIENTATION_HORIZONTAL, 8);
    gtk_widget_set_halign(links, GTK_ALIGN_CENTER);
    gtk_widget_set_margin_top(links, 2);
    GtkWidget *gh = gtk_link_button_new_with_label(REPO_URL, "GitHub");
    gtk_box_append(GTK_BOX(links), gh);
    GtkWidget *tb = gtk_link_button_new_with_label("https://github.com/tuxblox/tuxblox", "TuxBlox");
    gtk_box_append(GTK_BOX(links), tb);
    gtk_box_append(GTK_BOX(box), links);
    return box;
}

// ---------------------------------------------------------------- window
static void on_launch_action(GSimpleAction *a, GVariant *v, gpointer data) {
    if (g_window) on_launch(NULL, NULL);
}

static gboolean on_key(GtkEventControllerKey *k, guint key, guint code, GdkModifierType mods, gpointer data) {
    if (key == GDK_KEY_Escape) { gtk_window_destroy(GTK_WINDOW(g_window)); return TRUE; }
    return FALSE;
}

static void activate(GtkApplication *app, gpointer data) {
    GtkWindow *existing = gtk_application_get_active_window(app);
    if (existing) { gtk_window_present(existing); return; }
    load_info();

    GtkCssProvider *css = gtk_css_provider_new();
    gtk_css_provider_load_from_string(css, k_css);
    gtk_style_context_add_provider_for_display(gdk_display_get_default(), GTK_STYLE_PROVIDER(css),
                                               GTK_STYLE_PROVIDER_PRIORITY_APPLICATION);
    g_object_unref(css);

    g_window = gtk_application_window_new(app);
    gtk_window_set_title(GTK_WINDOW(g_window), "#1 Skids ReStudios");
    gtk_window_set_icon_name(GTK_WINDOW(g_window), "skids-restudios");
    gtk_window_set_resizable(GTK_WINDOW(g_window), FALSE); // hugs its contents

    GtkWidget *stack = gtk_stack_new();
    gtk_stack_set_transition_type(GTK_STACK(stack), GTK_STACK_TRANSITION_TYPE_CROSSFADE);
    gtk_stack_set_transition_duration(GTK_STACK(stack), 100);
    gtk_stack_set_hhomogeneous(GTK_STACK(stack), TRUE);
    gtk_stack_set_vhomogeneous(GTK_STACK(stack), TRUE);
    gtk_stack_add_titled(GTK_STACK(stack), build_home(), "home", "Home");
    gtk_stack_add_titled(GTK_STACK(stack), build_logs(), "logs", "Logs");
    gtk_stack_add_titled(GTK_STACK(stack), build_about(), "about", "About");

    // `restudio-home logs` / `about` opens on that tab.
    const char *tab = g_object_get_data(G_OBJECT(app), "tab");
    if (tab && gtk_stack_get_child_by_name(GTK_STACK(stack), tab))
        gtk_stack_set_visible_child_name(GTK_STACK(stack), tab);

    GtkWidget *header = gtk_header_bar_new();
    GtkWidget *sw = gtk_stack_switcher_new();
    gtk_stack_switcher_set_stack(GTK_STACK_SWITCHER(sw), GTK_STACK(stack));
    gtk_header_bar_set_title_widget(GTK_HEADER_BAR(header), sw);
    gtk_window_set_titlebar(GTK_WINDOW(g_window), header);
    gtk_window_set_child(GTK_WINDOW(g_window), stack);

    GtkEventController *keys = gtk_event_controller_key_new();
    g_signal_connect(keys, "key-pressed", G_CALLBACK(on_key), NULL);
    gtk_widget_add_controller(g_window, keys);
    gtk_window_present(GTK_WINDOW(g_window));
    // Enter launches Studio.
    GtkWidget *home = gtk_stack_get_child_by_name(GTK_STACK(stack), "home");
    GtkWidget *launch = g_object_get_data(G_OBJECT(home), "launch");
    if (launch && !tab) gtk_widget_grab_focus(launch);
}

int main(int argc, char **argv) {
    // The window is simple: software drawing starts faster on old integrated
    // GPUs and keeps video memory free for Studio.
    if (!g_getenv("GSK_RENDERER")) g_setenv("GSK_RENDERER", "cairo", TRUE);
    g_set_prgname("skids-restudios");

    char self[4096];
    ssize_t n = readlink("/proc/self/exe", self, sizeof self - 1);
    self[n > 0 ? n : 0] = 0;
    char *dir = g_path_get_dirname(self);
    char *rs = g_build_filename(dir, "restudio", NULL);
    snprintf(g_restudio, sizeof g_restudio, "%s", g_file_test(rs, G_FILE_TEST_IS_EXECUTABLE) ? rs : "restudio");
    g_free(rs); g_free(dir);

    GtkApplication *app = gtk_application_new("io.github.geotheskid.ReStudios", G_APPLICATION_DEFAULT_FLAGS);
    if (argc > 1) g_object_set_data(G_OBJECT(app), "tab", argv[1]);
    g_signal_connect(app, "activate", G_CALLBACK(activate), NULL);
    // `gapplication action io.github.geotheskid.ReStudios launch` presses Launch.
    GSimpleAction *act = g_simple_action_new("launch", NULL);
    g_signal_connect(act, "activate", G_CALLBACK(on_launch_action), NULL);
    g_action_map_add_action(G_ACTION_MAP(app), G_ACTION(act));
    g_object_unref(act);
    int st = g_application_run(G_APPLICATION(app), 1, argv);
    g_object_unref(app);
    return st;
}
