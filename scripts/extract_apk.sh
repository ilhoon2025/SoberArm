#!/bin/sh
# 사용: ./scripts/extract_apk.sh roblox.apk(또는 .apks/.xapk) [출력폴더]
# 본인이 소유한 기기/계정에서 받은 공식 APK를 넣으세요.
set -e
IN="$1"; OUT="${2:-roblox}"
[ -f "$IN" ] || { echo "APK 경로 필요"; exit 1; }
rm -rf "$OUT"; mkdir -p "$OUT/tmp"
unzip -q -o "$IN" -d "$OUT/tmp"
# split APK(.apks/.xapk)이면 안쪽 apk들도 풀기
for a in "$OUT"/tmp/*.apk; do [ -f "$a" ] && unzip -q -o "$a" -d "$OUT/tmp"; done
mkdir -p "$OUT/lib"
cp "$OUT"/tmp/lib/arm64-v8a/*.so "$OUT/lib/"
cp -r "$OUT/tmp/assets" "$OUT/assets" 2>/dev/null || true
rm -rf "$OUT/tmp"
echo "완료: $OUT/lib"; ls -la "$OUT/lib"
