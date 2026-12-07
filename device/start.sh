#!/system/bin/sh
# printd 启动器：开机钩子和手动启动都走这里
#   - 已有 printd 在跑就跳过
#   - 通过 watch.sh 看护：printd 退出（比如开机时打印机还没枚举到）5 秒后自动重试
#   - 日志超过 512KB 轮转一次
DIR=/data/local/printd
PORT=${PRINTD_PORT:-9100}
[ -x $DIR/printd ] || exit 0
[ -x $DIR/watch.sh ] || exit 0
if ps | grep -v grep | grep -q "$DIR/printd -p"; then exit 0; fi
if ps | grep -v grep | grep -q "$DIR/watch.sh"; then exit 0; fi
if [ -f $DIR/printd.log ]; then
  SZ=$(wc -c < $DIR/printd.log)
  [ "$SZ" -gt 524288 ] && mv -f $DIR/printd.log $DIR/printd.log.1
fi
setsid sh $DIR/watch.sh >> $DIR/printd.log 2>&1 < /dev/null &
