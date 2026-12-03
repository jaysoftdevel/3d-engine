#!/usr/bin/env bash
# Sourced by the engine build scripts.
jsd_require_tools() {
    local -a jsd_missing=()
    local jsd_tool jsd_header
    for jsd_tool in "${CMAKE:-cmake}" "${CC:-cc}" "${CXX:-c++}"; do
        command -v "$jsd_tool" >/dev/null 2>&1 || jsd_missing+=("$jsd_tool")
    done
    if ! command -v make >/dev/null 2>&1 && ! command -v ninja >/dev/null 2>&1; then
        jsd_missing+=("Make or Ninja")
    fi
    if [[ "${JSD_HEADLESS_ONLY:-OFF}" != ON ]]; then
        if command -v pkg-config >/dev/null 2>&1; then
            for jsd_header in gl egl x11 wayland-client xkbcommon alsa libpulse; do
                pkg-config --exists "$jsd_header" || jsd_missing+=("$jsd_header development files")
            done
        else
            jsd_missing+=("pkg-config")
        fi
        command -v wayland-scanner >/dev/null 2>&1 || jsd_missing+=("wayland-scanner")
    fi
    if (( ${#jsd_missing[@]} )); then
        printf 'Missing build requirement: %s\n' "${jsd_missing[@]}" >&2
        printf 'Install the prerequisites with %s/install_deps.sh.\n' "$jsd_engine_root" >&2
        return 1
    fi
}
jsd_select_mode() {
    case "${1:-${JSD_BUILD_TYPE:-Release}}" in
        release|Release) jsd_mode=release; jsd_type=Release ;;
        debug|Debug) jsd_mode=debug; jsd_type=Debug ;;
        *) printf 'Build mode must be release or debug.\n' >&2; return 2 ;;
    esac
}
