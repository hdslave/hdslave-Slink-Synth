#!/bin/sh
# Makes the SP-16 release ZIP, whose contents are dragged into the stick's Plugins folder: Slink.clap, and the SP-16
# guide with the notices of what that build contains in Slink/docs/.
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

1. Unzip this file on your computer.
2. On the USB stick you start DriftOS from, open the Plugins folder. If the
   stick has none, make it at the root of the stick.
3. Drag these two into the Plugins folder:
     Slink.clap
     Slink   (a folder: this file, the guide and the licenses are in it)
   If the computer asks, replace the older copies of these two.
4. Coming from a version before 0.9.33: delete TB-MPC-3-P-0.clap there.
   Slink.clap uses com.hdslave.slink. Back up projects and presets.
   Open a copy in DriftOS with project and preset migration.
   Saving edits to an older user preset keeps the original.
5. Eject the stick before you pull it out.
6. In DriftOS, open Track Type > Plugin > Select Plugin > hdslave Slink > Open UI.

New instances play Slink's own pattern. To play it with your own notes, tap
Notes in the footer of its page. README.md has the key map, the pages and the
encoders. LICENSE.txt and THIRD_PARTY.md sit beside this file.

Older releases kept the guide in a folder of PluginDocs on the
stick. You can delete that folder.
EOF

sh "$1/template/package.sh" "$stage/Slink.clap" "$stage/docs" "$3"
