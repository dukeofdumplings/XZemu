"""Check for the macOS network-service condition that can crash rekordbox."""
from __future__ import annotations

import ctypes
import ctypes.util
import sys


def unavailable_wifi_services() -> list[str]:
    if sys.platform != "darwin":
        return []
    cf = ctypes.CDLL(ctypes.util.find_library("CoreFoundation"))
    sc = ctypes.CDLL(ctypes.util.find_library("SystemConfiguration"))
    ptr = ctypes.c_void_p

    def bind(lib, name, result, *args):
        fn = getattr(lib, name)
        fn.restype, fn.argtypes = result, args
        return fn

    preferences = bind(sc, "SCPreferencesCreate", ptr, ptr, ptr, ptr)
    current = bind(sc, "SCNetworkSetCopyCurrent", ptr, ptr)
    services = bind(sc, "SCNetworkSetCopyServices", ptr, ptr)
    interface = bind(sc, "SCNetworkServiceGetInterface", ptr, ptr)
    service_name = bind(sc, "SCNetworkServiceGetName", ptr, ptr)
    interface_type = bind(sc, "SCNetworkInterfaceGetInterfaceType", ptr, ptr)
    address = bind(sc, "SCNetworkInterfaceGetHardwareAddressString", ptr, ptr)
    count = bind(cf, "CFArrayGetCount", ctypes.c_long, ptr)
    item = bind(cf, "CFArrayGetValueAtIndex", ptr, ptr, ctypes.c_long)
    string = bind(cf, "CFStringGetCString", ctypes.c_bool, ptr, ctypes.c_char_p,
                  ctypes.c_long, ctypes.c_uint32)
    release = bind(cf, "CFRelease", None, ptr)
    create_string = bind(cf, "CFStringCreateWithCString", ptr, ptr, ctypes.c_char_p, ctypes.c_uint32)

    def text(value):
        if not value:
            return ""
        buf = ctypes.create_string_buffer(1024)
        return buf.value.decode("utf-8", "replace") if string(value, buf, len(buf), 0x08000100) else ""

    app_name = create_string(None, b"XZemu Link check", 0x08000100)
    prefs = preferences(None, app_name, None)
    release(app_name)
    if not prefs:
        raise OSError("Could not read macOS network preferences")
    active = entries = None
    try:
        active = current(prefs)
        if not active:
            raise OSError("Could not inspect the active macOS network set")
        entries = services(active)
        if not entries:
            return []
        bad = []
        for index in range(count(entries)):
            service = item(entries, index)
            device = interface(service)
            if device and text(interface_type(device)) == "IEEE80211" and not text(address(device)):
                bad.append(text(service_name(service)) or "Wi-Fi")
        return bad
    finally:
        if entries:
            release(entries)
        if active:
            release(active)
        release(prefs)
