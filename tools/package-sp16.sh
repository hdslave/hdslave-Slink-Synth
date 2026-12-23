#!/bin/sh
# Makes the SP-16 release ZIP: Plugins/Slink.clap, and the SP-16 guide with the notices of what that build contains.
# Nothing in it is about another device.
set -eu

if [ "$#" -ne 3 ]; then
    echo "Usage: $0 <sp16plugins checkout> <built SP-16 CLAP> <output ZIP>" >&2
    exit 2
fi

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
guide="$repo/docs/control-guides/sp16"
version=$(sed -n 's/^SP16_VERSION := //p' "$repo/Makefile")
if [ "$(basename "$3")" != "Slink-$version-SP-16.zip" ]; then
    echo "Name the output Slink-$version-SP-16.zip" >&2
    exit 2
fi
if ! LC_ALL=C grep -a -q -F "$version" "$2"; then
    echo "$2 is not version $version: build it with make sp16" >&2
    exit 1
fi
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$stage/docs/licenses"

cp "$2" "$stage/Slink.clap"
cp "$guide"/README.md "$guide"/THIRD_PARTY.md "$guide"/*.webp "$stage/docs/"
cp "$repo/LICENSE.txt" "$stage/docs/"
for notice in MIT-oc-firmware MIT-freesp16-sdk MIT-sp16plugins OFL-barlow OFL-barlow-condensed GCC-runtime-exception GPL-3.0; do
    cp "$repo/licenses/$notice.txt" "$stage/docs/licenses/"
done
cp "$repo/LICENSE.txt" "$stage/docs/licenses/LICENSE-hdslave-plugin.txt"
cp "$repo/third_party/clap/LICENSE" "$stage/docs/licenses/MIT-CLAP.txt"

cat > "$stage/docs/INSTALL.txt" <<EOF
hdslave Slink $version for DriftOS on SP-16

1. Unzip the archive at the root of the USB stick you use with DriftOS.
2. Coming from a version before 0.9.33: delete Plugins/TB-MPC-3-P-0.clap.
   Plugins/Slink.clap replaces it. The plug-in inside kept its id, so your
   projects find the new file with their settings and patterns.
3. Open Track Type > Plugin > Select Plugin > hdslave Slink > Open UI.

New instances play Slink's own pattern. To play it with your own notes, tap
Notes in the footer of its page. README.md has the key map, the pages and the
encoders. LICENSE.txt and THIRD_PARTY.md sit beside this file.
EOF

sh "$1/template/package.sh" --name "hdslave Slink" "$stage/Slink.clap" "$stage/docs" "$3"
