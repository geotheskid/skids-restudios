<p align="center">
  <img src="brand/icons/256x256.png" width="160" alt="#1 Skids ReStudios logo">
</p>

<h1 align="center">#1 Skids ReStudios</h1>

<p align="center"><b>Roblox Studio on Linux, as its own super-light app.</b><br>
Made for cheap laptops (4 GB RAM, 2-core CPU, integrated graphics) running Roblox Studio <i>and</i> Claude at the same time.</p>

---

Built from [TuxBlox](https://github.com/tuxblox/tuxblox)'s code: its GTK launcher is replaced by **one 60 KB C program** that brings its own logo, sets up the app, and gets out of the way.

| | TuxBlox launcher | **ReStudios 2.0** |
|---|---|---|
| Launcher size | 13.9 MB + 40 MB UI library | **64 KB**, logo included (+ 36 KB home window) |
| Startup | GTK window | **~2 ms** |
| Memory while Studio runs | launcher/watcher can stay open | **0 MB**: the home window closes on Launch |
| Dependencies | GTK 4, libadwaita, WebKit… | **just libc** (uses `curl`, `tar`, `zstd` to install) |
| Survives Linux closing other apps for memory | no: Studio dies with whatever started it | **yes**: Studio runs as its own app |
| Studio closed last in a memory emergency | no | **yes** (`protect_studio`) |
| CPU and disk priority for Studio | no | **4× the default weight** |
| Tells you when Linux closed Studio | no | **yes**, on next start |
| Low-end profile | manual | **built in**: `potato` |
| MCP for Claude | gateway | gateway + **protocol-version fix** + **clean shutdown** + **switches MCP on for you** |

> Roblox Studio itself is still Roblox Studio: expect 700–800 MB of RAM plus swap. ReStudios cuts everything *around* it to zero, makes Studio do less work per frame, and keeps Linux from closing it.

## Install

```bash
git clone https://github.com/geotheskid/skids-restudios
cd skids-restudios
make install          # builds in a second; installs the app, logo and link handlers
restudio install      # gets the compatibility layer (reuses TuxBlox's if you have it)
restudio tune-system  # one time, asks for your password: stops Linux closing apps (see below)
```

Then open **#1 Skids ReStudios** from your app menu. The first start installs Roblox Studio from Roblox's servers (a few minutes).

You need `gcc` (or `clang`), `make`, `curl`, `tar` and `zstd`, plus GTK 4 for the home window.

## It's its own app

<p align="center"><img src="brand/home-window.png" width="420" alt="ReStudios home window"></p>

Opening the app shows a small **home window** with three tabs:

* **Home**: Launch Studio, whether Studio and Claude MCP are ready, free memory, and the performance profile.
* **Logs**: the latest ReStudios and Studio logs, newest first.
* **About**: what ReStudios is, plus links to GitHub and TuxBlox.

**Press Launch and the window closes completely**, so it uses no memory while you work in Studio. Enter launches and Esc closes. The window needs GTK 4 (`make` builds it when GTK 4 is installed); set `home = 0` in Settings to go straight into Studio.

* **Logo and app menu entry**, plus the right-click actions **Memory use**, **Force close Studio** and **Settings**.
* **Roblox sign-in links** (`roblox-studio-auth:`) and **"Edit in Studio" buttons** on roblox.com open in ReStudios.
* **`.rbxl`, `.rbxlx`, `.rbxm` files** open in ReStudios from your file manager. They're passed to Studio as its own launch intent (`-task EditFile -localPlaceFile`), so the place itself opens, not just the start page. Files in Desktop, Documents or Downloads use their real Windows path. A file anywhere else has its folder linked into `C:\SkidsOpen`, so Studio's saves land in your real folder.
* **Notifications** when started from the menu: starting, a memory warning, or "Linux closed Studio last time".
* Undo with `restudio integrate --remove`.

## Why Studio "crashed" (and the fix)

On a 4 GB laptop Studio rarely crashes by itself. What happens is that **Linux's out-of-memory guard (`systemd-oomd`) force-closes the app using the most swap once swap is 90% full**. That can be your browser (every tab closes at once), the Claude app, or Studio.

The worst moment is **loading a place**: Studio peaks around **2.2 GB** (RAM + swap) while it loads the place and its ~45 built-in plugins. If it doesn't fit, Studio is closed before the place appears.

ReStudios deals with it in layers:

1. **Studio is its own app** (its own systemd scope). Before, Studio belonged to whatever started it, so when Linux closed that app, Studio died too.
2. **`protect_studio`** (on by default) tells the guard to close other apps first and Studio only as a last resort. The flip side: when memory runs out, your browser or the Claude app is closed instead.
3. **Less video memory.** On laptops without a graphics card, "video memory" is ordinary RAM. Studio was told it had 1.5 GB and sized its texture caches to fill it. The potato profile now reports 512 MB (low: 768 MB), so Studio budgets for what you actually have. Change it with `vram_mb`.
4. **Fix crashes** (a button in the app, or `restudio tune-system`; one time, asks for your password) adds a low-priority swap file on disk *behind* zram. zram is still used first, and the disk only catches overflow, so swap rarely reaches 90% and the guard rarely needs to close anything. Undo with `restudio tune-system --undo`.
   It also turns on TCP MTU probing. Phone hotspots often drop full-size packets, which made Studio's requests (like joining Team Create) hang for 2 minutes at a time.
   Since 2.3 it also:
   * starts the **LAVD CPU scheduler** (sched_ext) when it's installed and you haven't set one up. It keeps the viewport, typing and the mouse smooth when both cores are busy, for example Studio plus Claude.
   * makes ananicy give Studio's wineserver the priority boost Wine's normally gets. The layer renames it `tuxblox-server`, so the stock rule missed it.
   * starts **background memory reclaim earlier** (`vm.watermark_scale_factor = 125`), so apps freeze less when RAM fills up.
   * uses **huge pages only for programs that ask for them**, so less memory is wasted.

   If you ran an older version, the app shows **Speed up Linux** to apply the new parts. `--undo` removes everything, including the scheduler, but only if ReStudios turned it on.
5. **The home window says what's in the way**, for example "the Claude app is using 1.2 GB", before you press Launch.
6. **After a kill, the next start says so**, so it's never a mystery.

The biggest single win is still **closing the Claude desktop app (about 1 GB) and using Claude Code in a terminal**, which does the same MCP work.

## "My place won't open" (networks that block Team Create)

Team Create and shared places connect to Roblox over **UDP**. Some networks, school Wi-Fi especially, block UDP while websites still work. Studio then spins on "connecting" and gives up with `Open Place failure: Connection error`.

ReStudios checks this for you, using a single STUN round trip that takes about 1 second:

* the home window shows **Team Create OK** or **Wi-Fi blocks Team Create**
* launching Studio on a blocked network shows a notification
* `restudio netcheck` and `restudio doctor` report it

On a blocked network, local `.rbxl` files still open and save. For shared places, use a network that allows it, such as your phone's hotspot. ReStudios doesn't get around network blocks.

## Connect Claude (MCP)

```bash
restudio mcp-setup
```

This registers ReStudios with Claude Code and, if Studio is closed, turns on Studio's **Enable Studio as MCP server** switch for you. Open a place, keep Studio open, and restart Claude Code. Other MCP clients: command `~/.local/bin/restudio`, args `["mcp"]`.

The gateway:
* **fixes `Server's protocol version is not supported`** by answering the handshake with the version your client asked for;
* **starts beside a running Studio immediately** (`--immediate`);
* **closes Roblox's MCP server when your client disconnects**, so no 20–35 MB processes pile up.

## Commands

```
restudio home            open the home window (what the app does)
restudio studio          start Roblox Studio right away
restudio open FILE.rbxl  open a place file
restudio stop            force-close Studio if it hangs
restudio status          memory use of Studio, its panels, MCP and Claude (RAM + swap)
restudio doctor          check your setup
restudio netcheck        does this network let Team Create through?
restudio profile [NAME]  potato | low | normal
restudio mcp-setup       connect Claude Code to Studio (one time)
restudio tune-system     stop Linux closing apps when memory runs out (one time, sudo)
restudio integrate       add the app, logo and link handlers (--remove to undo)
restudio update          get the newest compatibility layer
```

## Settings

`~/.config/skids-restudios/config`. Right-click the app → **Settings**.

```ini
profile = potato        # potato | low | normal
# fps_cap = 30          # viewport FPS cap, 0 = off
# webview_gpu = 0       # web panels (Toolbox, start page) on the GPU
# parallel_shaders = 0  # compile shaders on every core
# priority = 1          # Studio gets 4x CPU and disk weight
# protect_studio = 1    # memory emergency: close other apps before Studio
# vram_mb = 512         # video memory Studio may use (potato 512, low 768, normal: all)
# gamemode = 1          # use Feral GameMode when installed
# home = 1              # app opens the home window first; 0 = straight into Studio
```

| | potato (default) | low | normal |
|---|---|---|---|
| Viewport FPS cap | 30 | 45 | none |
| Shader compiling | 1 thread | 1 thread | all cores |
| Web panels on GPU | no (saves shared video RAM) | yes | yes |
| Low-graphics FastFlags | no shadows, grass, post-FX or MSAA; low textures | lighter | none |

Your own FastFlags go in `~/.config/skids-restudios/flags.json` (replaces the profile's): `{ "DFIntTaskSchedulerTargetFps": "60" }`.

Also set **File → Studio Settings → Rendering → Editor Quality Level → Level 1** once in Studio.

## Hyprland

Studio's windows don't need blur, shadows, animations or see-through opacity. Skipping them leaves the integrated GPU for the viewport. The second rule floats the home window in the middle of the screen:

```lua
hl.window_rule({
    match     = { class = "^(robloxstudiobeta\\.exe)$" },
    no_blur   = true,
    no_shadow = true,
    no_anim   = true,
    opacity   = "1.0 override",
})
hl.window_rule({
    match   = { class = "^(io\\.github\\.geotheskid\\.ReStudios)$" },
    float   = true,
    center  = true,
    opacity = "1.0 override",
})
```

### Studio's maximize button does nothing

Hyprland's default config ignores maximize requests from every app (a rule named `suppress-maximize-events`). Leave Studio out of it so its button works:

```lua
hl.window_rule({
    name  = "suppress-maximize-events",
    match = { class = "negative:^(robloxstudiobeta\\.exe)$" },
    suppress_event = "maximize",
})
```

### A panel has no close button (MCP, Output, Properties…)

Hyprland doesn't draw title bars. Studio's main window draws its own, but a panel you pop out of it (like the MCP panel) relies on the window manager for its ✕, so it has none. To close it, click inside the panel and press your close-window key (`Super + Q` in the default config). Only that panel closes; Studio stays open. To bring a panel back, use Studio's View tab.

## Where things live

* `~/.local/bin/restudio`: the program
* `~/.local/bin/restudio-home`: the home window
* `~/.local/share/skids-restudios/`: compatibility layer, Studio, logs
* `~/.config/skids-restudios/`: your settings

## Credits and license

GPL-3.0-or-later, like TuxBlox. See [NOTICE.md](NOTICE.md). Not affiliated with TuxBlox or Roblox Corporation. ReStudios runs the official, unmodified Roblox Studio.
