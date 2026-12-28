#!/system/bin/sh
# Load the right prebuilt wakeguard.ko for this kernel.
#
# The zip ships, under ko/, one .ko per GKI KMI and two variants:
#   <KMI>-kgsl.ko    uses kgsl_active_count_* (Qualcomm GPU hold)
#   <KMI>-nokgsl.ko  suspend block + CPU QoS only (portable fallback)
#
# KMI is derived from `uname -r` (e.g. 6.1.75-android14-11-g... ->
# android14-6.1). Override with KMI=android14-6.1 in
# /data/local/tmp/wakeguard.prop if detection does not fit.
#
# Modes:
#   load.sh boot  (post-fs-data) retry while kgsl comes up, then fall back
#   load.sh late  (service.sh)   only if still not loaded

MODDIR=${0%/*}
case "$MODDIR" in
	/*) ;;
	*) MODDIR=/data/adb/modules/wakeguard ;;
esac
LOG="$MODDIR/wakeguard.log"
SYS=/sys/class/wakeguard/wakeguard
MODE="${1:-boot}"

log() { echo "wakeguard: $*" >> "$LOG"; }

[ -f "$MODDIR/disable" ] && exit 0

# Already loaded this boot.
[ -d /sys/module/wakeguard ] && exit 0

KMI=""
if [ -f /data/local/tmp/wakeguard.prop ]; then
	. /data/local/tmp/wakeguard.prop
fi
if [ -z "$KMI" ]; then
	KV="$(uname -r)"
	VER="$(echo "$KV" | sed -n 's/^\([0-9]*\.[0-9]*\).*/\1/p')"
	if echo "$KV" | grep -Eq -- '-android[0-9]{1,2}-'; then
		REL="$(echo "$KV" | sed 's/.*\(android[0-9]*\).*/\1/')"
		KMI="${REL}-${VER}"
	fi
fi
log "uname=$(uname -r) kmi=${KMI:-unknown} mode=${MODE}"

if [ -z "$KMI" ]; then
	log "cannot determine KMI; set KMI=android14-6.1 in /data/local/tmp/wakeguard.prop"
	exit 0
fi

# Boot-time keep-awake can be requested by creating $MODDIR/auto_enable.
ENABLE=0
[ -f "$MODDIR/auto_enable" ] && ENABLE=1

try_load() {
	ko="$1"
	tries="$2"
	[ -f "$ko" ] || return 1
	i=0
	while [ "$i" -le "$tries" ]; do
		if insmod "$ko" enable="$ENABLE" 2>>"$LOG"; then
			log "loaded $ko (enable=$ENABLE)"
			return 0
		fi
		i=$((i + 1))
		[ "$i" -le "$tries" ] && sleep 1
	done
	log "insmod failed: $ko"
	return 1
}

if [ "$MODE" = "boot" ]; then
	# kgsl may still be initialising when post-fs-data runs; retry a few
	# seconds, then fall back to the portable variant.
	try_load "$MODDIR/ko/${KMI}-kgsl.ko" 5 && exit 0
	try_load "$MODDIR/ko/${KMI}-nokgsl.ko" 2 && exit 0
else
	try_load "$MODDIR/ko/${KMI}-kgsl.ko" 1 && exit 0
	try_load "$MODDIR/ko/${KMI}-nokgsl.ko" 1 && exit 0
fi

log "FAILED to load wakeguard for $KMI"
exit 0
