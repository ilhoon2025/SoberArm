#!/bin/bash
set -e
d=/var/tmp/fp; mkdir -p $d; cd $d
[ -x apkeep ] || { curl -fsSL -o apkeep https://github.com/EFForg/apkeep/releases/latest/download/apkeep-x86_64-unknown-linux-gnu; chmod +x apkeep; }
ls *.xapk >/dev/null 2>&1 || ./apkeep -a com.roblox.client -d apk-pure -o 'acknowledge_dangers=true' . >/dev/null 2>&1
rm -rf x; mkdir x; unzip -q -o *.xapk -d x
for a in x/*.apk; do echo "$(basename $a) $(python3 $(cd "$(dirname "$0")/.." && pwd)/scripts/apk_cert.py $a || echo FAIL)"; done
