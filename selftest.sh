#!/system/bin/sh
# wakeguard on-device smoke test.
# Usage: sh selftest.sh
set -e

SYS=/sys/class/wakeguard/wakeguard

if [ ! -e "$SYS/enable" ]; then
    echo "FAIL: wakeguard sysfs not found (is the module loaded?)"
    exit 1
fi

echo "--- state before ---"
cat "$SYS/state"

echo 1 > "$SYS/enable"
echo "armed. waiting 3s ..."
sleep 3
echo "--- state while armed ---"
cat "$SYS/state"

grep -q "armed=1" "$SYS/state" && echo "PASS: armed" || echo "WARN: not armed"

echo 0 > "$SYS/enable"
echo "disarmed. waiting 1s ..."
sleep 1
echo "--- state after ---"
cat "$SYS/state"

grep -q "armed=0" "$SYS/state" && echo "PASS: disarmed" || echo "WARN: still armed"

echo "--- done ---"
