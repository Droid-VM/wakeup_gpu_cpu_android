#!/usr/bin/env bash
# Build wakeguard.ko for the supported DroidVM GKI KMIs via the same ddk-min
# images DroidVM's other host modules use.
#
#   ./build.sh                      # all supported KMIs, both variants
#   ./build.sh android14-6.1        # one KMI
#
# Output: dist/<KMI>-kgsl.ko and dist/<KMI>-nokgsl.ko
#   kgsl   - includes the Adreno GPU hold (kgsl_active_count_*); for Qualcomm
#   nokgsl - suspend block + CPU QoS only; works on any SoC / kernel
set -euo pipefail
cd "$(dirname "$0")"
OUT="$PWD/dist"
mkdir -p "$OUT"

if [ "$#" -gt 0 ]; then
	KMIS=("$@")
else
	KMIS=(
		android12-5.10
		android13-5.10
		android13-5.15
		android14-5.15
		android14-6.1
		android15-6.6
		android16-6.12
	)
fi

for tag in "${KMIS[@]}"; do
	for variant in kgsl nokgsl; do
		echo ">>> wakeguard ${variant} @ ${tag}"
		docker run --rm \
			-v "${PWD}:/src:ro" \
			-v "${OUT}:/out_wakeguard" \
			"ghcr.io/ylarod/ddk-min:${tag}" \
			bash /src/docker_exec.sh "${variant}"
	done
done

ls -lh "${OUT}"
