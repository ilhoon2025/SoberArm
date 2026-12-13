#!/bin/sh
# Armstrap 시스템 튜닝 (root 전용, /usr/local/lib/armstrap/tune.sh 로 설치됨)
# 사용: tune.sh on | off
set -u
[ "$(id -u)" = 0 ] || { echo "root 필요"; exit 1; }
STATE=/run/armstrap-tune
MODE="${1:-on}"

set_gov() { # $1=on|off
  for g in /sys/devices/system/cpu/cpufreq/policy*/scaling_governor; do
    [ -w "$g" ] || continue
    if [ "$1" = on ]; then
      [ -f "$STATE/$(basename "$(dirname "$g")")" ] || cat "$g" > "$STATE/$(basename "$(dirname "$g")")"
      echo performance > "$g"
    else
      f="$STATE/$(basename "$(dirname "$g")")"
      [ -f "$f" ] && cat "$f" > "$g"
    fi
  done
  for d in /sys/class/devfreq/*; do
    [ -w "$d/governor" ] || continue
    case "$(basename "$d")" in *gpu*|*kgsl*|*bw*|*ddr*|*llcc*) ;; *) continue ;; esac
    key="devfreq_$(basename "$d")"
    if [ "$1" = on ]; then
      [ -f "$STATE/$key" ] || cat "$d/governor" > "$STATE/$key"
      echo performance > "$d/governor" 2>/dev/null || true
    else
      [ -f "$STATE/$key" ] && cat "$STATE/$key" > "$d/governor" 2>/dev/null || true
    fi
  done
}

case "$MODE" in
on)
  mkdir -p "$STATE"
  set_gov on
  THP=/sys/kernel/mm/transparent_hugepage
  [ -f "$STATE/thp" ] || cat $THP/enabled 2>/dev/null | sed 's/.*\[\(.*\)\].*/\1/' > "$STATE/thp"
  [ -w $THP/enabled ] && echo madvise > $THP/enabled
  [ -w $THP/defrag ] && echo defer+madvise > $THP/defrag
  [ -f "$STATE/swappiness" ] || cat /proc/sys/vm/swappiness > "$STATE/swappiness"
  echo 10 > /proc/sys/vm/swappiness
  ;;
off)
  [ -d "$STATE" ] || exit 0
  set_gov off
  [ -f "$STATE/thp" ] && cat "$STATE/thp" > /sys/kernel/mm/transparent_hugepage/enabled 2>/dev/null
  [ -f "$STATE/swappiness" ] && cat "$STATE/swappiness" > /proc/sys/vm/swappiness
  rm -rf "$STATE"
  ;;
renice)
  # tune.sh renice <pid> : 해당 프로세스의 모든 스레드 우선순위 상향
  PID="${2:?pid}"
  case "$PID" in *[!0-9]*) exit 1 ;; esac
  # soberarm 프로세스이고 호출한 사용자 소유일 때만 허용
  [ "$(cat /proc/"$PID"/comm 2>/dev/null)" = soberarm ] || exit 1
  [ -n "${SUDO_UID:-}" ] && [ "$(stat -c %u /proc/"$PID")" = "$SUDO_UID" ] || exit 1
  for t in /proc/"$PID"/task/*; do renice -n -10 -p "$(basename "$t")" >/dev/null 2>&1; done
  ;;
*) echo "사용: tune.sh on|off|renice <pid>"; exit 1 ;;
esac
