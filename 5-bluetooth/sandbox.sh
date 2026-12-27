#!/bin/bash
# SPDX-License-Identifier: GPL-3.0-or-later
# Run a command with the unpacked build tools, without network and without access to the rest of the computer.
# usage: bash sandbox.sh <project dir, mounted at /build> <command...>
B=${EFR_BUILD:-$HOME/efr-build}; mkdir -p "$B/home"; P=$(realpath "$1"); shift
exec bwrap --unshare-all --die-with-parent --ro-bind /usr /usr --symlink usr/lib /lib --symlink usr/lib64 /lib64 --symlink usr/bin /bin \
  --ro-bind-try /etc/fonts /etc/fonts --ro-bind /etc/passwd /etc/passwd --ro-bind-try /etc/alternatives /etc/alternatives \
  --proc /proc --dev /dev --tmpfs /tmp --tmpfs /opt \
  --bind $B/layer-silabs/opt/silabs /opt/silabs --ro-bind $B/layer-toolchains/opt/toolchains /opt/toolchains \
  --ro-bind $B/gecko_sdk /gecko_sdk --ro-bind $B/lib /raillib --bind $B/home /root --bind "$P" /build --chdir /build --setenv HOME /root \
  --setenv PATH /opt/toolchains/gcc-arm-none-eabi/bin:/opt/silabs/java21/jre/bin:/usr/bin "$@"
