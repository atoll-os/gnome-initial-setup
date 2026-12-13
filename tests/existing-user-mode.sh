#!/bin/sh
# existing-user-mode.sh BIN: runs BIN --existing-user with and without "[existing_user] enabled=true" in vendor.conf
# and checks whether it skips the mode and writes its stamps. Writes /etc/gnome-initial-setup/vendor.conf (and
# /etc/sysconfig/anaconda), so it runs as root in a throwaway container (a debian:sid with the build dependencies);
# no display needed, the mode is decided before one is opened.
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
	own=no; [ -e "$h/vendor-first-start-done" ] && own=yes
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
# A run that ends at once in existing-user mode (the installer turned the tools off) writes the vendor's own stamp
anaconda=/etc/sysconfig/anaconda
[ ! -e "$anaconda" ] || { echo "existing-user-mode.sh: $anaconda exists, not touching it" >&2; exit 1; }
mkdir -p "$(dirname "$anaconda")"
printf '[General]\npost_install_tools_disabled=true\n' > "$anaconda"
printf '[existing_user]\nenabled=true\nstamp=vendor-first-start-done\n' > "$conf"
run
check "stamp=: both stamps written by a run in existing-user mode" "$([ "$stamp$own" = yesyes ] && echo yes || echo no)"
printf '[existing_user]\nenabled=false\nstamp=vendor-first-start-done\n' > "$conf"
run
[ "$own" = no ] && r=yes || r=no; check "stamp= with enabled=false: only upstream's stamp" "$r"
printf '[existing_user]\nenabled=true\nstamp=../vendor-first-start-done\n' > "$conf"
run
[ "$stamp" = yes ] && [ ! -e "$h/../vendor-first-start-done" ] && r=yes || r=no
check "stamp= with a path: ignored" "$r"
rm -f "$anaconda" "$conf"
exit $fail
