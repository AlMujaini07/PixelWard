"""Session-bus fixtures for the installed Linux package smoke tests."""
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib


class Player(dbus.service.Object):
    @dbus.service.method("org.freedesktop.DBus.Properties", in_signature="ss", out_signature="v")
    def Get(self, interface, prop):
        assert (interface, prop) == ("org.mpris.MediaPlayer2.Player", "PlaybackStatus")
        return dbus.String("Playing")


class Monitor(dbus.service.Object):
    @dbus.service.method("org.gnome.Mutter.IdleMonitor", out_signature="t")
    def GetIdletime(self):
        return 42000


class Session(dbus.service.Object):
    @dbus.service.method("org.gnome.SessionManager", in_signature="u", out_signature="b")
    def IsInhibited(self, flags):
        return flags == 8


DBusGMainLoop(set_as_default=True)
bus = dbus.SessionBus()
player = Player(dbus.service.BusName("org.mpris.MediaPlayer2.Test", bus), "/org/mpris/MediaPlayer2")
monitor = Monitor(dbus.service.BusName("org.gnome.Mutter.IdleMonitor", bus), "/org/gnome/Mutter/IdleMonitor/Core")
session = Session(dbus.service.BusName("org.gnome.SessionManager", bus), "/org/gnome/SessionManager")
print("ready", flush=True)
GLib.MainLoop().run()
