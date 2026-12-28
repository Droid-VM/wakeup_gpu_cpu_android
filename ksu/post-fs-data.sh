#!/system/bin/sh
# post-fs-data: load wakeguard.ko disarmed (unless auto_enable exists), so the
# DroidVM app can arm it while a VM runs.
MODDIR=${0%/*}
case "$MODDIR" in
	/*) ;;
	*) MODDIR=/data/adb/modules/wakeguard ;;
esac
[ -f "$MODDIR/disable" ] && exit 0
: > "$MODDIR/wakeguard.log"
exec sh "$MODDIR/load.sh" boot
