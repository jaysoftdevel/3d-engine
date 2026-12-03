#!/usr/bin/env bash
set -euo pipefail
jsd_root=$(cd -- "$(dirname -- "$0")" && pwd -P)
if [[ "${1:-}" == --help && $# == 1 ]]; then
    printf 'Usage: ./test.sh  (run tests from an existing engine build)\n'
    exit 0
fi
[[ $# == 0 ]] || { printf 'Unexpected test arguments.\n' >&2; exit 2; }
jsd_mode=${JSD_BUILD_TYPE:-Release}
case ${jsd_mode,,} in
    release) jsd_mode=Release; jsd_config=release ;;
    debug) jsd_mode=Debug; jsd_config=debug ;;
    *) printf 'Choose Release or Debug.\n' >&2; exit 2 ;;
esac
jsd_output=${JSD_BUILD_DIR:-"$jsd_root/build/$jsd_config"}
if [[ ! -r $jsd_output/CTestTestfile.cmake ]]; then
    printf 'Missing test configuration at %s. Run ./build.sh -DJSD_BUILD_TESTS=ON.\n' "$jsd_output" >&2
    exit 1
fi
jsd_cmake=$(command -v "${CMAKE:-cmake}" || true)
jsd_ctest=${jsd_cmake%/*}/ctest
if [[ -z $jsd_cmake || ! -x $jsd_ctest ]]; then
    printf 'Missing CTest beside the configured CMake executable.\n' >&2
    exit 1
fi
exec "$jsd_ctest" --test-dir "$jsd_output" -C "$jsd_mode" --output-on-failure --no-tests=error
