#!/system/bin/sh
# printd 启动器：开机钩子和手动启动都走这里
#   - 已经在监听就直接退出（用端口判断，本机 ps 不显示命令行参数）
#   - 通过 watch.sh 看护：printd 退出（比如开机时打印机还没枚举到）5 秒后自动重试
#   - 日志超过 512KB 轮转一次
DIR=/data/local/printd
PORT=${PRINTD_PORT:-9100}
[ -x $DIR/printd ] || exit 0
[ -x $DIR/watch.sh ] || exit 0

# 服务已经在跑
if netstat -an 2>/dev/null | grep -q "0.0.0.0:$PORT .*LISTEN"; then exit 0; fi

# watch.sh 已经在跑（pidfile 里的 pid 还活着）
if [ -f $DIR/watch.pid ]; then
  W=$(cat $DIR/watch.pid 2>/dev/null)
  if [ -n "$W" ] && [ -d /proc/$W ]; then exit 0; fi
fi

if [ -f $DIR/printd.log ]; then
  SZ=$(wc -c < $DIR/printd.log)
  # 这台盒子上 mv 到同目录会报 "Cross-device link"，改用复制+清空
  if [ "$SZ" -gt 524288 ]; then
    cp -f $DIR/printd.log $DIR/printd.log.1
    : > $DIR/printd.log
  fi
fi

setsid sh $DIR/watch.sh >> $DIR/printd.log 2>&1 < /dev/null &