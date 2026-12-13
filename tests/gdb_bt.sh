#!/bin/bash
command -v gdb-multiarch >/dev/null || apt-get install -y -qq gdb-multiarch >/dev/null 2>&1
cd /var/tmp
qemu-aarch64 -L /usr/aarch64-linux-gnu -g 12345 /var/tmp/soberarm /var/tmp/eh/.local/share/armstrap/roblox/lib > /var/tmp/run2.log 2>&1 &
sleep 1
timeout 300 gdb-multiarch -q -batch \
  -ex 'set sysroot /usr/aarch64-linux-gnu' -ex 'set pagination off' \
  -ex 'target remote :12345' -ex 'continue' \
  -ex 'bt 25' -ex 'info registers pc lr' /var/tmp/soberarm 2>&1 | grep -v '^warning' | tail -40
