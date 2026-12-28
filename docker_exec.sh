#!/bin/bash
# In-DDK-container build for one GKI KMI. Mirrors the rest of DroidVM's host
# modules: the ddk-min images carry the GKI kernel tree (/opt/ddk/kdir/<KMI>)
# and the matching clang.
#
# Usage (inside the image):  bash /src/docker_exec.sh <kgsl|nokgsl>
# Output:                    /out_wakeguard/<KMI>-<variant>.ko
#
# kgsl_* symbols are exported by the vendor kernel, not present in GKI's
# Module.symvers, so modpost cannot resolve them here. The module loader
# resolves them at insmod time on the device (post-fs-data.sh retries, then
# falls back to the nokgsl variant if they are not there). Any OTHER
# unresolved symbol is a bug and fails the build.
set -euo pipefail

VARIANT="${1:-kgsl}"
SRC="${2:-wakeguard.c}"
case "$VARIANT" in
	kgsl|nokgsl) ;;
	*) echo "usage: $0 <kgsl|nokgsl> [src.c]" >&2; exit 2 ;;
esac

CLANG_DIR=$(ls -d /opt/ddk/clang/clang-*)
KMI=$(ls /opt/ddk/kdir/)
KDIR="/opt/ddk/kdir/${KMI}"
export PATH="${CLANG_DIR}/bin:${PATH}"

BUILD_DIR="/tmp/wakeguard-build"
BUILD_LOG="/tmp/wakeguard-build.log"
rm -rf "$BUILD_DIR"
mkdir -p "$BUILD_DIR"
cp "/src/${SRC}" "$BUILD_DIR/wakeguard.c"

CCFLAGS="-Wno-missing-prototypes -Wno-unused-function"
if [ "$VARIANT" = "kgsl" ]; then
	CCFLAGS="${CCFLAGS} -DWAKEGUARD_KGSL"
fi
cat > "$BUILD_DIR/Makefile" <<EOF
obj-m += wakeguard.o
ccflags-y += ${CCFLAGS}
EOF

# modpost cannot see the vendor kgsl exports; turn its undefined-symbol errors
# into warnings so the .ko is produced, then check below that only kgsl_*
# symbols were unresolved.
export KBUILD_MODPOST_WARN=1
make -C "${KDIR}" -j"$(nproc)" M="${BUILD_DIR}" ARCH=arm64 LLVM=1 LLVM_IAS=1 modules 2>&1 | tee "$BUILD_LOG"

undef=$(grep 'undefined!' "$BUILD_LOG" | sed -n 's/.*"\([^"]*\)".*/\1/p' | sort -u || true)
bad=""
for sym in $undef; do
	case "$sym" in
		kgsl_*) [ "$VARIANT" = "kgsl" ] || bad="$bad $sym" ;;
		*) bad="$bad $sym" ;;
	esac
done
if [ -n "$bad" ]; then
	echo "FAIL: unexpected unresolved symbols:$bad" >&2
	exit 1
fi

# Keep the .ko small: drop debug info, keep the symbols.
llvm-strip -d "$BUILD_DIR/wakeguard.ko"

mkdir -p /out_wakeguard
cp "$BUILD_DIR/wakeguard.ko" "/out_wakeguard/${KMI}-${VARIANT}.ko"
echo "OK: wakeguard ${VARIANT} @ ${KMI} (undefined: ${undef:-none})"
