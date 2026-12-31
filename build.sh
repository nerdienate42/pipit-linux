#!/bin/bash
# Builds the Pipit Linux ISOs. Run as root on Debian 13 (trixie), amd64.
#   ./build.sh [amd64|arm64|all] [stage]      default: amd64, every stage
# Stages: base     (re)create the Debian base and the compiler environment
#         desktop  compile the Perch desktop into a .deb
#         iso      repackage the last assembled system
# Without a stage, a cached base is reused. arm64 is built through qemu-user emulation.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")"

VERSION=${VERSION:-0.1.4}
REPO_URL=${REPO_URL:-$(cat repo-url 2>/dev/null || true)}   # where updates of the desktop come from, see publish.sh
OUT=${OUT:-$PWD/out}
MIRROR=${MIRROR:-http://deb.debian.org/debian}
TOP=${WORK:-/var/tmp/pipit-build}       # needs about 6 GB per architecture

say() { printf '\n\033[1;32m==> [%s] %s\033[0m\n' "$ARCH" "$*"; }
list() { sed 's/#.*//' "$@" | xargs | tr ' ' ','; }

select_arch() {
  ARCH=$1; WORK=$TOP/$ARCH
  ISO=$OUT/pipit-linux-$VERSION-$ARCH.iso
  case $ARCH in
    amd64) EFI=x64;  GRUBDIR=x86_64-efi ;;
    arm64) EFI=aa64; GRUBDIR=arm64-efi ;;
    *) echo "Unknown architecture: $ARCH"; exit 1 ;;
  esac
}

