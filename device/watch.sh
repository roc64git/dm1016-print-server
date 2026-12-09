#!/system/bin/sh
# printd 看护进程：printd 掉了就重新拉起（开机时打印机比盒子晚枚举也能自愈）
#   注意：本机 ps 只显示进程名、不显示命令行参数，所以不能用 "printd -p" 判断存活，
#   这里改为判断 9100 端口是否在监听，并用 pidfile 做自身单实例保护。
DIR=/data/local/printd
PORT=${PRINTD_PORT:-9100}
LOG=$DIR/printd.log

echo $$ > $DIR/watch.pid

listening() {
  netstat -an 2>/dev/null | grep -q "0.0.0.0:$PORT .*LISTEN"
}

while true; do
  if ! listening; then
    "$DIR/printd" -p "$PORT" >> "$LOG" 2>&1
    echo "[$(date '+%Y-%m-%d %H:%M:%S')] printd exited rc=$?, retry in 5s" >> "$LOG"
  fi
  sleep 5
done