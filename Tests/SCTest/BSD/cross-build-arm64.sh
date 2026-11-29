#!/usr/bin/env bash
set -euo pipefail

mode=${1:-all}
case "$mode" in
    all|tests|libraries) ;;
    *) echo "Expected all, tests, or libraries" >&2; exit 2 ;;
esac

sysroot="$RUNNER_TEMP/bsd-sysroot"
if [ ! -d "$sysroot/usr/include" ] || [ ! -d "$sysroot/usr/lib" ]; then
    echo "Provision the $BSD_TARGET ARM64 sysroot before cross-compiling" >&2
    exit 1
fi

if [ "$mode" != tests ]; then
    python3 Support/SingleFileLibs/python/amalgamate_single_file_libs.py
fi

uname -m
clang --version
for config in Debug Release; do
    if [ "$mode" != libraries ]; then
        time ./SC.sh build compile SCTest "$config" --target "$BSD_TARGET-arm64" --sysroot "$sysroot"
        executable="_Build/_Outputs/$BSD_TARGET-arm64-Native-clang-$config/SCTest"
        readelf -h "$executable"
        if [ "$BSD_TARGET" = openbsd ]; then
            readelf -d "$executable" | grep 'Shared library: \[libc\.so\.'
        fi
    fi
    if [ "$mode" != tests ]; then
        time ./SC.sh build compile "SCSingleFileLibs:" "$config" --target "$BSD_TARGET-arm64" --sysroot "$sysroot"
    fi
done

if [ "$mode" = libraries ]; then
    exit 0
fi
mkdir guest
git archive HEAD | tar -xf - -C guest
for config in Debug Release; do
    executable="_Build/_Outputs/$BSD_TARGET-arm64-Native-clang-$config/SCTest"
    install -D -m 755 "$executable" "guest/$executable"
done
tar --format=pax -czf "$RUNNER_TEMP/bsd-tests.tar.gz" -C guest .
