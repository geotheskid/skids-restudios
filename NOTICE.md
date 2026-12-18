# Credits

#1 Skids ReStudios is built on **TuxBlox** (https://github.com/tuxblox/tuxblox),
Copyright (C) 2026 TuxBlox Developers, licensed GPL-3.0-or-later.

* The launch, install, Studio self-update and MCP gateway logic in `src/restudio.c`
  follows TuxBlox's launcher (`launcher/src/headless_launch.cpp`, `launch_paths.cpp`,
  `process_launcher.cpp`, `roblox_autoupdate.cpp`, `fastflag_file.cpp`) and its
  `studio-mcp` gateway, rewritten as one small C program without GTK.
* Roblox Studio runs through **TuxBlox's compatibility layer** (its Wine 11 / Proton
  build). This project does not ship or modify it: `restudio install` downloads the
  official, checksum-verified release from `setup.tuxblox.net`, or reuses the copy
  TuxBlox already installed. Its licences are in TuxBlox's `third_party_licenses/`.

This project is not affiliated with TuxBlox or Roblox Corporation. Roblox is a
trademark of Roblox Corporation. Roblox Studio is downloaded from Roblox's own
servers and runs unmodified.
