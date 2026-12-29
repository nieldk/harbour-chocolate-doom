#!/bin/sh
# build-rpm.sh [repo]
# Builds the aarch64 RPM from the repo's working tree in the sfos-native
# container, checks it and leaves it in <repo>/RPMS/. Every run starts from a
# clean tree: %prep patches the sources in place, so a second build in the same
# directory would fail on the already patched files.
set -eu
REPO=${1:-$HOME/dev/doom-sailfish}
D=$HOME/.orbstack/bin/docker
BOX=sfos-native
NAME=harbour-chocolate-doom
SPEC=$REPO/rpm/$NAME.spec
REL=$(sed -n 's/^Release: *//p' "$SPEC")
RPM=$NAME-3.1.1-$REL.aarch64.rpm
B=${BUILD_DIR:-/home/sdk/build-r$REL}
LOG=${TMPDIR:-/tmp}/doom-build-r$REL.log

pin() {
    [ "$(git -C "$REPO/$1" rev-parse HEAD)" = "$2" ] || { echo "$1 is not at $2" >&2; exit 1; }
}
pin chocolate-doom 410d96855b5df5410ff591a90efeafa889119224
pin SDL_mixer      b208916aed9250fe434360e6c6a95f0697bb7b01

"$D" start $BOX >/dev/null
"$D" exec $BOX sh -c 'test "$(pkg-config --modversion sdl2)" = 2.30.10 && strings -a /usr/lib64/libSDL2-2.0.so.0 | grep -qi pulseaudio' ||
    { echo "SDL2-devel 2.30.10 with PulseAudio is missing in $BOX" >&2; exit 1; }

# Committed upstream sources, packaging files from the working tree.
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
for m in chocolate-doom SDL_mixer; do
    mkdir "$T/$m"
    git -C "$REPO/$m" archive HEAD | tar -xf - -C "$T/$m"
done
cp -R "$REPO/rpm" "$REPO/data" "$T/"
cp "$REPO/rpm/0001-touch-controls.patch" "$T/"
: > "$T/$NAME-3.1.1.tar.bz2"          # Source0 must exist, --build-in-place never reads it
printf 'set(CMAKE_SKIP_RPATH ON CACHE BOOL "" FORCE)\n' > "$T/no-rpath.cmake"

"$D" exec $BOX rm -rf "$B"
"$D" cp -q "$T" "$BOX:$B"
"$D" exec $BOX chown -R sdk "$B"

echo "building $RPM, log: $LOG"
"$D" exec -u sdk -w "$B" -e CMAKE_TOOLCHAIN_FILE="$B/no-rpath.cmake" $BOX rpmbuild \
    --build-in-place --target=aarch64-meego-linux-gnu \
    --define "debug_package %{nil}" --define "_smp_mflags -j8" \
    --define "_rpmdir $B/RPMS" --define "_sourcedir $B" \
    --define "_rpmfilename %{name}-%{version}-%{release}.%{arch}.rpm" \
    --define "__patch patch" --define "optflags -O2 -g0" \
    --buildroot="$B/installroot" -bb "rpm/$NAME.spec" > "$LOG" 2>&1 ||
    { tail -30 "$LOG"; echo "BUILD FAILED" >&2; exit 1; }

"$D" exec -u sdk -w "$B" $BOX sh -c '
    bad() { echo "PACKAGE CHECK FAILED: $1" >&2; exit 1; }
    rm -rf x && mkdir x && cd x && rpm2cpio ../RPMS/*.rpm | cpio -idm 2>/dev/null
    BIN=usr/bin/harbour-chocolate-doom
    [ -x $BIN ] || bad "no game binary in the package"
    [ "$(rpm -qp --qf "%{ARCH}" ../RPMS/*.rpm)" = aarch64 ] || bad "not aarch64"
    rpm -qp --requires ../RPMS/*.rpm > ../requires
    grep -q "^libSDL2-2.0.so.0" ../requires || bad "does not use the SDL2 of the phone"
    if grep -i mixer ../requires; then bad "SDL_mixer must be built in, not required"; fi
    if readelf -d $BIN | grep -E "RPATH|RUNPATH"; then bad "library path baked into the binary"; fi
    rpm -qlp ../RPMS/*.rpm'

mkdir -p "$REPO/RPMS"
"$D" cp -q "$BOX:$B/RPMS/$RPM" "$REPO/RPMS/$RPM"
echo "BUILD OK"
cd "$REPO/RPMS" && shasum -a 256 "$RPM"
