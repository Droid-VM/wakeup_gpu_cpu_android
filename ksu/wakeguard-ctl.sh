#!/system/bin/sh
# wakeguard-ctl [enable|disable|status]
# Helper for the DroidVM app (call via su) to arm/disarm the keep-awake.
SYS=/sys/class/wakeguard/wakeguard

case "$1" in
	enable)
		if [ -e "$SYS/enable" ]; then
			echo 1 > "$SYS/enable"
			echo "wakeguard: armed"
		else
			echo "wakeguard: module not loaded" >&2
			exit 1
		fi
		;;
	disable)
		if [ -e "$SYS/enable" ]; then
			echo 0 > "$SYS/enable"
			echo "wakeguard: disarmed"
		else
			echo "wakeguard: module not loaded" >&2
			exit 1
		fi
		;;
	status)
		if [ -e "$SYS/state" ]; then
			cat "$SYS/state"
		else
			echo "wakeguard: module not loaded" >&2
			exit 1
		fi
		;;
	*)
		echo "usage: ${0##*/} [enable|disable|status]" >&2
		exit 1
		;;
esac
