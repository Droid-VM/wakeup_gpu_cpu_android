#!/system/bin/sh
# Uninstall: disarm and unload the module.
MODDIR=${0%/*}
case "$MODDIR" in
	/*) ;;
	*) MODDIR=/data/adb/modules/wakeguard ;;
esac
SYS=/sys/class/wakeguard/wakeguard
[ -e "$SYS/enable" ] && echo 0 > "$SYS/enable" 2>/dev/null
rmmod wakeguard 2>/dev/null
exit 0
