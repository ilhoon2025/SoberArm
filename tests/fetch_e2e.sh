#!/bin/bash
export HOME=/var/tmp/eh; rm -rf $HOME; mkdir -p $HOME/.local/share/armstrap/bin
cp /var/tmp/fp/apkeep $HOME/.local/share/armstrap/bin/apkeep   # 테스트 PC는 x86이라 x86 apkeep 사용
A=$(cd "$(dirname "$0")/.." && pwd)/armstrap
echo "===== 1차 fetch"; $A fetch < /dev/null; echo "exit=$?"
cat $HOME/.local/share/armstrap/roblox/version; ls -la $HOME/.local/share/armstrap/roblox/lib | awk '{print $5, $9}'
echo "===== 2차 fetch"; $A fetch < /dev/null 2>&1 | tail -1
echo "===== doctor"; $A doctor 2>&1 | tail -3
