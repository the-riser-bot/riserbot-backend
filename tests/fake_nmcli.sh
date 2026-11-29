#!/usr/bin/env bash
# 測試用的假 nmcli。資料與紀錄都放在 $FAKE_NM_DIR：
#   輸入：device、wifi、profiles（每行 uuid:類型）、ssid_<uuid>、connect_exit、connect_msg、sleep（連線前等幾秒）
#   紀錄：argv.log（每次呼叫一行）、stdin.log（--ask 收到的內容）
#
#   記下引數 ──> 依引數分派：status / wifi list / profile 查詢 / delete / connect・up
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
    # 真的 nmcli 不論成敗都會先建立設定檔
    echo "NEW:802-11-wireless" >>"$d/profiles"
    printf '%s\n' "$last" >"$d/ssid_NEW"
    connect_result ;;
  *" connection up uuid "*) connect_result ;;
  *" connection delete uuid "*) sed -i "/^$last:/d" "$d/profiles" ;;
  *" connection show uuid "*) cat "$d/ssid_$last" ;;
  *" connection show "*) cat "$d/profiles" ;;
  *) echo "fake nmcli: unknown: $*" >&2; exit 2 ;;
esac
