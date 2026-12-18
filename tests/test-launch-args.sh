#!/bin/sh
# Checks what the app menu entry hands to Studio: links pass through unchanged,
# and a file:// URI from a file manager is decoded and mapped into Studio's drive.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
mkdir -p "$root/compat" "$root/runtime/pfx/drive_c/users/me/AppData/Local/Roblox/Versions/version-x" "$root/home/My Games"
touch "$root/runtime/pfx/drive_c/users/me/AppData/Local/Roblox/Versions/version-x/RobloxStudioBeta.exe"
# Fake layer: records the arguments after "run", and the graphics settings.
printf '#!/bin/sh\nshift\nprintf "%%s\\n" "$DXVK_CONFIG" > "%s/dxvk"\nprintf "%%s\\n" "$@" > "%s/args"\n' "$root" "$root" > "$root/compat/main"
chmod +x "$root/compat/main"
touch "$root/home/My Games/Obby 1.rbxl"

rs() { HOME="$root/home" RESTUDIO_ROOT="$root" XDG_CONFIG_HOME="$root/cfg" XDG_RUNTIME_DIR= RESTUDIO_NOTIFY=0 "$here/restudio" "$@" 2>/dev/null; }
wait_args() { for _ in 1 2 3 4 5 6 7 8 9 10; do [ -s "$root/args" ] && return 0; sleep 0.2; done; return 1; }

rs launch "roblox-studio-auth:1+launchmode:edit"
wait_args
grep -qx 'roblox-studio-auth:1+launchmode:edit' "$root/args" || { echo "FAIL: link"; cat "$root/args"; exit 1; }

: > "$root/args.done"
mv "$root/args" "$root/args.done"
rs launch "file://$root/home/My%20Games/Obby%201.rbxl"
wait_args
grep -qx 'C:\\users\\me\\files\\My Games\\Obby 1.rbxl' "$root/args" || { echo "FAIL: file"; cat "$root/args"; exit 1; }

# The potato profile tells Studio it has 512 MB of video memory (it's shared
# RAM on these laptops); "normal" leaves it alone.
grep -q 'dxgi.maxDeviceMemory=512;dxgi.maxSharedMemory=512' "$root/dxvk" || { echo "FAIL: vram cap"; cat "$root/dxvk"; exit 1; }
rs profile normal >/dev/null
mv "$root/args" "$root/args.done"
rs launch "roblox-studio-auth:1+launchmode:edit"
wait_args
if grep -q maxDeviceMemory "$root/dxvk"; then echo "FAIL: normal profile capped"; cat "$root/dxvk"; exit 1; fi

# With no screen, the app entry goes straight to Studio instead of the home window.
mv "$root/args" "$root/args.done"
WAYLAND_DISPLAY= DISPLAY= rs launch
wait_args || { echo "FAIL: launch without a screen"; exit 1; }
echo "PASS"
