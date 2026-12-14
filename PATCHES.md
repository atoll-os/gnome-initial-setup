# Atoll's patches to GNOME Initial Setup

`atoll-51` is upstream's [gnome-initial-setup](https://gitlab.gnome.org/GNOME/gnome-initial-setup) tag `51.1`
(the version in Debian sid) plus the commits below, rebased onto every upstream tag. Atoll builds it as the Debian
package `gnome-initial-setup` (`atoll/initial-setup` in [atoll-os/atoll](https://github.com/atoll-os/atoll)) for its
phones, where it runs once on the first login of the user the image comes with.
Every commit is written to go upstream; offering one there is done by hand, not by an agent.

| Commit | From | State |
| --- | --- | --- |
| gnome-initial-setup: Let vendor.conf turn existing-user mode back on | Atoll | carried |
| gnome-initial-setup: Let vendor.conf name a stamp of its own | Atoll | carried |
| gnome-initial-setup: Let vendor.conf show new-user pages to an existing user | Atoll | carried |
| password: Let an existing user set the password through a vendor program | Atoll | carried |
| mobile-network: Add a page that unlocks the SIM and turns mobile data on or off | Atoll | carried |
| summary: Offer an existing user to log out after a language change | Atoll | carried |
| mobile-network: Offer mobile data while the SIM reports PIN2 | Atoll | carried |

Without `[existing_user] enabled=true` in `vendor.conf` Initial Setup behaves as upstream.
With it, `stamp=NAME` names a second stamp in `~/.config` that only a run in existing-user mode writes; a phone
whose earlier logins already wrote `gnome-initial-setup-done` starts Initial Setup on that one's absence instead (a
drop-in for `gnome-initial-setup-first-login.service`, shipped by the system, swaps the condition).
`new_user_pages=` lists pages that otherwise only a new user sees and that also run in that mode (Atoll: `timezone`).
`password_command=PATH` lets the password page run in that mode too: PATH, run as the user, gets the new password
(a PIN of four digits will do) on its standard input; without it the page is not offered there.
The mobile network page (`mobile_network`, after `network`; Meson option `mobile_network`, needs mm-glib) shows
only while ModemManager has a modem, in both modes: it takes the SIM PIN and switches mobile data the way GNOME
Settings' Mobile Network panel does, through the autoconnect flag of the gsm connection for that SIM.
An existing user's session keeps the language it started with: where the language page chose another one, the
summary says that the next login brings it and offers to log out now (gnome-session's `Logout`, no confirmation).
`tests/existing-user-mode.sh` checks both ways; it writes `/etc/gnome-initial-setup/vendor.conf` and so runs as
root in a container, after a build:

```sh
meson setup _build && ninja -C _build
sh tests/existing-user-mode.sh _build/gnome-initial-setup/gnome-initial-setup
sh tests/existing-user-pages.sh _build/gnome-initial-setup/gnome-initial-setup  # also needs dbus, gtk4-broadwayd
sh tests/existing-user-password.sh _build/gnome-initial-setup/gnome-initial-setup  # also at-spi2-core, python3-gi, xvfb
sh tests/mobile-network-page.sh _build/gnome-initial-setup/gnome-initial-setup  # also python3-dbusmock, xdotool
sh tests/existing-user-language.sh _build/gnome-initial-setup/gnome-initial-setup  # also locales-all, libglib2.0-bin
```
