#!/bin/bash
set -e
export HOME=/tmp/ah; rm -rf $HOME; mkdir -p $HOME/mk/lib/arm64-v8a $HOME/mk/assets
A="$(dirname "$0")/../armstrap"
echo x > $HOME/mk/lib/arm64-v8a/libroblox.so; echo y > $HOME/mk/lib/arm64-v8a/libc++_shared.so; echo z > $HOME/mk/assets/a.txt
(cd $HOME/mk && zip -qr ../r1.apk .); echo w >> $HOME/mk/lib/arm64-v8a/libroblox.so; (cd $HOME/mk && zip -qr ../r2.apk .)
$A fflags preset fps; $A fflags set FIntDebugForceMSAASamples 4; $A fflags set SomeStr hello; $A fflags unset SomeStr; $A fflags list
echo "--- ClientAppSettings:"; cat $HOME/.local/share/armstrap/appdata/files/exe/ClientSettings/ClientAppSettings.json
$A install 2>&1 | tail -1 || true
$A launch 2>&1 | tail -1 || true
