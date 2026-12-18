# #1 Skids ReStudios 🏆

**Roblox Studio on Linux, super duper light.** Made for cheap laptops (4 GB RAM, 2-core CPU, integrated graphics) that need to run Roblox Studio *and* Claude at the same time.

Built from [TuxBlox](https://github.com/tuxblox/tuxblox)'s code: its GTK launcher is replaced by **one 43 KB C program** with no dependencies.

| | TuxBlox launcher | **ReStudios** |
|---|---|---|
| Launcher size | 13.9 MB + 40 MB UI library | **43 KB** |
| Startup | GTK window | **~1 ms** |
| Memory while Studio runs | launcher/watcher can stay open | **0 MB**: it hands over to Studio and exits |
| Dependencies | GTK 4, libadwaita, WebKit… | **just libc** (uses `curl`, `tar`, `zstd` to install) |
| Low-end tuning | manual | **built in**: `potato` profile |
| MCP for Claude | gateway | gateway **+ protocol-version fix** |

> Roblox Studio itself is still Roblox Studio: expect it to use about 1–1.5 GB. ReStudios cuts everything *around* it to zero and makes Studio do less work per frame.

## Install

```bash
git clone https://github.com/geotheskid/skids-restudios
cd skids-restudios
make install          # builds in under a second, installs to ~/.local/bin
restudio install      # gets the compatibility layer (reuses TuxBlox's if you have it)
restudio desktop      # optional: adds "#1 Skids ReStudios" to your app menu
restudio studio       # first run installs Roblox Studio, then opens it
```

You need `gcc` (or `clang`), `make`, `curl`, `tar` and `zstd`. Every distro has them.

## Connect Claude (MCP)

```bash
restudio mcp-setup
```

Then, once in Studio: **Assistant → … → Manage MCP Servers → Enable Studio as MCP server**. Keep Studio open with a place loaded and restart Claude Code.

**Other MCP clients:** use command `~/.local/bin/restudio` with args `["mcp"]`.

The gateway also fixes `Server's protocol version is not supported`: if Studio answers with a newer MCP version than your client accepts, the handshake is answered with the version the client asked for.

## Commands

```
restudio studio          start Roblox Studio
restudio open FILE.rbxl  open a place file
restudio stop            force-close Studio if it hangs
restudio profile [NAME]  potato | low | normal
restudio mcp-setup       connect Claude Code (one time)
restudio status          memory use of Studio, its panels, MCP and Claude
restudio doctor          check your setup
restudio update          get the newest compatibility layer
```

## Profiles and customizing

| | potato (default) | low | normal |
|---|---|---|---|
| Viewport FPS cap | 30 | 45 | none |
| Shader compiling | 1 thread | 1 thread | all cores |
| Web panels on GPU | no (saves shared video RAM) | yes | yes |
| Low-graphics FastFlags | no shadows, grass, post-FX or MSAA; low textures | lighter | none |

Edit `~/.config/skids-restudios/config` to override anything:

```ini
profile = potato
fps_cap = 40
webview_gpu = 1
```

Add your own FastFlags in `~/.config/skids-restudios/flags.json` (replaces the profile's flags):

```json
{ "DFIntTaskSchedulerTargetFps": "60" }
```

Also set **File → Studio Settings → Rendering → Editor Quality Level → Level 1** once in Studio.

## Tips for 4 GB laptops

**If your apps or browser tabs suddenly close:** that's Linux's out-of-memory guard (`systemd-oomd`), not Studio. When RAM and swap pass 90% it force-closes the biggest app, often your browser (all tabs at once) or the Claude app. ReStudios runs Studio as its own app so it isn't taken down with them, and warns you at launch when memory is tight. Run `restudio status` to see what's using memory.


* **Use Claude Code in a terminal, not the desktop app.** The desktop app is a whole browser (around 1 GB). `restudio status` shows you.
* Keep zram swap on (`restudio doctor` checks).
* Close browser tabs while Studio is open.
* Hyprland: `animations { enabled = false }` and `decoration { blur { enabled = false } }`.

## Where things live

* `~/.local/bin/restudio`: the program
* `~/.local/share/skids-restudios/`: compatibility layer, Studio and logs
* `~/.config/skids-restudios/`: your settings

## Credits and license

GPL-3.0-or-later, like TuxBlox. See [NOTICE.md](NOTICE.md). This project is not affiliated with TuxBlox or Roblox Corporation. It runs the official, unmodified Roblox Studio.
