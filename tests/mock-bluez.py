#!/usr/bin/python3
# A pretend BlueZ on the session bus, enough for the Bluetooth page: an adapter and three devices, each paired in its own way.
import dbus, dbus.service, dbus.mainloop.glib, sys
from gi.repository import GLib
dbus.mainloop.glib.DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
name = dbus.service.BusName('org.bluez', bus)
OM, PROPS = 'org.freedesktop.DBus.ObjectManager', 'org.freedesktop.DBus.Properties'
objects, agent = {}, []
def log(*a): print(*a, flush=True)

class Rejected(dbus.DBusException): _dbus_error_name = 'org.bluez.Error.AuthenticationRejected'

class Root(dbus.service.Object):
    @dbus.service.method(OM, out_signature='a{oa{sa{sv}}}')
    def GetManagedObjects(self): return {p: {o.iface: o.props} for p, o in objects.items()}
class Manager(dbus.service.Object):
    @dbus.service.method('org.bluez.AgentManager1', in_signature='os', sender_keyword='s')
    def RegisterAgent(self, path, cap, s=None): agent[:] = [s, path]; log('agent', cap)
    @dbus.service.method('org.bluez.AgentManager1', in_signature='o')
    def RequestDefaultAgent(self, path): pass
class Thing(dbus.service.Object):
    def __init__(self, path, iface, props): self.iface, self.props = iface, props; objects[path] = self; super().__init__(bus, path)
    @dbus.service.signal(PROPS, signature='sa{sv}as')
    def PropertiesChanged(self, i, c, x): pass
    @dbus.service.method(PROPS, in_signature='ssv')
    def Set(self, i, k, v): log('set', k, bool(v)); self.put(k, v)
    def put(self, k, v): self.props[k] = v; self.PropertiesChanged(self.iface, {k: v}, [])
class Adapter(Thing):
    @dbus.service.method('org.bluez.Adapter1')
    def StartDiscovery(self): log('scan on')
    @dbus.service.method('org.bluez.Adapter1')
    def StopDiscovery(self): log('scan off')
    @dbus.service.method('org.bluez.Adapter1', in_signature='o')
    def RemoveDevice(self, p): objects.pop(p); log('forget'); self.put('Discovering', True)
class Device(Thing):
    @dbus.service.method('org.bluez.Device1', async_callbacks=('ok', 'bad'))
    def Pair(self, ok, bad):
        a = dbus.Interface(bus.get_object(*agent), 'org.bluez.Agent1')
        p = self._object_path
        def done(*x): log('paired', self.props['Alias']); self.put('Paired', True); ok()
        def no(e): log('refused', e.get_dbus_name()); bad(Rejected('no'))
        kind = self.props['Icon']
        if kind == 'phone': a.RequestConfirmation(p, dbus.UInt32(42193), reply_handler=done, error_handler=no)
        elif kind == 'input-keyboard': a.DisplayPasskey(p, dbus.UInt32(771204), dbus.UInt16(0), reply_handler=lambda: GLib.timeout_add(2500, done), error_handler=no)
        else: done()
    @dbus.service.method('org.bluez.Device1')
    def Connect(self): log('connect', self.props['Alias']); self.put('Connected', True)
    @dbus.service.method('org.bluez.Device1')
    def Disconnect(self): self.put('Connected', False)
    @dbus.service.method('org.bluez.Device1')
    def CancelPairing(self): log('cancel')
Root(bus, '/'); Manager(bus, '/org/bluez')
T, F = dbus.Boolean(True), dbus.Boolean(False)
Adapter('/org/bluez/hci0', 'org.bluez.Adapter1', dbus.Dictionary({'Powered': T, 'Alias': 'pipit'}, signature='sv'))
for i, (n, icon) in enumerate([('Travel Headphones', 'audio-headphones'), ('Desk Keyboard', 'input-keyboard'), ('My Phone', 'phone')]):
    Device('/org/bluez/hci0/dev_%d' % i, 'org.bluez.Device1', dbus.Dictionary({'Alias': n, 'Name': n, 'Icon': icon, 'Paired': F, 'Connected': F, 'Trusted': F, 'RSSI': dbus.Int16(-50)}, signature='sv'))
log('ready')
GLib.MainLoop().run()
