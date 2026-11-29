#!/bin/sh
# The mounter's unit tests: each test_<name>.c is a program that tests
# <name>.c, built with check.c and every source of geometry/ and scsi/, the
# components that run without exec.
#
#   run.sh          build for the host (gcc, sanitizers) and run
#   run.sh --m68k   build for the 68k in the toolchain container and run under vamos
#
# The NDK 3.2 headers come from $NDK_INCLUDE, else from the toolchain image
# (copied once to .build/ndk-include); the 68k build takes the image's own.
set -e
here=$(cd "$(dirname "$0")" && pwd)
mounter=$(dirname "$here")
out="$here/.build"
image=ghcr.io/rondoval/amiga-build-container:gcc-v16.2
warnings="-Wall -Wextra -Wconversion -Wsign-conversion -Wshadow -Wmissing-prototypes -Wstrict-prototypes -Werror"
mkdir -p "$out"

ndk_include() {
    if [ -n "$NDK_INCLUDE" ]; then
        echo "$NDK_INCLUDE"
        return
    fi
    if [ ! -d "$out/ndk-include" ]; then
        rm -rf "$out/ndk-include.partial"
        container=$(docker create "$image")
        docker cp -q "$container:/opt/amiga/m68k-amigaos/ndk-include/." "$out/ndk-include.partial" >&2
        docker rm -f "$container" > /dev/null
        mv "$out/ndk-include.partial" "$out/ndk-include"
    fi
    echo "$out/ndk-include"
}

# The sources every test program is built with, and their include options.
sources=$(ls "$mounter"/geometry/*.c "$mounter"/scsi/*.c)

status=0
case "$1" in
    "")
        ndk=$(ndk_include)
        for test in "$here"/test_*.c; do
            program="$out/$(basename "$test" .c)"
            gcc -std=gnu23 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined $warnings \
                -isystem "$ndk" -I"$mounter/geometry" -I"$mounter/scsi" -I"$here" -o "$program" "$test" "$here/check.c" $sources
            "$program" || status=1
        done
        ;;
    --m68k)
        for test in "$here"/test_*.c; do
            name=$(basename "$test" .c)
            inside() { echo "/work/${1#"$mounter"/}"; }
            docker run --rm -v "$mounter:/work" -w /work -u "$(id -u):$(id -g)" -e HOME=/tmp "$image" \
                m68k-amigaos-gcc -std=gnu23 -O2 -m68020 -mcrt=nix20 $warnings -DORACLE_SAMPLES=4 -DPOPULATION=50 \
                -I"$(inside "$mounter/geometry")" -I"$(inside "$mounter/scsi")" -I"$(inside "$here")" -o "$(inside "$out/$name.68k")" \
                "$(inside "$test")" "$(inside "$here/check.c")" $(for source in $sources; do inside "$source"; done)
            (cd "$here" && vamos -q -C 68020 -s 64 ".build/$name.68k") || status=1
        done
        ;;
    *)
        echo "usage: run.sh [--m68k]" >&2
        exit 20
        ;;
esac
exit $status
