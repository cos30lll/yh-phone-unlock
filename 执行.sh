#!/system/bin/sh
# 用户手动入口：只在执行本脚本时运行；不自动启动游戏。
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
if [ "$(id -u)" != 0 ]; then
    echo "请在Root终端执行：su -c \"sh '$HERE/执行.sh'\""
    exit 1
fi
P=$(pidof com.hottagames.yh.laohu)
case "$P" in ''|*' '*) echo "请先进入游戏大世界，且只保留一个目标进程。"; exit 2;; esac
RUNTIME=/data/local/tmp/AutoUEDump-yh-20261204/phone_all
LOCK="$RUNTIME/运行锁"
mkdir -p "$RUNTIME" "$HERE/日志"
if ! mkdir "$LOCK" 2>/dev/null; then
    echo "已有运行锁。若上次异常结束，请先执行 停止.sh，不要重复启动。"
    exit 3
fi
WORKER=
cleanup() {
    rm -f "$LOCK/pid"
    rmdir "$LOCK" 2>/dev/null
}
stop_worker() {
    if [ -n "$WORKER" ]; then kill -TERM "$WORKER" 2>/dev/null; fi
}
trap cleanup EXIT
trap stop_worker INT TERM HUP
cp "$HERE/bin/yh_phone_all" "$RUNTIME/yh_phone_all" || exit 4
chmod 755 "$RUNTIME/yh_phone_all" || exit 4
STAMP=$(date +%Y%m%d-%H%M%S)-$$
OUT="$HERE/日志/$STAMP"
echo "请保持角色站在地面不动，不切人、不进副本、不切到登录界面。"
echo "默认处理当前配置表内、同场景的所有未解锁电话亭。"
echo "日志：$OUT"
"$RUNTIME/yh_phone_all" --pid "$P" --output "$OUT" "$@" &
WORKER=$!
echo "$WORKER" > "$LOCK/pid"
wait "$WORKER"
RC=$?
# wait被Ctrl+C打断时继续等待受控收尾，不能立即清锁并允许第二实例进入。
if kill -0 "$WORKER" 2>/dev/null; then wait "$WORKER"; RC=$?; fi
echo "退出码：$RC；查看 $OUT/results.csv 和 events.jsonl"
exit "$RC"