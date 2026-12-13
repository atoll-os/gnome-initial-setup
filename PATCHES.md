# Atoll's patches to GNOME Initial Setup

`atoll-51` is upstream's [gnome-initial-setup](https://gitlab.gnome.org/GNOME/gnome-initial-setup) tag `51.1`
(the version in Debian sid) plus the commits below, rebased onto every upstream tag. Atoll builds it as the Debian
package `gnome-initial-setup` (`atoll/initial-setup` in [atoll-os/atoll](https://github.com/atoll-os/atoll)) for its
phones, where it runs once on the first login of the user the image comes with.
Every commit is written to go upstream; offering one there is done by hand, not by an agent.

| Commit | From | State |
| --- | --- | --- |
| gnome-initial-setup: Let vendor.conf turn existing-user mode back on | Atoll | carried |

Without `[existing_user] enabled=true` in `vendor.conf` Initial Setup behaves as upstream.
`tests/existing-user-mode.sh` checks both ways; it writes `/etc/gnome-initial-setup/vendor.conf` and so runs as
root in a container, after a build:

```sh
meson setup _build && ninja -C _build
sh tests/existing-user-mode.sh _build/gnome-initial-setup/gnome-initial-setup
```
