#!/bin/sh
set -eu

if [ "$#" -ne 3 ]; then
    echo "Usage: $0 <sp16plugins checkout> <built SP-16 CLAP> <output ZIP>" >&2
    exit 2
fi
case "$3" in
    *.zip) ;;
    *) echo "Output must have a .zip extension" >&2; exit 2 ;;
esac

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
stage=$(mktemp -d)
trap 'rm -rf "$stage"' EXIT
trap 'exit 1' HUP INT TERM
mkdir -p "$stage/docs/licenses"

cp "$2" "$stage/TB-MPC-3-P-0.clap"
cp "$repo/README.md" "$stage/docs/"
cp "$repo/LICENSE.txt" "$stage/docs/"
cp "$repo/THIRD_PARTY.md" "$stage/docs/"
cp "$repo"/licenses/*.txt "$stage/docs/licenses/"
cp "$repo/LICENSE.txt" "$stage/docs/licenses/LICENSE-hdslave-plugin.txt"
cp "$repo/third_party/clap/LICENSE" "$stage/docs/licenses/MIT-CLAP.txt"

cat > "$stage/docs/INSTALL.txt" <<'EOF'
Unzip the archive at the root of the USB stick you use with hdslaveOS-SP16.
Keep the installed filename Plugins/TB-MPC-3-P-0.clap so existing projects can find it.
Open Track Type > Plugin > Select Plugin > hdslave Slink > Open UI.
The controls and encoder assignments are in the hdslaveOS-SP16 section of README.md.
LICENSE.txt and THIRD_PARTY.md sit beside this file.
EOF

sh "$1/template/package.sh" --name "hdslave Slink" "$stage/TB-MPC-3-P-0.clap" "$stage/docs" "$3"
