#!/system/bin/sh
# KernelSU Manager action button: toggle keep-awake on/off.
MODDIR=${0%/*}
case "$MODDIR" in
	/*) ;;
	*) MODDIR=/data/adb/modules/wakeguard ;;
esac
SYS=/sys/class/wakeguard/wakeguard

if [ ! -e "$SYS/enable" ]; then
	echo "wakeguard: module not loaded (see $MODDIR/wakeguard.log)"
	exit 1
fi

cur="$(cat "$SYS/enable" 2>/dev/null)"
if [ "$cur" = "1" ]; then
	echo 0 > "$SYS/enable"
	echo "wakeguard: disabled"
else
	echo 1 > "$SYS/enable"
	echo "wakeguard: enabled"
fi
cat "$SYS/state" 2>/dev/null
