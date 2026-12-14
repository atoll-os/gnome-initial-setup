#!/bin/sh
# existing-user-language.sh BIN: the summary page in existing-user mode after the language page. An existing user's
# session keeps the language it started with, so where the language page chose another one the summary says the new
# one comes with the next login and offers to log out now, through org.gnome.SessionManager's Logout (python-dbusmock
# stands in for gnome-session); where it did not, the summary offers no such thing. A driver on the accessibility bus
# (existing-user-language.py) picks the language and reads the summary. Writes /etc/gnome-initial-setup/vendor.conf,
# so it runs as root in a throwaway container (a debian:sid with the build dependencies, dbus, at-spi2-core,
# gir1.2-atspi-2.0, python3-gi, python3-dbusmock, libglib2.0-bin for gdbus, xvfb, xdotool and locales-all: the session
# starts in en_US.UTF-8).
set -eu
here=$(cd "$(dirname "$0")" && pwd)
bin=${1:?usage: existing-user-language.sh BIN}
[ "$(id -u)" = 0 ] || { echo "existing-user-language.sh: run as root, in a container" >&2; exit 1; }
conf=/etc/gnome-initial-setup/vendor.conf
[ ! -e "$conf" ] || { echo "existing-user-language.sh: $conf exists, not touching it" >&2; exit 1; }
command -v gdbus > /dev/null || { echo "existing-user-language.sh: no gdbus (libglib2.0-bin)" >&2; exit 1; }
mkdir -p "$(dirname "$conf")"
printf '[existing_user]\nenabled=true\nstamp=language-test-done\n[pages]\nskip=keyboard;network;privacy;timezone\n' > "$conf"
t=$(mktemp -d)
Xvfb :7 -screen 0 1080x2340x24 > /dev/null 2>&1 &
xvfb=$!
system=$(dbus-daemon --session --fork --print-address=1 --print-pid=1)
trap 'kill $xvfb $(echo "$system" | sed -n 2p) 2>/dev/null; rm -f "$conf"' EXIT
export DBUS_SYSTEM_BUS_ADDRESS="$(echo "$system" | sed -n 1p)"
fail=0
check() { if [ "$2" = yes ]; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
# run CASE: Initial Setup in a session of its own with a stand-in session manager, driven through CASE ("change" picks
# Deutsch and logs out from the summary, "keep" goes on in English and starts)
run() {
	mkdir -p "$t/$1"
	LANG=en_US.UTF-8 LC_ALL= XDG_CONFIG_HOME=$t/$1 GDK_BACKEND=x11 DISPLAY=:7 G_MESSAGES_DEBUG=InitialSetup \
		dbus-run-session -- sh -c "python3 -m dbusmock -l \"$t/$1/sm.log\" org.gnome.SessionManager /org/gnome/SessionManager \
				org.gnome.SessionManager > /dev/null 2>&1 &
			sleep 1
			gdbus call --session -d org.gnome.SessionManager -o /org/gnome/SessionManager \
				-m org.freedesktop.DBus.Mock.AddMethod org.gnome.SessionManager Logout u '' '' > /dev/null
			gdbus call --session -d org.gnome.SessionManager -o /org/gnome/SessionManager \
				-m org.freedesktop.DBus.Mock.AddMethod org.gnome.SessionManager RegisterClient ss o \
				'ret = \"/org/gnome/SessionManager/Client1\"' > /dev/null
			/usr/libexec/at-spi-bus-launcher --launch-immediately & sleep 1
			\"$bin\" --existing-user > \"$t/$1/gis.log\" 2>&1 & gis=\$!
			python3 \"$here/existing-user-language.py\" $1; r=\$?
			for i in 1 2 3 4 5 6 7 8 9 10; do kill -0 \$gis 2>/dev/null || break; sleep 0.5; done
			kill -0 \$gis 2>/dev/null && { echo 'FAIL Initial Setup quit'; kill \$gis; r=1; }
			exit \$r" || fail=1
	[ $fail = 0 ] || grep -E "Page |WARNING|CRITICAL|ERROR" "$t/$1/gis.log" | tail -15
}
run change
check "change: the session manager was asked to log out, without a confirmation (mode 1)" \
	"$(grep -q 'Logout 1$' "$t/change/sm.log" 2> /dev/null && echo yes || echo no)"
check "change: the stamp written before the logout" \
	"$([ -e "$t/change/language-test-done" ] && echo yes || echo no)"
run keep
check "keep: no logout" "$(grep -q 'Logout' "$t/keep/sm.log" 2> /dev/null && echo no || echo yes)"
check "keep: the stamp written" "$([ -e "$t/keep/language-test-done" ] && echo yes || echo no)"
exit $fail
