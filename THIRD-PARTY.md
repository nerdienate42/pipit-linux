# Software by others

This repository holds only Pipit's own work, under the GNU General Public License version 3 or later (see LICENSE),
apart from the public keys that Mozilla and Raspberry Pi sign their packages with: `image/base/usr/share/keyrings/mozilla.asc`
and `image/pi/usr/share/keyrings/raspberrypi-archive-keyring.pgp`.

The ISOs also hold packages from Debian 13, unmodified:

- **Which ones.** Each release lists them with their versions in `pipit-linux-VERSION-ARCH.packages`. The same list is in the ISO as `live/filesystem.packages`.
- **Their licenses** are on the system, in `/usr/share/doc/PACKAGE/copyright`.
- **Their source code** is offered by Debian: `apt source PACKAGE` with a `deb-src` line, https://sources.debian.org, or
  https://snapshot.debian.org for exact older versions. If you cannot get the source of a package in an ISO there, open an issue here.
- **Firmware.** Some packages from Debian's `non-free-firmware` section are included so that Wi-Fi, graphics and processors work.
  These are not free software. Their licenses allow passing them on unchanged.
- **Broadcom's Wi-Fi driver.** The Intel and AMD ISO holds the module `wl`, built from Debian's package `broadcom-sta-dkms` for the kernel on the ISO.
  It is not free software. Broadcom allows passing it on for use with its chips; the license is on the system in `/usr/share/doc/broadcom-sta/copyright`.
  It is loaded only on computers with a chip that needs it.

The image for the Raspberry Pi holds, besides Debian's packages, some from the repository of its makers, https://archive.raspberrypi.com/debian, unmodified:
the kernel (GPL version 2; its source is there as `linux`, and at https://github.com/raspberrypi/linux), the start firmware `raspi-firmware`, and the firmware
of the Wi-Fi and Bluetooth chips. The firmware is not free software. Its licenses, on the system in `/usr/share/doc/PACKAGE/copyright`, allow passing it on for use with a Raspberry Pi.

**Firefox is not included.** Pipit downloads it, unmodified, from Mozilla's own repository during the installation or when it is first opened.

Pipit Linux is an independent project. It is not made or endorsed by the Debian Project, Mozilla, Apple or Raspberry Pi Ltd.
Debian is a registered trademark of Software in the Public Interest, Inc. Firefox is a trademark of the Mozilla Foundation.
Raspberry Pi is a trademark of Raspberry Pi Ltd.
