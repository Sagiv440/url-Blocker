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

# The DNS server setting applies without a restart, and typos are ignored
conf=/etc/url-block/url-block.conf
sed -i 's/^upstream.*/upstream = 192.0.2.1/' "$conf" # an address that never answers
sleep 5
if dig +tries=1 +time=2 github.com @8.8.8.8 > /tmp/dig.txt; then echo "new DNS server not used"; exit 1; fi
sed -i 's/^upstream.*/upstream = 1.1.1.1/' "$conf"
sleep 8
dig +short github.com @8.8.8.8 | grep .
sed -i 's/^upstream.*/upstream = 1.1.1.l/' "$conf"
sleep 5
dig +short github.com @8.8.8.8 | grep .
journalctl -u url-block --no-pager | grep "Ignored invalid DNS server"

./install.sh --uninstall
test -f /etc/url-block/blocklist.txt
if blocked doubleclick.net; then echo "still blocking after uninstall"; exit 1; fi
if iptables -t nat -S | grep 15353; then echo "redirect rules left behind"; exit 1; fi
echo "All checks passed"
