#!/usr/bin/env bash
# Installs the HakimOS agent + Studio on Ubuntu (22.04 or newer; other apt-based distros should work too).
# Run it from the repository folder:   bash install-linux.sh
# Remove again:  systemctl --user disable --now hakimos-agent; rm -rf ~/.local/share/hakimos \
#                ~/.config/systemd/user/hakimos-agent.service ~/.local/share/applications/hakimos-studio.desktop
set -euo pipefail

SRC="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
DEST="$HOME/.local/share/hakimos"

echo "==> 1/5  Packages (needs your sudo password)"
sudo apt-get update
sudo apt-get install -y build-essential pkg-config curl git adb xdotool wireplumber pipewire-pulse

echo "==> 2/5  Rust"
if ! command -v cargo >/dev/null 2>&1; then
    curl --proto '=https' --tlsv1.2 -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal
fi
# shellcheck disable=SC1091
[ -f "$HOME/.cargo/env" ] && . "$HOME/.cargo/env"

echo "==> 3/5  Building the agent (a few minutes the first time)"
cargo build --release --manifest-path "$SRC/agent/Cargo.toml"

echo "==> 4/5  Installing to $DEST"
mkdir -p "$DEST/bin" "$DEST/profiles" "$DEST/extensions" "$DEST/registry"
install -m 755 "$SRC/agent/target/release/tabdeck-agent" "$DEST/bin/tabdeck-agent"
cp -r "$SRC/extensions/." "$DEST/extensions/"
cp -r "$SRC/registry/." "$DEST/registry/"
# Never overwrite a layout that is already installed.
[ -f "$DEST/profiles/default.json" ] || cp "$SRC/profiles/default.json" "$DEST/profiles/"

echo "==> 5/5  Autostart and Studio launcher"
mkdir -p "$HOME/.config/systemd/user" "$HOME/.local/share/applications"
cat > "$HOME/.config/systemd/user/hakimos-agent.service" <<UNIT
[Unit]
Description=HakimOS agent (talks to the tablet)

[Service]
ExecStart=$DEST/bin/tabdeck-agent
WorkingDirectory=$DEST/bin
Restart=on-failure

[Install]
WantedBy=default.target
UNIT
cat > "$HOME/.local/share/applications/hakimos-studio.desktop" <<DESKTOP
[Desktop Entry]
Type=Application
Name=HakimOS Studio
Comment=Edit what your tablet shows
Exec=$DEST/bin/tabdeck-agent --studio
Terminal=false
Categories=Utility;
DESKTOP
systemctl --user daemon-reload
systemctl --user enable --now hakimos-agent.service
# Keep the agent running while you are logged out of the desktop (optional, harmless).
loginctl enable-linger "$USER" 2>/dev/null || true

cat <<DONE

Done.
  * The agent now runs in the background and starts at login.
  * Open Studio from your app menu ("HakimOS Studio"), or run:  $DEST/bin/tabdeck-agent --studio
  * Plug in the tablet over USB and accept "Allow USB debugging" if it asks. Check with:  adb devices
  * Optional: install PowerShell 7 ("pwsh") if you want the extensions that use PowerShell (weather, calendar, ...).
DONE
