#!/bin/sh
# existing-user-mode.sh BIN: runs BIN --existing-user with and without "[existing_user] enabled=true" in vendor.conf
# and checks whether it skips the mode and writes its stamp. Writes /etc/gnome-initial-setup/vendor.conf, so it runs as
# root in a throwaway container (a debian:sid with the build dependencies); no display needed, the mode is decided
# before one is opened.
set -eu
bin=${1:?usage: existing-user-mode.sh BIN}
[ "$(id -u)" = 0 ] || { echo "existing-user-mode.sh: run as root, in a container" >&2; exit 1; }
conf=/etc/gnome-initial-setup/vendor.conf
mkdir -p "$(dirname "$conf")"
fail=0
check() { if [ "$2" = yes ]; then echo "PASS $1"; else echo "FAIL $1"; fail=1; fi; }
run() {
	h=$(mktemp -d)
	XDG_CONFIG_HOME=$h timeout 20 "$bin" --existing-user > "$h.log" 2>&1 || true
	skipped=no; grep -q "Skipping gnome-initial-setup for existing user" "$h.log" && skipped=yes
	stamp=no; [ -e "$h/gnome-initial-setup-done" ] && stamp=yes
	return 0
}
rm -f "$conf"
run
check "no vendor.conf: existing-user mode skipped as upstream" "$skipped"
check "no vendor.conf: the stamp written" "$stamp"
printf '[existing_user]\nenabled=false\n' > "$conf"
run
check "enabled=false: skipped" "$skipped"
printf '[existing_user]\nenabled=true\n' > "$conf"
run
[ "$skipped" = no ] && r=yes || r=no; check "enabled=true: not skipped" "$r"
[ "$stamp" = no ] && r=yes || r=no; check "enabled=true: no stamp before the setup has run" "$r"
rm -f "$conf"
exit $fail
