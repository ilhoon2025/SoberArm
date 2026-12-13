#!/bin/bash
export HOME=/var/tmp/vh; rm -rf $HOME; mkdir -p $HOME
A=$(cd "$(dirname "$0")/.." && pwd)/armstrap; X=$(ls /var/tmp/fp/*.xapk)
C=$HOME/.config/armstrap/roblox_cert.sha256
echo "== 1) 고정 없음 + 비대화형 수동 설치 → 거부"; $A apk "$X" < /dev/null 2>&1 | tail -2
echo "== 2) 올바른 고정 → 서명 통과, arm64 없어서 거부"; mkdir -p $(dirname $C); echo 2BEBD189E8D3106401347056C93D045B61E20E22D0C3CBED85474AEB00A3D12A > $C; $A apk "$X" < /dev/null 2>&1 | tail -2
echo "== 3) 다른 고정 → 변조 거부"; echo AAAA > $C; $A apk "$X" < /dev/null 2>&1 | tail -4
echo "== 4) 위조 서명 APK"; mkdir -p $HOME/f/lib/arm64-v8a; echo x > $HOME/f/lib/arm64-v8a/libroblox.so; (cd $HOME/f && zip -qr ../fake.apk .); echo 2BEBD189E8D3106401347056C93D045B61E20E22D0C3CBED85474AEB00A3D12A > $C; $A apk $HOME/fake.apk < /dev/null 2>&1 | tail -2
echo "== 5) Play 미연결 fetch (비대화형)"; $A fetch < /dev/null 2>&1 | tail -2; echo "exit=$?"
echo "== 6) doctor"; $A doctor 2>&1 | tail -3
