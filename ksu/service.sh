#!/system/bin/sh
# service: if post-fs-data could not load the module (e.g. kgsl came up later),
# try once more, then record the final state in wakeguard.log.
MODDIR=${0%/*}
case "$MODDIR" in
	/*) ;;
	*) MODDIR=/data/adb/modules/wakeguard ;;
esac
[ -f "$MODDIR/disable" ] && exit 0

if [ ! -d /sys/module/wakeguard ]; then
	sh "$MODDIR/load.sh" late
fi

SYS=/sys/class/wakeguard/wakeguard
if [ -e "$SYS/state" ]; then
	echo "wakeguard: ready: $(cat "$SYS/state")" >> "$MODDIR/wakeguard.log"
else
	echo "wakeguard: not loaded" >> "$MODDIR/wakeguard.log"
fi
exit 0
