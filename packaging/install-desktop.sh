#!/bin/sh
# Install the QEmacs launcher and icon for the current user.
#
#   packaging/install-desktop.sh [path/to/qegui]
#
# Without an argument the script looks for ./qegui in the repository root
# (the output of `make qegui`) and otherwise leaves Exec=qegui to be found in PATH.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(dirname "$here")
data=${XDG_DATA_HOME:-$HOME/.local/share}
icons=$data/icons/hicolor
apps=$data/applications

if [ $# -ge 1 ]; then
    exe=$(cd "$(dirname "$1")" && pwd)/$(basename "$1")
elif [ -x "$root/qegui" ]; then
    exe=$root/qegui
else
    exe=qegui
fi

install -d "$apps" "$icons/scalable/apps"
install -m 644 "$here/qemacs.svg" "$icons/scalable/apps/qemacs.svg"
for png in "$here"/icons/qemacs-*.png; do
    size=$(basename "$png" .png); size=${size#qemacs-}
    install -d "$icons/${size}x${size}/apps"
    install -m 644 "$png" "$icons/${size}x${size}/apps/qemacs.png"
done

tmp=$(mktemp)
sed "s|^Exec=.*|Exec=$exe %F|" "$here/qemacs.desktop" > "$tmp"
install -m 644 "$tmp" "$apps/qemacs.desktop"
rm -f "$tmp"

if command -v desktop-file-validate >/dev/null 2>&1; then
    desktop-file-validate "$apps/qemacs.desktop"
fi
if command -v update-desktop-database >/dev/null 2>&1; then
    update-desktop-database "$apps" >/dev/null 2>&1 || true
fi
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    gtk-update-icon-cache -q -t -f "$icons" >/dev/null 2>&1 || true
fi

echo "installed $apps/qemacs.desktop (Exec=$exe %F)"
echo "installed icons under $icons"
