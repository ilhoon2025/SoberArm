#!/bin/sh
# 호환용: armstrap launch 로 대체됨
exec "$(dirname "$0")/../armstrap" launch "$@"
