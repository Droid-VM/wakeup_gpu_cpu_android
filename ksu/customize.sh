# shellcheck shell=sh
# Runs at install time. The module ships all KMI .ko files under ko/ and lets
# post-fs-data pick the matching one, so nothing to extract or select here.
MODPATH="${MODPATH:-/data/adb/modules_update/wakeguard}"

if command -v ui_print >/dev/null 2>&1; then
	ui_print "- wakeguard kernel module for $(uname -r)"
fi

chmod 0755 "$MODPATH"/*.sh 2>/dev/null || true

# Drop any stale root-level .ko from an older package so the KMI-selected file
# under ko/ is always the one loaded.
rm -f "$MODPATH/wakeguard.ko"

# Preserve a user's auto_enable choice across upgrades.
if [ -f "/data/adb/modules/wakeguard/auto_enable" ] && [ ! -f "$MODPATH/auto_enable" ]; then
	cp -p "/data/adb/modules/wakeguard/auto_enable" "$MODPATH/auto_enable" 2>/dev/null || true
fi

exit 0
