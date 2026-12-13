#!/bin/sh
# mobile-network-page.sh BIN: the mobile network page against python-dbusmock's ModemManager and NetworkManager on a
# private system bus. A driver on the accessibility bus (mobile-network-page.py) unlocks the mocked SIM, first with a
# wrong PIN, and turns mobile data on and off. Writes /etc/gnome-initial-setup/vendor.conf, so it runs as root in a
# throwaway container (a debian:sid with the build dependencies, libmm-glib-dev, dbus, at-spi2-core,
# gir1.2-atspi-2.0, python3-gi, python3-dbusmock, xvfb and xdotool).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bin=${1:?usage: mobile-network-page.sh BIN}
[ "$(id -u)" = 0 ] || { echo "mobile-network-page.sh: run as root, in a container" >&2; exit 1; }
conf=/etc/gnome-initial-setup/vendor.conf
[ ! -e "$conf" ] || { echo "mobile-network-page.sh: $conf exists, not touching it" >&2; exit 1; }
mkdir -p "$(dirname "$conf")"
t=$(mktemp -d)
printf '[existing_user]\nenabled=true\n[pages]\nskip=keyboard;network;privacy;timezone\n' > "$conf"
Xvfb :7 -screen 0 1080x2340x24 > /dev/null 2>&1 &
xvfb=$!
system=$(dbus-daemon --session --fork --print-address=1 --print-pid=1)
export DBUS_SYSTEM_BUS_ADDRESS="$(echo "$system" | sed -n 1p)"
python3 -m dbusmock --system --template modemmanager > "$t/mm.log" 2>&1 &
mm=$!
python3 -m dbusmock --system --template networkmanager > "$t/nm.log" 2>&1 &
nm=$!
trap 'kill $xvfb $mm $nm $(echo "$system" | sed -n 2p) 2>/dev/null; rm -f "$conf"' EXIT
conn=$(python3 "$here/mobile-network-page.py" setup)
fail=0
mkdir -p "$t/home"
XDG_CONFIG_HOME=$t/home GDK_BACKEND=x11 DISPLAY=:7 G_MESSAGES_DEBUG=InitialSetup \
	dbus-run-session -- sh -c "/usr/libexec/at-spi-bus-launcher --launch-immediately & sleep 1
		\"$bin\" --existing-user > \"$t/gis.log\" 2>&1 & gis=\$!
		python3 \"$here/mobile-network-page.py\" \"$conn\"; r=\$?; kill \$gis 2>/dev/null; exit \$r" || fail=1
[ $fail = 0 ] || { grep -E "Page |WARNING|CRITICAL|ERROR" "$t/gis.log" | tail -15; tail -n 5 "$t/mm.log"; grep -vE "GetSettings|GetAll|Get " "$t/nm.log" | tail -n 15; grep -iE "mobile|save|nm-" "$t/gis.log" | tail -n 8; }
exit $fail