need_tools() {
  local miss=()
  for t in gpg mmdebstrap mksquashfs xorriso mformat mcopy; do command -v $t >/dev/null || miss+=($t); done
  if [ "$ARCH" = arm64 ] && [ "$(uname -m)" != aarch64 ]; then
    [ -e /proc/sys/fs/binfmt_misc/qemu-aarch64 ] || miss+=(qemu-user-binfmt)
  fi
  [ ${#miss[@]} = 0 ] || { echo "Missing tools: ${miss[*]} (see README.md)"; exit 1; }
  [ "$(id -u)" = 0 ] || { echo "Run as root."; exit 1; }
}

bootstrap() {  # directory, package list, extra mmdebstrap options
  local dir=$1 pkgs=$2; shift 2
  rm -rf "$dir"
  mmdebstrap --mode=root --variant=minbase --architectures="$ARCH" --aptopt='APT::Install-Recommends "false"' "$@" \
    --include="$pkgs" trixie "$dir" \
    "deb $MIRROR trixie main contrib non-free-firmware" \
    "deb $MIRROR trixie-updates main contrib non-free-firmware" \
    "deb http://security.debian.org/debian-security trixie-security main contrib non-free-firmware"
}

build_base() {
  mkdir -p "$WORK"
  say "Bootstrapping Debian trixie"
  bootstrap "$WORK/base" "$(list image/packages/base.list image/packages/$ARCH.list)" --dpkgopt=image/dpkg-excludes
  say "Preparing the compiler environment"
  bootstrap "$WORK/sdk" "$(list image/packages/sdk.list)" --dpkgopt=image/dpkg-excludes
}

in_chroot() {
  local r=$1; shift
  chroot "$r" /usr/bin/env -i PATH=/usr/sbin:/usr/bin:/sbin:/bin HOME=/root LANG=C.UTF-8 DEBIAN_FRONTEND=noninteractive "$@"
}

# /proc and /dev, for as long as programs run inside
open_root() {
  mount -t proc proc "$1/proc"; mount --bind /dev "$1/dev"
  trap "umount '$1/dev' '$1/proc' 2>/dev/null || true" EXIT
}
close_root() { umount "$1/dev" "$1/proc"; trap - EXIT; }

build_desktop() {
  say "Compiling the Perch desktop"
  rm -rf "$WORK/sdk/src"; cp -r desktop "$WORK/sdk/src"
  mkdir -p "$WORK/sdk/build"
  open_root "$WORK/sdk"
  in_chroot "$WORK/sdk" sh -ec "cmake -S /src -B /build -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX=/usr -DPERCH_VERSION=$VERSION
    cmake --build /build -j$(nproc)
    cd /build && rm -f *.deb; cpack -G DEB >/dev/null"
  close_root "$WORK/sdk"
  build_pipit_base
  ls -lh "$WORK"/sdk/build/*.deb
}

# The package that ties the system together: what it is made of, its settings and the key that signs its updates
build_pipit_base() {
  local P=$WORK/pipit-base
  ./publish.sh key >/dev/null
  rm -rf "$P"; cp -r image/base "$P"
  cp keys/pipit.gpg "$P/usr/share/keyrings/pipit.gpg"
  # Pictures and fonts of the boot menu and the start screen
  rm -rf "$WORK/sdk/tmp/art"; mkdir "$WORK/sdk/tmp/art"
  in_chroot "$WORK/sdk" sh -ec '/build/perch-desktop --boot-art /tmp/art
    F=/usr/share/fonts/opentype/inter; R="-r 0x20-0x17f,0x2010-0x2026,0x2190-0x2193"
    grub-mkfont $R -s 20 -o /tmp/art/inter-20.pf2 $F/Inter-Regular.otf; grub-mkfont $R -s 16 -o /tmp/art/inter-16.pf2 $F/Inter-Regular.otf'
  cp "$WORK"/sdk/tmp/art/{background,logo,select_*}.png "$WORK"/sdk/tmp/art/*.pf2 "$P/usr/share/grub/themes/pipit/"
  cp "$WORK/sdk/tmp/art/bird.png" "$P/usr/share/plymouth/themes/pipit/logo.png"; cp "$WORK/sdk/tmp/art/dot.png" "$P/usr/share/plymouth/themes/pipit/"
  rm -rf "$WORK/sdk/tmp/art"
  sed -i "s/@VERSION@/$VERSION/g; s/@DEPENDS@/$(list image/base.depends | sed 's/,/, /g')/" "$P/DEBIAN/control" "$P/usr/lib/os-release"
  (cd "$P" && find etc -type f | sed 's|^|/|' > DEBIAN/conffiles)
  chmod -R u=rwX,go=rX "$P"
  dpkg-deb --root-owner-group -b "$P" "$WORK/sdk/build/pipit-base_${VERSION}_all.deb" >/dev/null
  rm -rf "$P"
}

build_root() {
  say "Assembling the live system"
  rm -rf "$WORK/root"; cp -a "$WORK/base" "$WORK/root"
  local R=$WORK/root
  cp "$WORK"/sdk/build/*.deb "$R/tmp/"
  open_root "$R"
  in_chroot "$R" sh -c 'dpkg -i /tmp/*.deb && rm /tmp/*.deb'
  cp -r --remove-destination --no-preserve=ownership image/overlay/. "$R/"
  sed -i "s/@VERSION@/$VERSION/g" "$R/etc/issue"
  [ -z "$REPO_URL" ] || in_chroot "$R" /usr/lib/perch/admin source "$REPO_URL"
  install -m755 image/configure.sh "$R/tmp/configure.sh"
  in_chroot "$R" /tmp/configure.sh
  close_root "$R"
  rm -rf "$R"/tmp/* "$R"/var/tmp/* "$R"/var/cache/apt/*.bin "$R"/var/cache/apt/archives/*.deb \
         "$R"/var/lib/apt/lists/*_* "$R"/var/log/*.log "$R"/var/log/apt/* "$R"/var/cache/debconf/*-old
  rm -f "$R/etc/resolv.conf"   # NetworkManager writes it
  : > "$R/etc/machine-id"; rm -f "$R/var/lib/dbus/machine-id"
  du -shx "$R"
}

build_iso() {
  say "Compressing the root file system"
  local I=$WORK/iso R=$WORK/root ID; ID=$(cat /proc/sys/kernel/random/uuid)
  rm -rf "$I"; mkdir -p "$I"/{live,boot/grub,EFI/boot,.disk/id} "$OUT"
  cp "$R"/boot/vmlinuz-* "$I/live/vmlinuz"
  cp "$R"/boot/initrd.img-* "$I/live/initrd.img"
  in_chroot "$R" dpkg-query -W > "$I/live/filesystem.packages"
  mksquashfs "$R" "$I/live/filesystem.squashfs" -comp zstd -Xcompression-level 19 -b 1M -noappend -quiet -no-progress \
    -wildcards -e 'boot/initrd.img*' 'boot/vmlinuz*' 'proc/*' 'sys/*' 'run/*'
  : > "$I/.disk/id/$ID"; echo "Pipit Linux $VERSION $ARCH" > "$I/.disk/info"

  say "Building boot loaders"
  sed "s/@VERSION@/$VERSION/g" image/grub/grub.cfg > "$I/boot/grub/grub.cfg"
  mkdir -p "$I/boot/grub/fonts" "$I/boot/grub/themes"
  cp "$R/usr/share/grub/unicode.pf2" "$I/boot/grub/fonts/"
  cp -r "$R/usr/share/grub/themes/pipit" "$I/boot/grub/themes/"
  local BIOS=()
  if [ "$ARCH" = amd64 ]; then
    mkdir -p "$I/boot/grub/fonts" "$I/boot/grub/i386-pc"
    cp "$R"/usr/lib/grub/i386-pc/*.{mod,lst} "$I/boot/grub/i386-pc/"
    in_chroot "$R" grub-mkimage -O i386-pc-eltorito -p /boot/grub -o /tmp/eltorito.img \
      biosdisk iso9660 part_gpt part_msdos search search_fs_file normal
    mv "$R/tmp/eltorito.img" "$I/boot/grub/i386-pc/"
    BIOS=(--grub2-mbr "$R/usr/lib/grub/i386-pc/boot_hybrid.img" --mbr-force-bootable
          -b /boot/grub/i386-pc/eltorito.img -no-emul-boot -boot-load-size 4 -boot-info-table --grub2-boot-info -eltorito-alt-boot)
  fi
  # UEFI: Microsoft-signed shim, Debian-signed GRUB, so Secure Boot can stay on
  mkdir -p "$I/boot/grub/$GRUBDIR"; cp "$R"/usr/lib/grub/$GRUBDIR/*.{mod,lst} "$I/boot/grub/$GRUBDIR/"
  cp "$R/usr/lib/shim/shim$EFI.efi.signed" "$I/EFI/boot/boot$EFI.efi"
  cp "$R/usr/lib/grub/$GRUBDIR-signed/gcd$EFI.efi.signed" "$I/EFI/boot/grub$EFI.efi"
  cp "$R/usr/lib/shim/mm$EFI.efi.signed" "$I/EFI/boot/mm$EFI.efi"
  printf 'search --file --set=root /.disk/id/%s\nset prefix=($root)/boot/grub\nconfigfile ($root)/boot/grub/grub.cfg\n' "$ID" > "$WORK/efi.cfg"
  rm -f "$WORK/efi.img"; mformat -C -i "$WORK/efi.img" -T 32768 -h 64 -s 32 -v PIPITEFI ::   # FAT16, right for 16 MB
  mmd -i "$WORK/efi.img" ::EFI ::EFI/boot ::EFI/debian
  mcopy -i "$WORK/efi.img" "$I"/EFI/boot/*.efi ::EFI/boot/
  mcopy -i "$WORK/efi.img" "$WORK/efi.cfg" ::EFI/debian/grub.cfg
  (cd "$I" && find . -type f ! -name md5sum.txt ! -name eltorito.img -print0 | sort -z | xargs -0 md5sum > md5sum.txt)

  say "Writing $ISO"
  rm -f "$ISO"
  xorriso -as mkisofs -r -J -joliet-long -V "PIPIT_${VERSION//./_}" -o "$ISO" -partition_offset 16 \
    -append_partition 2 28732ac11ff8d211ba4b00a0c93ec93b "$WORK/efi.img" -appended_part_as_gpt \
    -c /boot/boot.cat "${BIOS[@]}" -e --interval:appended_partition_2:all:: -no-emul-boot \
    "$I" 2>&1 | tail -3
  (cd "$OUT" && sha256sum "$(basename "$ISO")" | tee "$(basename "$ISO").sha256")
  cp "$I/live/filesystem.packages" "${ISO%.iso}.packages"   # what is inside, for whoever wants the sources
  ls -lh "$ISO"
}

run() {
  select_arch "$1"; need_tools
  case ${2:-} in
    base) build_base ;;
    desktop) build_desktop ;;
    iso) build_iso ;;
    '') [ -d "$WORK/sdk/usr" ] || build_base; build_desktop; build_root; build_iso ;;
    *) sed -n '2,8p' "$0"; exit 1 ;;
  esac
}
if [ "${1:-amd64}" = all ]; then run amd64 "${2:-}"; run arm64 "${2:-}"; else run "${1:-amd64}" "${2:-}"; fi
