#!/bin/bash
cd /var/tmp
timeout 200 qemu-aarch64 -strace -L /usr/aarch64-linux-gnu /var/tmp/soberarm /var/tmp/eh/.local/share/armstrap/roblox/lib > /var/tmp/st.log 2>&1
grep -n 'libroblox.so @' st.log | head -2
L=$(grep -n 'libroblox.so @' st.log | head -1 | cut -d: -f1)
tail -n +$L st.log | grep -vE 'rt_sigprocmask' | grep -E ' = -1|mmap|munmap|madvise|prctl|open|getrandom|tgkill' | head -40
