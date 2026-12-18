#!/bin/sh
# Checks the MCP gateway against a fake Studio server that answers with a
# newer protocol version than the client asked for.
set -eu
here=$(cd "$(dirname "$0")/.." && pwd)
root=$(mktemp -d)
trap 'rm -rf "$root"' EXIT
mkdir -p "$root/compat" "$root/runtime/pfx/drive_c/users/test/AppData/Local/Roblox/Versions/version-x"
touch "$root/runtime/pfx/drive_c/users/test/AppData/Local/Roblox/Versions/version-x/StudioMCP.exe"
cat > "$root/compat/main" <<'FAKE'
#!/bin/sh
while IFS= read -r line; do
  case "$line" in
    *'"initialize"'*) echo '{"jsonrpc":"2.0","id":1,"result":{"protocolVersion":"2026-07-28","capabilities":{"tools":{}},"serverInfo":{"name":"fake"}}}' ;;
    *'"tools/list"'*) echo '{"jsonrpc":"2.0","id":2,"result":{"tools":[{"name":"run_code","protocolVersion":"2026-07-28"}]}}' ;;
  esac
done
FAKE
chmod +x "$root/compat/main"
out=$(printf '%s\n' \
  '{"jsonrpc":"2.0","id":1,"method":"initialize","params":{"protocolVersion":"2025-06-18","capabilities":{}}}' \
  '{"jsonrpc":"2.0","method":"notifications/initialized"}' \
  '{"jsonrpc":"2.0","id":2,"method":"tools/list"}' \
  | RESTUDIO_NOTIFY=0 RESTUDIO_ROOT="$root" XDG_CONFIG_HOME="$root/cfg" "$here/restudio" mcp 2>/dev/null)
echo "$out"
echo "$out" | head -1 | grep -q '"protocolVersion":"2025-06-18"' || { echo "FAIL: handshake not fixed"; exit 1; }
echo "$out" | sed -n 2p | grep -q '"protocolVersion":"2026-07-28"' || { echo "FAIL: later messages must pass through untouched"; exit 1; }
echo "PASS"
