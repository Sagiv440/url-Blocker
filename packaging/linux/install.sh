#!/bin/sh
# Installs url-block as a systemd service.
#   sudo ./install.sh              install or update
#   sudo ./install.sh --uninstall  remove (keeps /etc/url-block)
set -eu

BIN=/usr/local/bin/url-block
UNIT=/etc/systemd/system/url-block.service
CONF=/etc/url-block
PATH="$PATH:/usr/local/sbin:/usr/sbin:/sbin"

die() { echo "Error: $*" >&2; exit 1; }

cd "$(dirname "$0")"

case "${1:-}" in
    ''|--uninstall) ;;
    *) echo "Usage: sudo ./install.sh [--uninstall]" >&2; exit 2 ;;
esac

[ "$(id -u)" -eq 0 ] || die "run this with sudo."
[ -d /run/systemd/system ] || die "this installer needs a system that uses systemd."

if [ "${1:-}" = --uninstall ]; then
    # Stopping the service also removes its DNS redirect rules
    systemctl disable --now url-block.service 2>/dev/null || true
    rm -f "$UNIT" "$BIN"
    systemctl daemon-reload
    echo "url-block was removed. Your blocklist and settings are still in $CONF."
    exit 0
fi

[ "$(uname -m)" = x86_64 ] || die "this download is for 64-bit Intel/AMD only. Build from source instead."
if [ -e /usr/bin/url-block ]; then
    die "url-block is already installed in /usr/bin (from a package or a source build). Remove that first."
fi
if ! command -v iptables >/dev/null 2>&1; then
    die "iptables is missing. Install it, then run this again:
  Fedora:    sudo dnf install iptables-nft
  Arch:      sudo pacman -S iptables
  openSUSE:  sudo zypper install iptables"
fi
iptables -t nat -L OUTPUT -n >/dev/null 2>&1 ||
    die "iptables does not work on this system. If you just updated the kernel, reboot and try again."

install -D -m 755 url-block "$BIN"
install -d "$CONF"
for f in blocklist.txt url-block.conf; do
    [ -e "$CONF/$f" ] || install -m 644 "$f" "$CONF/$f"
done
sed "s|/usr/bin/url-block|$BIN|" url-block.service > "$UNIT"
chmod 644 "$UNIT"

systemctl daemon-reload
systemctl enable url-block.service
systemctl restart url-block.service
sleep 2
if ! systemctl is-active --quiet url-block.service; then
    journalctl -u url-block.service -n 20 --no-pager >&2 || true
    die "url-block was installed, but it did not start. See the messages above."
fi

echo "url-block is installed and blocking. Restart your browser to apply it there."
echo "Blocklist: $CONF/blocklist.txt"
