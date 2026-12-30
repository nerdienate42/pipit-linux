#!/bin/bash
# Publishes a new version of the Pipit desktop as an apt repository: a folder of plain files that any web server,
# GitHub Pages included, can offer. Installed systems then get it like every other update.
#   VERSION=0.1.4 ./publish.sh          compiles for both architectures and fills out/repo
#   VERSION=0.1.4 ./publish.sh amd64    for one only
#   BUILT=1 VERSION=0.1.4 ./publish.sh  takes the packages of the ISOs just built, without compiling again
#   ./publish.sh key                    makes the signing key, once
# Afterwards copy the contents of out/repo to the address in the file repo-url.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"
OUT=${OUT:-$PWD/out}; REPO=$OUT/repo; TOP=${WORK:-/var/tmp/pipit-build}
export GNUPGHOME=$PWD/keys/gnupg

make_key() {  # whoever holds keys/ can update every Pipit system, and nobody can without it
  [ -s keys/pipit.gpg ] && return
  mkdir -p -m 700 keys keys/gnupg
  gpg --batch --quiet --pinentry-mode loopback --passphrase '' --quick-generate-key 'Pipit Linux updates' ed25519 sign never
  gpg --batch --export 'Pipit Linux updates' > keys/pipit.gpg
  echo "Made a new signing key in $PWD/keys. Keep a copy of that folder somewhere safe and private."
}

make_key
[ "${1:-}" = key ] && exit 0
[ -n "${VERSION:-}" ] || { echo "Say which version, for example: VERSION=0.1.4 ./publish.sh"; exit 1; }
mkdir -p "$REPO"
old=$(ls "$REPO"/pipit-base_*_all.deb 2>/dev/null | sed 's/.*pipit-base_\(.*\)_all.deb/\1/' | sort -V | tail -1 || true)
[ -z "$old" ] || dpkg --compare-versions "$VERSION" gt "$old" || { echo "Version $VERSION is not newer than $old, which is already published. Systems would ignore it."; exit 1; }
[ "${1:-all}" = all ] && archs="amd64 arm64" || archs=$1
for a in $archs; do
  [ -n "${BUILT:-}" ] || VERSION=$VERSION ./build.sh "$a" desktop
  cp "$TOP/$a"/sdk/build/perch-desktop_"$VERSION"_"$a".deb "$TOP/$a"/sdk/build/pipit-base_"$VERSION"_all.deb "$REPO/"
done
# The version before stays, for systems that are fetching it just now
for f in "$REPO"/*.deb; do v=$(dpkg-deb -f "$f" Version); [ "$v" = "$VERSION" ] || [ "$v" = "$old" ] || rm "$f"; done

cd "$REPO"
rm -f Release InRelease Packages*
apt-ftparchive packages . > Packages
gzip -9nk Packages
apt-ftparchive -o APT::FTPArchive::Release::Origin=Pipit -o APT::FTPArchive::Release::Label=Pipit \
  -o APT::FTPArchive::Release::Suite=stable -o APT::FTPArchive::Release::Codename=trixie \
  -o APT::FTPArchive::Release::Architectures="amd64 arm64" release . > ../Release.new
mv ../Release.new Release
gpg --batch --yes --quiet --clearsign -o InRelease Release
touch .nojekyll   # GitHub Pages then serves the files as they are
echo; echo "Version $VERSION is in $REPO:"; ls -lh "$REPO"
