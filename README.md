# Pipit Linux

I wanted to build my own custom Debian distro with a beautiful, Mac-like custom desktop while being super lightweight. It only uses about 425MB of memory when idle and requires 2.3GB of disk space. The OS comes in both ARM and AMD64 architectures and the ISO files are only about 704 MB and 842 MB, respectively. The world doesn't need another Linux distro but I wanted to see what it would take to build my own (with Claude) and customize it for myself. You're welcome to use it yourself if it suits your fancy. Ultimately I plan on using this project as a springboard for my next.

![The Perch desktop](screenshot.png)

A small Linux distribution for AMD64 and ARM64, built on Debian 13 (trixie), with **Perch**, a glass-style
desktop environment written from scratch in C++20 for X11 and OpenGL.

| File in [Releases](https://github.com/nerdienate42/pipit-linux/releases) | For |
|---|---|
| `pipit-linux-0.1.3-amd64.iso` | Intel and AMD PCs, BIOS or UEFI |
| `pipit-linux-0.1.3-arm64.iso` | ARM machines with UEFI firmware, and virtual machines on Apple silicon (UTM, Parallels, VMware) |

Secure Boot can stay on. The live system needs 1 GB of memory, 2 GB to browse the web.
A virtual machine follows the size of its window by itself (UTM, virt-manager, QEMU with a virtio graphics card).
If it does not, Settings, Display, Resolution, Other Size takes any width and height. On a Mac with a Retina screen, switch on Retina Mode in UTM's display
settings and give Pipit the pixels of the screen (such as 3024 × 1964), then use UTM in full screen; anything else is enlarged and looks soft.
Raspberry Pi and phone-style ARM boards do not have UEFI firmware by default, so the ARM ISO does not start on them as it is.

## Put it on a USB stick

This erases the stick.

- Any system: balenaEtcher, or Rufus in "DD image" mode.
- Linux: `sudo dd if=pipit-linux-0.1.3-amd64.iso of=/dev/sdX bs=4M conv=fsync status=progress`
- macOS: `diskutil list`, `diskutil unmountDisk /dev/diskN`, then `sudo dd if=pipit-linux-0.1.3-amd64.iso of=/dev/rdiskN bs=4m`

The stick starts a live session to try things out. It has no password, and what you change is gone after shutdown.
If the screen stays black, choose "safe graphics" in the boot menu.

## Install

Open **Install Pipit** on the desktop. It asks for the keyboard, time zone, a connection to the internet (optional), where to install, your name and a password (required).
With a connection, Firefox is downloaded from Mozilla and installed too, and a Wi-Fi network you joined is remembered.
Without one everything else is installed, and Firefox is downloaded when you first click it in the dock.

Pipit needs 8 GB and can go to:

- **a whole disk**, which erases everything on it
- **free space** beside another system, which erases nothing
- **one existing partition**, which erases that partition and leaves the others alone

The page "Where to install" has two modes. **Simple** offers the choices above, can delete a partition to make room, sets how large
Pipit becomes, and can turn the rest into a separate partition for your files (`/home`), which a later installation can keep.
**Partition Editor** creates, resizes, formats and deletes any partition, and lets you pick one for Pipit and one for your files.
Changes to partitions happen at once, so make a backup first. Making Windows smaller needs a full shutdown of Windows (hold Shift while
clicking Shut Down); one encrypted with BitLocker can only be made smaller in Windows. Windows checks the partition at its next start.

Beside another system, a menu at every start lets you choose between them. Make a backup first all the same.
An EFI computer uses the EFI partition the disk already has. If another Debian is on the same disk, Pipit's start menu takes
the place of Debian's (both use the folder `EFI/debian`) and lists that Debian too.

The installed system:

- shows a login screen at every start; there is no automatic login, the root account is locked, and `sudo` asks for your password
- locks with Super+L, after 10 minutes without input (Settings, Security), and before it sleeps
- has its firewall on: other computers cannot open connections to it
- installs Debian's security updates, new versions of Firefox and new versions of the desktop once a day by itself. Everything else waits in Settings, Software Update
- is **not encrypted**: the password keeps people out of the running system, but someone who takes the disk out,
  or starts the machine from another stick, can read the files

## Printers, scanners, Bluetooth

Printers from about the last ten years (AirPrint, IPP Everywhere, by network or USB) work without a driver and appear in the
print sheet by themselves. Settings, Printers finds older ones; drivers for many Epson, Canon, Brother and Samsung models are included.
Older HP printers need `sudo apt install printer-driver-hpcups`. Scanners that speak eSCL or WSD, and those SANE knows, appear in Scanner.
Bluetooth devices are paired in Settings, Bluetooth.

## Keys

| Keys | Action |
|---|---|
| Super, Super+Space | Applications |
| Super+L | Lock the screen |
| Super+T, Ctrl+Alt+T | Terminal |
| Super+E / Super+I | Files / Settings |
| Alt+Tab | Switch windows |
| Super+arrows | Half screen, maximize, restore, minimize |
| Super+1..4, with Shift | Go to a workspace, send the window there |
| Super+D | Show the desktop |
| Alt+F4, Super+Q | Close the window |
| Super+drag (left / right button) | Move / resize from anywhere in a window |
| Print | Save a screenshot in Pictures |

## What is ours and what is Debian's

Written here (`desktop/`): UI toolkit, window manager with its OpenGL compositor, menu bar, dock and launcher,
desktop, login and lock screens, installer, terminal emulator, file manager, text editor, picture and PDF viewer, media player, scanner, settings, system monitor,
session manager, all icons and wallpapers.

From Mozilla: Firefox, which is not on the ISO. It is downloaded from their own apt repository, which is allowed to supply nothing else.

From Debian: kernel, systemd, the Xorg display server, cairo and pango (drawing and text shaping),
greetd and PAM (checking passwords), Mesa, poppler (reading PDF), mpv and FFmpeg (decoding films and music),
CUPS and SANE (printing and scanning), BlueZ, ufw, NetworkManager, PipeWire, fonts, firmware.

## Build

On Debian 13 amd64, as root, with about 6 GB free in `/var/tmp` for each architecture:

    apt install mmdebstrap squashfs-tools xorriso mtools grub-pc-bin grub-common cmake g++ pkg-config dpkg-dev \
        libx11-dev libxext-dev libxrandr-dev libcairo2-dev libpango1.0-dev \
        libepoxy-dev libxcomposite-dev libxdamage-dev libxss-dev libpam0g-dev libsystemd-dev \
        libgdk-pixbuf-2.0-dev libpoppler-glib-dev libmpv-dev libegl-dev gnupg apt-utils qemu-user-binfmt
    ./build.sh all        # or amd64, arm64

The Debian base is cached in `/var/tmp/pipit-build`; run `./build.sh all base` first to refresh it.
Packages are listed in `image/packages`, system configuration is in `image/base` (updated later on
installed systems), `image/overlay` and `image/configure.sh` (only in the ISO).

The desktop alone: `cmake -S desktop -B build && cmake --build build`

On a machine without a graphics chip Mesa draws in software, and Perch switches to lighter effects by itself.
`PERCH_EFFECTS=full` or `light` decides it by hand.

## Send updates to installed systems

Debian's packages update from Debian, Firefox from Mozilla. The desktop (`perch-desktop`) and the settings and package list of Pipit (`pipit-base`)
come from an apt repository: a folder of files that any web server can offer. Pipit's own is the branch `gh-pages` of this repository,
at `https://nerdienate42.github.io/pipit-linux`. To run one of your own, for a version you changed:

1. Choose where it will live, for example a GitHub Pages site, and write the address into the file `repo-url`, such as
   `https://example.org/pipit`. Every ISO built from then on looks there.
2. Change what you like, then `VERSION=0.1.4 ./publish.sh`. Version numbers must go up.
3. Copy the contents of `out/repo` to that address.

Systems find it within a day, or at once with Settings, Software Update, Check Now.
To add a program to every installed Pipit, add its package to `image/base.depends` and publish.
A system installed from an ISO without an address gets one with `sudo /usr/lib/perch/admin source https://example.org/pipit`.

The packages are signed with the key in `keys/`, which is made at the first build. **Keep a private copy of that folder and never publish it.**
Whoever has it can send software to every Pipit, and without it installed systems accept no more updates.

## Test

    tests/desktop-test.sh <build dir>        # drives the desktop on a virtual display
    tests/vm.sh start uefi usb vm1           # boots the ISO in QEMU (bios, uefi, secure or arm; cd or usb)
    tests/vm.sh size vm1 1920 1080           # asks for another screen size, with GPU=virtio-vga or arm
    tests/vm.sh shot vm1 screen.png

## License

Pipit's own code is free software under the GNU General Public License, version 3 or (at your option) any later version; see [LICENSE](LICENSE).
It comes without any warranty. The ISO also holds many programs by others under their own licenses; see [THIRD-PARTY.md](THIRD-PARTY.md).
