#!/bin/bash
# Drives a real Perch session on a virtual display. Usage: desktop-test.sh <build dir> [screenshot dir]
# Needs: Xvfb xdotool x11-utils imagemagick, and for the new programs ffmpeg, sane-utils, dbus-x11 or dbus, python3-dbus, python3-gi
BIN=$(readlink -f "${1:?build directory}") || exit 1; SHOTS=${2:-}
T=$(mktemp -d /var/tmp/perch-test.XXXX); export HOME=$T/home XDG_RUNTIME_DIR=$T/run PATH=$BIN:$PATH DISPLAY=:97 LC_ALL=C.UTF-8
mkdir -p "$HOME/.local/share/applications" "$XDG_RUNTIME_DIR"
cp "$(dirname "$0")"/../desktop/data/applications/* "$HOME/.local/share/applications/"
# A pretend printer that keeps what it is sent, and SANE's own pretend scanner
mkdir -p "$T/bin" "$T/sane"; export PATH=$T/bin:$PATH SANE_CONFIG_DIR=$T/sane
printf '#!/bin/sh\ncase $1 in -e) echo Office_Laser;; esac\n' > "$T/bin/lpstat"
printf '#!/bin/sh\necho "$@" > %s/lp.txt\nfor f; do :; done; cp "$f" %s/printed.pdf\n' "$T" "$T" > "$T/bin/lp"; chmod +x "$T"/bin/*
echo test > "$T/sane/dll.conf"; cp /etc/sane.d/test.conf "$T/sane/" 2>/dev/null
Xvfb :97 -screen 0 1280x800x24 >/dev/null 2>&1 & XV=$!
sleep 1; perch-session >"$T/session.log" 2>&1 & SES=$!
trap 'kill $SES; sleep .3; kill $XV; rm -rf "$T"' EXIT
pass=0; failed=0
ok() { if [ "$2" = "$3" ]; then pass=$((pass+1)); echo "ok    $1"; else failed=$((failed+1)); echo "FAIL  $1: expected [$3], got [$2]"; fi; }
key() { xdotool key --delay 40 "$@"; sleep .25; }
typ() { xdotool type --delay 12 "$1"; sleep .25; }
click() { xdotool mousemove "$1" "$2"; sleep .12; xdotool click "${3:-1}"; sleep .25; }
drag() { xdotool mousemove "$1" "$2" mousedown 1; sleep .08; for i in 1 2 3 4 5 6; do xdotool mousemove $(($1+($3-$1)*i/6)) $(($2+($4-$2)*i/6)); sleep .03; done; [ -n "$5" ] && shot "$5"; xdotool mouseup 1; sleep .3; }
shot() { [ -n "$SHOTS" ] && import -window root "$SHOTS/$1.png"; }
active() { xprop -root _NET_ACTIVE_WINDOW | grep -o '0x[0-9a-f]*'; }
cls() { local a; a=$(active); [ "$a" = 0x0 ] && echo none || xprop -id "$a" WM_CLASS | cut -d'"' -f2; }
name() { xdotool getwindowname "$(active)"; }
state() { xprop -id "$(active)" _NET_WM_STATE | grep -o "$1" | head -1; }
geo() { xwininfo -id "$(active)" | awk '/Absolute/{printf "%s ",$NF}/Width|Height/{printf "%s ",$NF}'; }
count() { xprop -root _NET_CLIENT_LIST | grep -o 0x | wc -l; }
waitfor() { for i in $(seq 40); do [ "$(cls)" = "$1" ] && { sleep .3; return; }; sleep .1; done; }

for i in $(seq 40); do pgrep -x perch-panel >/dev/null && break; sleep .1; done; sleep .8
echo "-- launcher"
key super; shot launcher; typ "text ed"; key Return; waitfor perch-edit
ok "launcher search starts the editor" "$(cls)" perch-edit
echo "-- editor"
typ "hello world"; key Return; typ "second line"; key ctrl+z; key ctrl+shift+z
key ctrl+s; sleep .2; shot save-dialog; typ "note.txt"; key Return; sleep .3
ok "save as writes the file" "$(cat "$HOME/Documents/note.txt")" $'hello world\nsecond line'
ok "title follows the file" "$(name)" note.txt
key ctrl+a ctrl+c; key ctrl+End; key ctrl+v; key ctrl+s
ok "copy and paste" "$(cat "$HOME/Documents/note.txt")" $'hello world\nsecond linehello world\nsecond line'
key ctrl+z; key ctrl+s; ok "undo" "$(cat "$HOME/Documents/note.txt")" $'hello world\nsecond line'
key ctrl+f; typ "second"; key Tab; typ "third"; key Return; key Escape; key ctrl+s; shot editor
ok "find and replace" "$(cat "$HOME/Documents/note.txt")" $'hello world\nthird line'
typ "x"; key alt+F4; ok "unsaved changes hold the window open" "$(cls)" perch-edit; shot unsaved
key Escape; key ctrl+z
echo "-- windows"
key super+Left; ok "snap left" "$(geo)" "6 36 631 680 "
key super+Right; ok "snap right" "$(geo)" "643 36 631 680 "
key super+Up; ok "maximize" "$(state MAXIMIZED_VERT)" MAXIMIZED_VERT
key super+Down; ok "restore" "$(state MAXIMIZED_VERT)" ""
key super+e; waitfor perch-files; ok "Super+E opens files" "$(cls)" perch-files
key alt+Tab; ok "Alt+Tab goes back" "$(cls)" perch-edit
xdotool keydown alt; key Tab; shot switcher; xdotool keyup alt; sleep .3; ok "Alt+Tab again" "$(cls)" perch-files
key super+2; ok "workspace 2 is empty" "$(cls)" "none"
key super+t; waitfor perch-term; ok "terminal on workspace 2" "$(cls)" perch-term
key super+1; ok "back on workspace 1" "$(cls)" perch-files
key super+2; key super+shift+1; ok "window sent away" "$(cls)" none
key super+1; key super+d; ok "show desktop" "$(cls)" none; key super+d
xdotool windowactivate "$(xdotool search --class perch-term | tail -1)"; sleep .3; ok "activate by request" "$(cls)" perch-term
read -r x y w h <<<"$(geo)"; drag $((x+200)) $((y+18)) $((x+360)) $((y+38)); read -r x2 y2 _ <<<"$(geo)"
ok "drag by the title bar" "$((x2-x)) $((y2-y))" "160 20"
drag $((x2+w+3)) $((y2+h+3)) $((x2+w-97)) $((y2+h-47)); read -r _ _ w3 h3 <<<"$(geo)"; ok "resize by the corner" "$((w-w3)) $((h-h3))" "100 50"
read -r x y _ <<<"$(geo)"; drag $((x+200)) $((y+18)) 1 400 snap-preview; ok "drag to the left edge" "$(geo)" "6 36 631 680 "
read -r x y _ <<<"$(geo)"; drag $((x+200)) $((y+18)) 500 200; read -r _ _ w4 h4 <<<"$(geo)"; ok "pulling it off restores the size" "$w4 $h4" "$w3 $h3"
echo "-- terminal"
typ 'echo $((6*7)) > ~/out; tput cols > ~/cols'; key Return; sleep .3; ok "shell runs" "$(cat ~/out)" 42
key super+Up; typ 'tput cols > ~/cols2'; key Return; sleep .3; ok "size follows the window" "$([ "$(cat ~/cols2)" -gt "$(cat ~/cols)" ] && echo yes)" yes
key super+Down
if command -v vim >/dev/null; then typ 'vim -u NONE ~/v.txt'; key Return; sleep .5; key i; typ 'from vim'; key Return; key Up; typ 'top '; shot vim; key Escape; typ ':wq'; key Return; sleep .4; ok "vim works" "$(cat ~/v.txt)" $'top from vim'; fi
typ 'seq 1 200000 | tail -1 > ~/n; seq 1 30000; echo done > ~/d'; key Return; for i in $(seq 60); do [ -f ~/d ] && break; sleep .1; done; ok "heavy output" "$(cat ~/d)" "done"
n=$(count); typ exit; key Return; sleep .4; ok "exit closes the window" "$(count)" $((n-1))
echo "-- files"
for id in $(xdotool search --onlyvisible --class perch-files); do xdotool windowactivate $id 2>/dev/null; done; sleep .4; ok "files is active" "$(cls)" perch-files
key ctrl+l; typ "$HOME/Documents"; key Return; ok "typed path" "$(name)" Documents
key ctrl+shift+n; typ "My folder"; key Return; ok "new folder" "$([ -d "$HOME/Documents/My folder" ] && echo yes)" yes
typ "note"; key F2; typ "renamed & odd%.txt"; key Return; ok "rename" "$(cat "$HOME/Documents/renamed & odd%.txt")" $'hello world\nthird line'
key ctrl+c; key ctrl+v; sleep .5; ok "copy keeps both" "$(ls "$HOME/Documents")" $'My folder\nrenamed & odd% 2.txt\nrenamed & odd%.txt'
shot files; key ctrl+x; key ctrl+l; typ "$HOME/Documents/My folder"; key Return; key ctrl+v; sleep .5
ok "cut and paste moves" "$(ls "$HOME/Documents/My folder")" "renamed & odd%.txt"
typ "ren"; key Delete; ok "delete goes to the trash" "$(ls "$HOME/.local/share/Trash/files"; ls "$HOME/Documents/My folder")" "renamed & odd%.txt"
key ctrl+l; typ "$HOME/.local/share/Trash/files"; key Return; key Down; key shift+F10; click 700 200 3; key Escape; key ctrl+a
read -r x y w h <<<"$(geo)"; click $((x+300)) $((y+90)) 3; shot trash-menu; key Down Return; sleep .3
ok "restore from the trash" "$(ls "$HOME/Documents/My folder")" "renamed & odd%.txt"
echo "-- settings"
key super+i; waitfor perch-settings; ok "Super+I opens settings" "$(cls)" perch-settings; shot settings
read -r x y w h <<<"$(geo)"; click $((x+w-30)) $((y+h-60)); shot settings-b
for p in display sound bluetooth keyboard printers security updates time about; do perch-settings $p & sleep .9; shot "settings-$p"; key alt+F4; done
ok "settings pages close" "$(cls)" perch-settings
perch-monitor & sleep 4; shot monitor; ok "monitor" "$(cls)" perch-monitor
echo "-- panel"
click 1220 15; shot calendar; key Escape; click 1085 15; shot network; key Escape; click 1118 15; shot controls; key Escape
click 640 300 3; key Escape
echo "-- printing"
seq 1 200 > "$HOME/Documents/long.txt"; perch-edit "$HOME/Documents/long.txt" & waitfor perch-edit
key ctrl+p; sleep .4; shot print; key Return; sleep .8
ok "print sends a job" "$(cut -d' ' -f1-6 "$T/lp.txt")" "-d Office_Laser -n 1 -t long.txt"
ok "as a PDF" "$(head -c 5 "$T/printed.pdf")" "%PDF-"; key ctrl+w
echo "-- viewer"
cp "$T/printed.pdf" "$HOME/Documents/doc.pdf"; perch-view "$HOME/Documents/doc.pdf" & waitfor perch-view; sleep .5
key ctrl+f; typ 150; sleep .6; shot pdf; key Escape; ok "opens a PDF" "$(name)" doc.pdf; key ctrl+w
convert -size 900x600 gradient:orange-purple "$HOME/Pictures/a.jpg"; convert -size 300x500 plasma: "$HOME/Pictures/b.png"
perch-view "$HOME/Pictures/a.jpg" & waitfor perch-view; key Right; ok "next picture" "$(name)" b.png; shot picture
key Delete; sleep .3; ok "delete goes to the trash" "$(ls "$HOME/Pictures")" a.jpg; key ctrl+w
if command -v scanimage >/dev/null; then echo "-- scanner"
  perch-scan & waitfor perch-scan; sleep 2; key Return; sleep 3; key ctrl+s; key ctrl+a; typ scan.pdf; key Return; sleep 1; shot scan
  ok "a scan becomes a PDF" "$(head -c 5 "$HOME/Documents/scan.pdf")" "%PDF-"; key ctrl+w
fi
if command -v ffmpeg >/dev/null; then echo "-- player"
  ffmpeg -v error -f lavfi -i testsrc2=s=640x360 -f lavfi -i sine -t 20 "$HOME/Videos/one.mp4"; ffmpeg -v error -f lavfi -i testsrc=s=640x360 -t 20 "$HOME/Videos/two.mp4"
  perch-play "$HOME/Videos/one.mp4" 2>/dev/null & waitfor perch-play; sleep 1.5; shot play
  ok "the film is on the screen" "$(import -window root -crop 300x200+490+300 png:- | convert - -format '%[fx:mean>0.1]' info:)" 1
  key f; sleep .5; ok "full screen" "$(state FULLSCREEN)" FULLSCREEN; shot play-full; key Escape; ok "and back" "$(state FULLSCREEN)" ""
  key n; sleep .6; ok "the next film in the folder" "$(name)" two.mp4; key ctrl+w
fi
if python3 -c 'import dbus, gi' 2>/dev/null; then echo "-- bluetooth"
  export PERCH_TEST_BUS=1; eval "$(dbus-daemon --session --fork --print-address=1 --print-pid=1 | { read -r a; read -r b; echo "export DBUS_SESSION_BUS_ADDRESS='$a'; BUS=$b"; })"
  python3 "$(dirname "$0")/mock-bluez.py" > "$T/blue.log" 2>&1 & sleep 1
  perch-settings bluetooth & sleep 2; read -r x y w h <<<"$(geo)"; click $((x+730)) $((y+256)); sleep .5; shot pair; key Return; sleep .6; shot paired
  ok "a phone is paired after both show the code" "$(grep -c 'paired My Phone\|connect My Phone' "$T/blue.log")" 2; key ctrl+w; kill $BUS; unset PERCH_TEST_BUS DBUS_SESSION_BUS_ADDRESS
fi
echo "-- screen size"
key super+4; sleep .5; import -window root -crop 60x26+0+0 "$T/before.png"
xrandr --newmode 1000x640 60 1000 1010 1020 1030 640 650 660 670; xrandr --addmode screen 1000x640; xrandr --output screen --mode 1000x640; sleep 1.5; shot small
import -window root -crop 60x26+0+0 "$T/after.png"; ok "the picture fits a new size" "$(compare -metric AE -fuzz 12% "$T/before.png" "$T/after.png" null: 2>&1 | cut -d' ' -f1)" 0
ok "the bar and the desktop follow" "$([ "$(xwininfo -root -tree | grep -c '"perch-\(panel\|desktop\)") *1000x')" -ge 2 ] && echo yes)" yes
xrandr --output screen --mode 1280x800; sleep 1; key super+1
echo "-- lock"
perch-term & waitfor perch-term; perch-lock & L=$!; sleep 1; typ 'echo leaked > ~/leak'; key Return; sleep 3; shot lock
ok "a wrong password does not unlock" "$(kill -0 $L && echo locked)" locked
ok "nothing typed reaches the windows" "$([ -e ~/leak ] && echo leaked)" ""
key super+t; key super+q; ok "shortcuts are off while locked" "$(pgrep -xc perch-term)" 1
kill -9 $L; sleep .5; xdotool windowactivate "$(xdotool search --class perch-term | tail -1)"; sleep .3; key super+q
echo "-- robustness"
n=$(count); a=$(pgrep -x perch-wm); kill -9 $a; sleep 1.5; ok "window manager comes back" "$([ -n "$(pgrep -x perch-wm)" ] && [ "$(pgrep -x perch-wm)" != "$a" ] && echo yes)" yes
ok "no window was lost" "$(count)" "$n"; shot after-restart
key Print; sleep .8; ok "screenshot key" "$(ls "$HOME/Pictures" | grep -vc "^a.jpg")" 1
ok "session log is clean" "$(grep -v "compositing with" "$T/session.log")" ""
while [ "$(count)" -gt 0 ] && [ $((++guard)) -lt 20 ]; do key super+q; done; ok "all windows close" "$(count)" 0
echo "$pass passed, $failed failed"; [ $failed = 0 ]
