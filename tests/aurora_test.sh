#!/bin/bash
set -e
cd /var/tmp/fp; rm -rf gp; mkdir gp
J=$(curl -fsS -m 20 https://auroraoss.com/api/auth/)
EM=$(echo "$J" | jq -r .email); AT=$(echo "$J" | jq -r .auth)
echo "dispenser email: $EM"
./apkeep -a com.roblox.client -d google-play -e "$EM" --auth-token "$AT" --accept-tos -o device=px_9a,split_apk=true gp 2>&1 | tail -3
find gp -type f -exec ls -la {} \;
for a in $(find gp -name '*.apk'); do echo "$(basename $a) cert=$(python3 $(cd "$(dirname "$0")/.." && pwd)/scripts/apk_cert.py $a | cut -c1-16) arm64=$(unzip -Z1 $a | grep -c '^lib/arm64-v8a/')"; done
