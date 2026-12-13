#!/bin/bash
cd $(cd "$(dirname "$0")/.." && pwd)
aarch64-linux-gnu-gcc -O2 -g -o /var/tmp/soberarm src/*.c -ldl -lpthread -rdynamic || exit 1
cd /var/tmp && rm -f natives.txt
timeout 120 qemu-aarch64 -L /usr/aarch64-linux-gnu /var/tmp/soberarm /var/tmp/eh/.local/share/armstrap/roblox/lib > /var/tmp/run.log 2>&1
echo "exit=$?"
wc -l /var/tmp/run.log; grep -c '미해결 심볼' /var/tmp/run.log
grep -v '미해결 심볼' /var/tmp/run.log | head -40
