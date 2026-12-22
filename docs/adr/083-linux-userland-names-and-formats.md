# ADR 083 — Userland follows Linux: command, daemon and configuration names and formats

Status: Proposed 2026-12-22. Extends [ADR 019](019-linux-device-interface-semantics.md) from `/dev` to the rest of userland; consistent with [ADR 079](079-network-interfaces-netdev-layer.md) (policy in userspace daemons).

## Context

[ADR 019](019-linux-device-interface-semantics.md) made the app-facing device interfaces mirror Linux, so that what people already know transfers. It says nothing about the commands, the daemons and their configuration files. Without a rule, each new spec named and formatted them afresh: the first draft of the network-services spec proposed `netd`, `ap_daemon`, an `ap` command and YAML configuration, where Linux users expect `hostapd`, `dnsmasq` and their own file formats. Nobody had to justify the invention, because nothing asked for it.

## Decision

1. **A command takes the Linux (BusyBox where it differs) name, flags and output shape** when one exists: `ls`, `ps`, `kill`, `ifconfig`, `iw`, `ping`, `wget`, `dmesg`, ... A subset of the flags is fine; a flag that exists on Linux keeps its meaning, and an unsupported one is refused with a message, never reinterpreted.
2. **A daemon takes the name of the Linux daemon that does the same job** (`hostapd`, `dnsmasq`, `syslogd`, `wpa_supplicant`, `crond`, ...), and **reads that daemon's own configuration format and path** (`/etc/hostapd/hostapd.conf`, `/etc/dnsmasq.conf`, ...), a documented subset. A key outside the subset is refused by name. Per-device state that must survive an image update overrides the `/etc` file from `/data/<daemon>/` (as [ADR 080](080-per-app-data-directories.md) places data).
3. **Configuration is done on the device too.** A configuration that a person needs to change (a network, an access point, a service on/off) can be written on the board itself, by the shell, `edit` or an app, never only from a PC.
4. **A name or format with no Linux equivalent is allowed only with a written reason** in the spec that introduces it (the Linux tool it was compared against and why it does not fit). A reviewer or verifier refuses an invented name or format that carries no such reason.

## Consequences

- Specs list, for every command, daemon and configuration file they add, the Linux counterpart they follow or the reason there is none.
- Existing names that predate this ADR and differ from Linux are a debt to review, not renamed by this ADR: `wifi_daemon` with `known.yaml` (Linux: `wpa_supplicant` with `wpa_supplicant.conf`), `logd` (`syslogd`), `klog` (`dmesg`), `services`/`start`/`stop`/`restart` (no single Linux equivalent; closest is a service manager), `sd`, `usbmode`, `battery`, `gpio`, `i2c` (closest: `i2cdetect`/`i2cget`/`i2cset`, `gpioget`/`gpioset`). Each rename is its own decision, with a compatibility path for scripts and profiles.
- YAML stays for DuneOS's own declarative files that have no Linux counterpart: `board.yaml`, `init.yaml`, app manifests, image profiles.

## Alternatives

- **DuneOS-specific names with a uniform YAML configuration.** One format to parse, but every user relearns every tool, and documentation written for Linux does not apply. Rejected.
- **Exact upstream binaries.** Out of reach on a microcontroller with no MMU and tens of KiB of RAM; this ADR asks for the interface, not the implementation.
