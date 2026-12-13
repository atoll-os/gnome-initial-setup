#!/bin/sh
# existing-user-password.sh BIN: the password page in existing-user mode with "password_command=" in vendor.conf. A
# driver on the accessibility bus (existing-user-password.py) types a PIN into the page and goes on to the summary; the
# command, a stand-in that writes its standard input to a file, must have received exactly that PIN, once. Writes
# /etc/gnome-initial-setup/vendor.conf, so it runs as root in a throwaway container (a debian:sid with the build
# dependencies, dbus, at-spi2-core, gir1.2-atspi-2.0, python3-gi and xvfb: GTK puts
# its widgets on the accessibility bus on X11 and Wayland only, not broadway).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bin=${1:?usage: existing-user-password.sh BIN}
[ "$(id -u)" = 0 ] || { echo "existing-user-password.sh: run as root, in a container" >&2; exit 1; }
conf=/etc/gnome-initial-setup/vendor.conf
[ ! -e "$conf" ] || { echo "existing-user-password.sh: $conf exists, not touching it" >&2; exit 1; }
mkdir -p "$(dirname "$conf")"
t=$(mktemp -d)
cat > "$t/set-password" <<EOS
#!/bin/sh
cat >> "$t/received"
echo run >> "$t/runs"
EOS
chmod 755 "$t/set-password"
printf '[existing_user]\nenabled=true\nnew_user_pages=password\npassword_command=%s\n[pages]\nskip=keyboard;network;privacy;timezone\n' \
	"$t/set-password" > "$conf"
Xvfb :7 -screen 0 1080x2340x24 > /dev/null 2>&1 &
xvfb=$!
system=$(dbus-daemon --session --fork --print-address=1 --print-pid=1)
trap 'kill $xvfb $(echo "$system" | sed -n 2p) 2>/dev/null; rm -f "$conf"' EXIT
export DBUS_SYSTEM_BUS_ADDRESS="$(echo "$system" | sed -n 1p)"
fail=0
mkdir -p "$t/home"
XDG_CONFIG_HOME=$t/home GDK_BACKEND=x11 DISPLAY=:7 G_MESSAGES_DEBUG=InitialSetup \
	dbus-run-session -- sh -c "/usr/libexec/at-spi-bus-launcher --launch-immediately & sleep 1
		\"$bin\" --existing-user > \"$t/gis.log\" 2>&1 & gis=\$!
		python3 \"$here/existing-user-password.py\"; r=\$?; kill \$gis 2>/dev/null; exit \$r" || fail=1
check() { if [ "$2" = yes ]; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
check "the command got the PIN on its standard input" "$([ "$(cat "$t/received" 2>/dev/null)" = 2580 ] && echo yes || echo no)"
check "the command ran once" "$([ "$(wc -l < "$t/runs" 2>/dev/null)" = 1 ] && echo yes || echo no)"
[ $fail = 0 ] || grep -E "Page |WARNING|CRITICAL|ERROR" "$t/gis.log" | tail -15
exit $fail
