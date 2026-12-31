# Software by others

This repository holds only Pipit's own work, under the GNU General Public License version 3 or later (see LICENSE),
apart from `image/base/usr/share/keyrings/mozilla.asc`, the public key Mozilla signs its packages with.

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

**Firefox is not included.** Pipit downloads it, unmodified, from Mozilla's own repository during the installation or when it is first opened.

Pipit Linux is an independent project. It is not made or endorsed by the Debian Project, Mozilla or Apple.
Debian is a registered trademark of Software in the Public Interest, Inc. Firefox is a trademark of the Mozilla Foundation.
