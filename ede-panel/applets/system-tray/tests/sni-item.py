#!/usr/bin/env python3
# Minimal StatusNotifierItem for testing the EDE tray: registers with the watcher and
# writes a line to /tmp/sni-activated when Activate is called.
import os
from gi.repository import Gio, GLib

XML = """<node><interface name="org.kde.StatusNotifierItem">
 <property name="Category" type="s" access="read"/><property name="Id" type="s" access="read"/>
 <property name="Title" type="s" access="read"/><property name="Status" type="s" access="read"/>
 <property name="IconName" type="s" access="read"/>
 <property name="ToolTip" type="(sa(iiay)ss)" access="read"/>
 <method name="Activate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
 <method name="SecondaryActivate"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
 <method name="ContextMenu"><arg name="x" type="i" direction="in"/><arg name="y" type="i" direction="in"/></method>
 <method name="Scroll"><arg name="d" type="i" direction="in"/><arg name="o" type="s" direction="in"/></method>
 <signal name="NewIcon"/></interface></node>"""
PROPS = {"Category": GLib.Variant("s", "ApplicationStatus"), "Id": GLib.Variant("s", "edetest"),
         "Title": GLib.Variant("s", "EDE test item"), "Status": GLib.Variant("s", "Active"),
         "IconName": GLib.Variant("s", "dialog-information"),
         "ToolTip": GLib.Variant("(sa(iiay)ss)", ("", [], "EDE test item", "tooltip body"))}

def on_call(conn, sender, path, iface, method, params, inv):
    if method in ("Activate", "SecondaryActivate", "ContextMenu", "Scroll"):
        with open("/tmp/sni-activated", "a") as f:
            f.write("%s %s\n" % (method, params.unpack()))
    inv.return_value(None)

def get_prop(conn, sender, path, iface, name):
    return PROPS[name]

bus = Gio.bus_get_sync(Gio.BusType.SESSION, None)
node = Gio.DBusNodeInfo.new_for_xml(XML)
bus.register_object("/StatusNotifierItem", node.interfaces[0], on_call, get_prop, None)
name = "org.kde.StatusNotifierItem-%d-1" % os.getpid()
Gio.bus_own_name_on_connection(bus, name, Gio.BusNameOwnerFlags.NONE, None, None)
GLib.timeout_add(500, lambda: bus.call_sync("org.kde.StatusNotifierWatcher", "/StatusNotifierWatcher",
    "org.kde.StatusNotifierWatcher", "RegisterStatusNotifierItem", GLib.Variant("(s)", (name,)),
    None, Gio.DBusCallFlags.NONE, -1, None) and False)
GLib.MainLoop().run()
