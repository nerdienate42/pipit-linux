#!/bin/bash
# Boot the ISO in QEMU and control it.
#   vm.sh start <bios|uefi|secure|arm> <cd|usb|none> <name> [extra qemu args]
#       DISK=file.img adds a disk, KEEP=1 keeps the firmware's boot entries from the last run
#       GPU=virtio-vga uses the virtual graphics card that can be resized (arm always does); size <name> <w> <h> asks for a size
#       NIC=none leaves out the network
#   vm.sh shot|key|type|click|stop <name> [args]        click takes x y as 0..1000
ARCH=amd64; [ "$2" = arm ] && ARCH=arm64
ISO=${ISO:-$(ls -t "$(dirname "$0")"/../out/*-$ARCH.iso | head -1)}; D=/var/tmp/pipit-vm; mkdir -p $D
mon() { printf '%s\n' "$2" | timeout 5 socat - UNIX-CONNECT:$D/$1.sock >/dev/null; }
case $1 in
start) n=$4; A=(-m ${MEM:-2048} -smp 4 -device intel-hda -device hda-duplex,audiodev=a -audiodev none,id=a
    -vnc unix:$D/$n.vnc -monitor unix:$D/$n.sock,server,nowait -serial file:$D/$n.serial -qmp unix:$D/$n.qmp,server,nowait -device qemu-xhci -device usb-tablet -pidfile $D/$n.pid -daemonize)
  Q=x86_64; [ "$2" = arm ] && Q=aarch64 || A+=(-nic "${NIC:-user,model=e1000}" $([ -n "$GPU" ] && echo -vga none -device $GPU || echo -vga std))
  [ -n "$DISK" ] && A+=(-drive if=none,id=hd,format=raw,file="$DISK",discard=unmap -device virtio-blk-pci,drive=hd,bootindex=2)
  [ "$2" != arm ] && [ -w /dev/kvm ] && A+=(-enable-kvm -cpu host) || A+=(-cpu max -accel tcg,thread=multi)
  V=/usr/share/OVMF
  case $2 in
    uefi) [ -n "$KEEP" ] || cp $V/OVMF_VARS_4M.fd $D/$n.vars; A+=(-machine q35 -drive if=pflash,format=raw,readonly=on,file=$V/OVMF_CODE_4M.fd -drive if=pflash,format=raw,file=$D/$n.vars);;
    secure) [ -n "$KEEP" ] || cp $V/OVMF_VARS_4M.ms.fd $D/$n.vars; A+=(-machine q35,smm=on -global driver=cfi.pflash01,property=secure,value=on
       -drive if=pflash,format=raw,readonly=on,file=$V/OVMF_CODE_4M.secboot.fd -drive if=pflash,format=raw,file=$D/$n.vars);;
    arm) if [ -z "$KEEP" ]; then truncate -s 0 $D/$n.code $D/$n.vars; truncate -s 64M $D/$n.code $D/$n.vars
         dd if=/usr/share/AAVMF/AAVMF_CODE.fd of=$D/$n.code conv=notrunc status=none; dd if=/usr/share/AAVMF/AAVMF_VARS.fd of=$D/$n.vars conv=notrunc status=none; fi
       A+=(-machine virt -device virtio-gpu-pci -device usb-kbd -nic user,model=virtio-net-pci
       -drive if=pflash,format=raw,readonly=on,file=$D/$n.code -drive if=pflash,format=raw,file=$D/$n.vars);;
  esac
  case $3 in cd) A+=(-drive if=none,id=c,media=cdrom,readonly=on,file="$ISO" -device virtio-scsi-pci -device scsi-cd,drive=c,bootindex=1);; usb) A+=(-drive if=none,id=u,format=raw,readonly=on,file="$ISO" -device usb-storage,drive=u,bootindex=1);; esac
  qemu-system-$Q "${A[@]}" "${@:5}";;
shot) mon $2 "screendump $D/$2.ppm"; sleep 1; convert $D/$2.ppm "${3:-$D/$2.png}";;
key) n=$2; shift 2; for k in "$@"; do mon $n "sendkey $k"; sleep .15; done;;
type) t=$3; for ((i=0;i<${#t};i++)); do c=${t:i:1}; case $c in ' ') k=spc;; .) k=dot;; /) k=slash;; -) k=minus;; '>') k=shift-dot;; '|') k=shift-backslash;; ';') k=semicolon;; '&') k=shift-7;; '$') k=shift-4;; '(') k=shift-9;; ')') k=shift-0;; "'") k=apostrophe;; '"') k=shift-apostrophe;; '*') k=shift-8;; '_') k=shift-minus;; '~') k=shift-grave_accent;; ':') k=shift-semicolon;; '=') k=equal;; ,) k=comma;; '@') k=shift-2;; [A-Z]) k=shift-${c,,};; *) k=$c;; esac; echo "sendkey $k 20"; sleep .06; done | timeout 60 socat - UNIX-CONNECT:$D/$2.sock >/dev/null;;
click) python3 "$(dirname "$0")/click.py" $D/$2.qmp "${@:3}";;
size) python3 "$(dirname "$0")/vnc-size.py" $D/$2.vnc "${@:3}";;
stop) kill "$(cat $D/$2.pid)";;
esac
