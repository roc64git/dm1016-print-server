#!/system/bin/sh
# printd 看护进程：printd 退出就重试（开机时打印机比盒子晚枚举也能自愈）
#   同一时间只会有一个 printd 在跑；本脚本自己也有单实例保护
DIR=/data/local/printd
PORT=${PRINTD_PORT:-9100}

while true; do
  if ! ps | grep -v grep | grep -q "$DIR/printd -p"; then
    "$DIR/printd" -p "$PORT" >> $DIR/printd.log 2>&1
    echo "[$(date '+%Y-%m-%d %H:%M:%S')] printd exited rc=$?, retry in 5s" >> $DIR/printd.log
  fi
  sleep 5
done
