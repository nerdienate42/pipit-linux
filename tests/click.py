# click.py <qmp socket> <x> <y> [left|right|move]   x and y from 0 to 1000 across the screen
import json, socket, sys, time
s = socket.socket(socket.AF_UNIX)
s.connect(sys.argv[1])
f = s.makefile('rw')
def cmd(**k):
    f.write(json.dumps(k) + '\n'); f.flush(); f.readline()
f.readline()
cmd(execute='qmp_capabilities')
at = [{'type': 'abs', 'data': {'axis': a, 'value': int(float(v) * 32767 / 1000)}} for a, v in zip('xy', sys.argv[2:4])]
cmd(execute='input-send-event', arguments={'events': at})
time.sleep(.4)
button = sys.argv[4] if len(sys.argv) > 4 else 'left'
if button != 'move':
    for down in (True, False):
        cmd(execute='input-send-event', arguments={'events': [{'type': 'btn', 'data': {'button': button, 'down': down}}]})
        time.sleep(.12)
