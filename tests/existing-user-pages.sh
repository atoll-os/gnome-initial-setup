#!/bin/sh
# existing-user-pages.sh BIN: runs BIN --existing-user with "[existing_user] enabled=true" in vendor.conf, with and
# without new_user_pages=, and checks which pages it shows (its debug lines "Page ID: shown|skipped"). Writes
# /etc/gnome-initial-setup/vendor.conf, so it runs as root in a throwaway container (a debian:sid with the build
# dependencies, dbus and gtk4-broadwayd, the display it opens its window on). The system bus is a bus of the test's
# own with nobody on it: the timezone page wants one for timedated and exits without it.
set -eu
bin=${1:?usage: existing-user-pages.sh BIN}
[ "$(id -u)" = 0 ] || { echo "existing-user-pages.sh: run as root, in a container" >&2; exit 1; }
conf=/etc/gnome-initial-setup/vendor.conf
[ ! -e "$conf" ] || { echo "existing-user-pages.sh: $conf exists, not touching it" >&2; exit 1; }
mkdir -p "$(dirname "$conf")"
fail=0
check() { if [ "$2" = yes ]; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
gtk4-broadwayd :7 > /dev/null 2>&1 &
broadway=$!
system=$(dbus-daemon --session --fork --print-address=1 --print-pid=1)
trap 'kill $broadway $(echo "$system" | sed -n 2p) 2>/dev/null; rm -f "$conf"' EXIT
export DBUS_SYSTEM_BUS_ADDRESS="$(echo "$system" | sed -n 1p)"
sleep 1
log=
run() {
	h=$(mktemp -d)
	log=$h.log
	XDG_CONFIG_HOME=$h GDK_BACKEND=broadway BROADWAY_DISPLAY=:7 G_MESSAGES_DEBUG=all \
		timeout 10 dbus-run-session -- "$bin" --existing-user > "$log" 2>&1 || true
}
page() { grep -oE "Page $1: (shown|skipped)" "$log" | tail -1 | sed 's/.*: //'; }
is() { [ "$(page "$1")" = "$2" ] && echo yes || echo no; }

printf '[existing_user]\nenabled=true\n' > "$conf"
run
grep -q "Page summary: shown" "$log" || { echo "existing-user-pages.sh: no page list in the log:" >&2; tail -20 "$log" >&2; exit 1; }
check "enabled=true: language shown" "$(is language shown)"
check "enabled=true: timezone skipped (new user only)" "$(is timezone skipped)"
[ "$(page password)" != shown ] && r=yes || r=no; check "enabled=true: password not shown (new user only)" "$r"

printf '[existing_user]\nenabled=true\nnew_user_pages=timezone\n' > "$conf"
run
check "new_user_pages=timezone: timezone shown" "$(is timezone shown)"
[ "$(page password)" != shown ] && r=yes || r=no; check "new_user_pages=timezone: password still not shown" "$r"
printf '[existing_user]\nenabled=true\nnew_user_pages=password\n' > "$conf"
run
[ "$(page password)" != shown ] && r=yes || r=no; check "new_user_pages=password without password_command: not shown" "$r"
check "new_user_pages=timezone: account still skipped" "$(is account skipped)"

printf '[existing_user]\nenabled=true\nnew_user_pages=timezone\n[pages]\nskip=timezone\n' > "$conf"
run
check "new_user_pages= with [pages] skip=timezone: skipped" "$(is timezone skipped)"
exit $fail
