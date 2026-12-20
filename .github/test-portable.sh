#!/bin/bash
# Run as root on a disposable machine: tests the portable Linux download.
# Usage: test-portable.sh DIR_WITH_INSTALL_SH
set -euxo pipefail
cd "$1"
blocked() { dig +tries=1 "$1" @8.8.8.8 > /tmp/dig.txt; grep -q NXDOMAIN /tmp/dig.txt; }

./install.sh
blocked doubleclick.net
dig +short github.com @8.8.8.8 | grep .

# Updating must keep the user's blocklist
echo "example.org" >> /etc/url-block/blocklist.txt
./install.sh
blocked example.org

./install.sh --uninstall
test -f /etc/url-block/blocklist.txt
if blocked doubleclick.net; then echo "still blocking after uninstall"; exit 1; fi
if iptables -t nat -S | grep 15353; then echo "redirect rules left behind"; exit 1; fi
echo "All checks passed"
