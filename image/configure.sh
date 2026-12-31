#!/bin/sh
# Runs inside the new root file system.
set -e
groups=
for g in sudo audio video input netdev plugdev render systemd-journal lpadmin scanner bluetooth; do getent group $g >/dev/null && groups="$groups${groups:+,}$g"; done
live=pipit
if [ -e /etc/pipit/setup ]; then  # a ready-made image: this account is for the first setup only, and leaves the usual number to the owner
  live=setup
  useradd -m -u 890 -s /bin/bash -c "Setup" -G "$groups" setup
  sed -i 's/^pipit /setup /' /etc/sudoers.d/pipit-live; sed -i 's/"pipit"/"setup"/' /etc/polkit-1/rules.d/50-pipit-live.rules
else useradd -m -s /bin/bash -c "Pipit" -G "$groups" pipit; fi
passwd -d $live >/dev/null
passwd -l root >/dev/null
chmod 0440 /etc/sudoers.d/pipit-live
rm -f /etc/motd; : > /etc/motd
cat > /etc/apt/sources.list <<S
deb http://deb.debian.org/debian trixie main contrib non-free-firmware
deb http://deb.debian.org/debian trixie-updates main contrib non-free-firmware
deb http://security.debian.org/debian-security trixie-security main contrib non-free-firmware
S
rm -f /etc/apt/sources.list.d/0000* /etc/apt/apt.conf.d/99mmdebstrap
printf 'needs_root_rights=auto\nallowed_users=console\n' > /etc/X11/Xwrapper.config
ln -sf /usr/share/zoneinfo/Etc/UTC /etc/localtime
sed "s/^user = \"pipit\"/user = \"$live\"/" /usr/share/perch/greetd-live.toml > /etc/greetd/config.toml
# The setup comes back should it ever end early: there is nobody else who could log in
[ $live = pipit ] || sed -i 's|start-greeter"|start-session"|; s|^user = "_greetd"|user = "setup"|' /etc/greetd/config.toml
systemctl enable NetworkManager systemd-timesyncd greetd >/dev/null 2>&1
systemctl set-default graphical.target >/dev/null 2>&1
# Nothing here runs on a schedule in a live session
systemctl disable apt-daily.timer apt-daily-upgrade.timer dpkg-db-backup.timer e2scrub_all.timer fstrim.timer e2scrub_reap.service NetworkManager-wait-online.service >/dev/null 2>&1 || true
# The firewall is on from the start: nothing gets in that was not asked for
sed -i 's/^ENABLED=.*/ENABLED=yes/' /etc/ufw/ufw.conf
systemctl enable ufw >/dev/null 2>&1
printf 'APT::Periodic::Update-Package-Lists "1";\nAPT::Periodic::Unattended-Upgrade "1";\nAPT::Periodic::AutocleanInterval "7";\n' > /etc/apt/apt.conf.d/20auto-upgrades
# These start when something needs them, or not at all, and take no memory until then
systemctl disable cups.service saned.socket unattended-upgrades.service >/dev/null 2>&1 || true
systemctl enable cups.socket cups.path avahi-daemon bluetooth >/dev/null 2>&1
fc-cache -f
for k in $(ls /lib/modules); do update-initramfs -c -k "$k"; done
