#!/usr/bin/env bash
# Fake nmcli for tests. Data and logs live in $FAKE_NM_DIR:
#   inputs: device, wifi, profiles (one uuid:type per line), ssid_<uuid>, connect_exit, connect_msg, sleep (seconds to wait before connecting)
#   logs:   argv.log (one line per call), stdin.log (what --ask received)
#
#   record the arguments ──> dispatch on them: status / wifi list / profile lookup / delete / connect, up
d="${FAKE_NM_DIR:?}"
printf '%s\n' "$*" >>"$d/argv.log"
ask=0
for a in "$@"; do [ "$a" = --ask ] && ask=1; done
args=" $* "
last="${!#}"
connect_result() {
  [ -f "$d/sleep" ] && sleep "$(cat "$d/sleep")"
  code=$(cat "$d/connect_exit" 2>/dev/null || echo 0)
  if [ -f "$d/connect_msg" ]; then cat "$d/connect_msg" >&2; fi
  exit "$code"
}
case "$args" in
  *" device status "*) cat "$d/device" ;;
  *" device wifi list "*) cat "$d/wifi" ;;
  *" device wifi connect "*)
    [ "$ask" = 1 ] && cat >>"$d/stdin.log"
    # the real nmcli creates the profile first, whether or not the connection succeeds
    echo "NEW:802-11-wireless" >>"$d/profiles"
    printf '%s\n' "$last" >"$d/ssid_NEW"
    connect_result ;;
  *" connection up uuid "*) connect_result ;;
  *" connection delete uuid "*) sed -i "/^$last:/d" "$d/profiles" ;;
  *" connection show uuid "*) cat "$d/ssid_$last" ;;
  *" connection show "*) cat "$d/profiles" ;;
  *) echo "fake nmcli: unknown: $*" >&2; exit 2 ;;
esac
