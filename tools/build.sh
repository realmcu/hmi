#!/usr/bin/env bash
#
# Build the RTL8762D wristband image.
#
#   ./tools/build.sh              configure and build
#   ./tools/build.sh rebuild      remove build/ first, then build
#   ./tools/build.sh clean        remove build/ only
#   ./tools/build.sh -j 8         build with 8 parallel jobs
#   ./tools/build.sh -v           verbose build (full command lines)
#
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="${ROOT_DIR}/build"
JOBS=""
VERBOSE=0
ACTION="build"

usage() {
    sed -n '3,10p' "${BASH_SOURCE[0]}" | sed 's/^# \{0,1\}//'
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        build|clean|rebuild) ACTION="$1" ;;
        -j)
            [[ $# -ge 2 ]] || { echo "-j needs a job count" >&2; exit 2; }
            JOBS="$2"
            shift
            ;;
        -j*)     JOBS="${1#-j}" ;;
        -v|--verbose) VERBOSE=1 ;;
        -h|--help)    usage; exit 0 ;;
        *)
            echo "unknown argument: $1" >&2
            usage >&2
            exit 2
            ;;
    esac
    shift
done

if [[ -n "${JOBS}" && ! "${JOBS}" =~ ^[0-9]+$ ]]; then
    echo "-j expects a number, got '${JOBS}'" >&2
    exit 2
fi

if [[ "${ACTION}" == "clean" || "${ACTION}" == "rebuild" ]]; then
    cmake -E remove_directory "${BUILD_DIR}"
    echo "removed ${BUILD_DIR}"
    [[ "${ACTION}" == "clean" ]] && exit 0
fi

# Locate the Arm GNU toolchain: ARM_TOOLCHAIN_DIR first, then the copy used on
# this machine, then PATH.
TOOLCHAIN_ARGS=()
if [[ -n "${ARM_TOOLCHAIN_DIR:-}" ]]; then
    TOOLCHAIN_ARGS+=("-DARM_TOOLCHAIN_DIR=${ARM_TOOLCHAIN_DIR}")
elif [[ -x "${HOME}/.local/arm-gnu/bin/arm-none-eabi-gcc" ]]; then
    TOOLCHAIN_ARGS+=("-DARM_TOOLCHAIN_DIR=${HOME}/.local/arm-gnu/bin")
elif ! command -v arm-none-eabi-gcc >/dev/null 2>&1; then
    echo "arm-none-eabi-gcc not found: set ARM_TOOLCHAIN_DIR or add it to PATH" >&2
    exit 1
fi

cmake -S "${ROOT_DIR}" -B "${BUILD_DIR}" -G Ninja \
      -DCMAKE_TOOLCHAIN_FILE="${ROOT_DIR}/cmake/arm-none-eabi.cmake" \
      ${TOOLCHAIN_ARGS[@]+"${TOOLCHAIN_ARGS[@]}"}

BUILD_ARGS=(--build "${BUILD_DIR}")
[[ -n "${JOBS}" ]] && BUILD_ARGS+=(--parallel "${JOBS}")
[[ "${VERBOSE}" -eq 1 ]] && BUILD_ARGS+=(--verbose)
cmake "${BUILD_ARGS[@]}"

IMAGE="$(ls -t "${BUILD_DIR}"/bin/wristband_MP_*.bin 2>/dev/null | head -n 1 || true)"
if [[ -z "${IMAGE}" ]]; then
    echo "no wristband_MP_*.bin produced in ${BUILD_DIR}/bin" >&2
    exit 1
fi

echo
echo "image: ${IMAGE}"
