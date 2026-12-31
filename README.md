# Pipit Linux

I wanted to build my own custom Debian distro with a beautiful, Mac-like custom desktop while being super lightweight. It only uses about 425MB of memory when idle and requires 2.3GB of disk space. The OS comes in both ARM and AMD64 architectures and the ISO files are only about 720 MB and 857 MB, respectively. The world doesn't need another Linux distro but I wanted to see what it would take to build my own (with Claude) and customize it for myself. You're welcome to use it yourself if it suits your fancy.

![The Perch desktop](screenshot.png)

A small Linux distribution for AMD64 and ARM64, built on Debian 13 (trixie), with **Perch**, a glass-style
desktop environment written from scratch in C++20 for X11 and OpenGL.

| File in [Releases](https://github.com/nerdienate42/pipit-linux/releases) | For |
|---|---|
| `pipit-linux-0.1.6-amd64.iso` | Intel and AMD PCs, BIOS or UEFI |
| `pipit-linux-0.1.6-arm64.iso` | ARM machines with UEFI firmware, and virtual machines on Apple silicon (UTM, Parallels, VMware) |
| `pipit-linux-0.1.6-raspberry-pi.img.xz` | Raspberry Pi 3, 4, 400, 5 and 500, to write on a card |

## System Requirements

- 64-bit Intel or AMD PC (BIOS or UEFI), an ARM64 machine with UEFI firmware, or a 64-bit Raspberry Pi with at least 1 GB of memory
- 1 GB of memory, 2 GB to browse the web
- 8 GB of disk space to install
- Secure Boot can stay on, except with the Broadcom Wi-Fi chips of older Macs and laptops: their driver is not signed

## Try It and Install It

1. Write the ISO to a USB stick with balenaEtcher or Rufus ("DD image" mode), or with `sudo dd if=pipit-linux-0.1.6-amd64.iso of=/dev/sdX bs=4M conv=fsync status=progress`.
2. Boot from the stick. A live session starts, with the installer open. If the screen stays black, choose "safe graphics" in the boot menu.
3. Install to a whole disk, to free space, or to a partition beside another system. Make a backup first.

Connect to the internet during the installation and Firefox and all updates are installed too. The installer can encrypt the disk; the passphrase is then asked at every start, and without it the files are lost.

### On a Raspberry Pi

Write the `.img.xz` file to a memory card of 8 GB or more with Raspberry Pi Imager ("Use custom") or balenaEtcher. There is nothing to install: the first start asks for keyboard, internet and an account, and Pipit takes the whole card by itself. The card is not encrypted.

## Keyboard Shortcuts

| Keys | Action |
|---|---|
| Super, Super+Space | Applications |
| Super+L | Lock the screen |
| Super+T, Ctrl+Alt+T | Terminal |
| Super+E / Super+I | Files / Settings |
| Alt+Tab | Switch windows |
| Super+arrows | Half screen, maximize, restore, minimize |
| Super+Shift+Left / Right | Send the window to another display |
| Super+1..4, with Shift | Go to a workspace, send the window there |
| Super+D | Show the desktop |
| Super+N | Notifications |
| Ctrl+K in Files | Connect to a network drive |
| Alt+F4, Super+Q | Close the window |
| Super+drag (left / right button) | Move / resize from anywhere in a window |
| Print | Save a screenshot in Pictures |

## What is ours and what is Debian's

Written here (`desktop/`): UI toolkit, window manager with its OpenGL compositor, menu bar, dock and launcher, notifications,
desktop, login and lock screens, installer, terminal emulator, file manager, text editor, picture and PDF viewer, media player, scanner, clock, calendar, app store, settings, system monitor,
session manager, all icons and wallpapers.

From Mozilla: Firefox, which is not on the ISO. It is downloaded from their own apt repository, which is allowed to supply nothing else.

From the makers of the Raspberry Pi, only in the image for it: kernel and firmware, from their own apt repository, which may supply nothing else.

From Debian: kernel, systemd, the Xorg display server, cairo and pango (drawing and text shaping),
greetd and PAM (checking passwords), Mesa, poppler (reading PDF), mpv and FFmpeg (decoding films and music),
CUPS and SANE (printing and scanning), BlueZ, ufw, NetworkManager, WireGuard and OpenVPN, SSSD (domain accounts, downloaded when you join one), cryptsetup (disk encryption), cifs-utils (network drives), PipeWire, fonts, firmware.

## Build It Yourself

On Debian 13 amd64, as root, with about 6 GB free in `/var/tmp` for each architecture:

    apt install mmdebstrap squashfs-tools xorriso mtools grub-pc-bin grub-common cmake g++ pkg-config dpkg-dev \
        libx11-dev libxext-dev libxrandr-dev libcairo2-dev libpango1.0-dev \
        libepoxy-dev libxcomposite-dev libxdamage-dev libxss-dev libxi-dev libpam0g-dev libsystemd-dev \
        libgdk-pixbuf-2.0-dev libpoppler-glib-dev libmpv-dev libegl-dev gnupg apt-utils qemu-user-binfmt
    ./build.sh all        # or amd64, arm64, pi (after arm64)

The Debian base is cached in `/var/tmp/pipit-build`; run `./build.sh all base` first to refresh it.
Packages are listed in `image/packages`, system configuration is in `image/base` (updated later on
installed systems), `image/overlay` and `image/configure.sh` (only in the ISO), and `image/pi` holds what is special about the Raspberry Pi.

The desktop alone: `cmake -S desktop -B build && cmake --build build`

On a machine without a graphics chip Mesa draws in software, and Perch switches to lighter effects by itself.
`PERCH_EFFECTS=full` or `light` decides it by hand.

## License

Pipit's own code is free software under the GNU General Public License, version 3 or (at your option) any later version; see [LICENSE](LICENSE).
It comes without any warranty. The ISO also holds many programs by others under their own licenses; see [THIRD-PARTY.md](THIRD-PARTY.md).
