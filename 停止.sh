#!/system/bin/sh
# 仅向本工具发送SIGTERM；不操作游戏进程，不使用kill -9。
R=/data/local/tmp/AutoUEDump-yh-20261204/phone_all
LOCK="$R/运行锁"
if [ "$(id -u)" != 0 ]; then echo "请使用Root执行。"; exit 1; fi
if [ ! -f "$LOCK/pid" ]; then echo "没有记录到运行中的全图工具。"; exit 0; fi
P=$(cat "$LOCK/pid")
case "$P" in ''|*[!0-9]*) echo "PID记录无效，未发送信号。"; exit 2;; esac
if [ ! -r "/proc/$P/cmdline" ]; then
    rm -f "$LOCK/pid"; rmdir "$LOCK" 2>/dev/null
    echo "原工具已退出，已移除旧锁。"; exit 0
fi
CMD=$(tr '\000' ' ' < "/proc/$P/cmdline")
case "$CMD" in "$R/yh_phone_all "*) ;; *) echo "PID已经复用，拒绝停止其他进程。"; exit 3;; esac
kill -TERM "$P" || exit 4
echo "已请求停止；等待当前原生调用及位置收尾，不再新增目标。"
N=0
while kill -0 "$P" 2>/dev/null && [ "$N" -lt 20 ]; do sleep 1; N=$((N+1)); done
if kill -0 "$P" 2>/dev/null; then
    echo "工具仍未退出，保留运行锁。不要重复启动或强杀游戏，请反馈日志。"; exit 5
fi
rm -f "$LOCK/pid"; rmdir "$LOCK" 2>/dev/null
echo "工具已退出。具体位置恢复和脱离状态以本次events.jsonl为准。"