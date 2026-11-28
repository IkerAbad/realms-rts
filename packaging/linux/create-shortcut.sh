#!/bin/sh
# Creates the game's shortcut in the applications menu (only for your user).
set -eu
dir=$(cd "$(dirname "$0")" && pwd)
apps="${XDG_DATA_HOME:-$HOME/.local/share}/applications"
mkdir -p "$apps"
cat > "$apps/realms.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=Realms (working title)
Comment=Real-time strategy with logistics
Exec="$dir/realms"
Path=$dir
Terminal=false
Categories=Game;StrategyGame;
EOF
echo "Shortcut created in $apps/realms.desktop"
