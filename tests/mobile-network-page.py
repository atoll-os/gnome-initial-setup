# mobile-network-page.sh's driver. "setup": gives the ModemManager and NetworkManager mocks (python-dbusmock, on the
# system bus) a modem whose SIM asks for its PIN (1234, three tries) and a gsm connection pinned to that SIM, with
# autoconnect off. Without an argument: finds Initial Setup on the accessibility bus, goes to the mobile network page,
# unlocks the SIM once with a wrong PIN and once with the right one, turns mobile data on and off again, and checks
# that a SIM-PIN2 lock, which a working modem may still report, leaves the switch in place.
# Prints PASS/FAIL lines.
import subprocess
import sys
import time

import dbus

MM, MM_PATH = 'org.freedesktop.ModemManager1', '/org/freedesktop/ModemManager1'
NM, NM_SETTINGS = 'org.freedesktop.NetworkManager', '/org/freedesktop/NetworkManager/Settings'
MOCK = 'org.freedesktop.DBus.Mock'
MODEM_IFACE, SIM_IFACE = MM + '.Modem', MM + '.Sim'
CONN_IFACE = NM + '.Settings.Connection'
SIM_ID = '89000000000000000017'
LOCK_NONE, LOCK_SIM_PIN, LOCK_SIM_PIN2 = 1, 2, 3
STATE_LOCKED, STATE_REGISTERED = 2, 8

fails = 0


def check(name, ok, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + name + (f' ({detail})' if detail else ''), flush=True)
    if not ok:
        fails += 1


def until(fn, secs=20):
    end = time.monotonic() + secs
    while time.monotonic() < end:
        r = fn()
        if r:
            return r
        time.sleep(0.2)
    return None


def setup():
    bus = dbus.SystemBus()
    for name in (MM, NM):
        if not until(lambda: bus.name_has_owner(name)):
            sys.exit(f'setup: {name} is not on the system bus')
    modem_path, sim_path = bus.get_object(MM, MM_PATH).AddSimpleModem(dbus_interface=MOCK)
    modem = bus.get_object(MM, modem_path)
    modem.UpdateProperties(MODEM_IFACE, {
        'UnlockRequired': dbus.UInt32(LOCK_SIM_PIN),
        'UnlockRetries': dbus.Dictionary({dbus.UInt32(LOCK_SIM_PIN): dbus.UInt32(3)}, signature='uu'),
        'State': dbus.Int32(STATE_LOCKED),
    }, dbus_interface=MOCK)
    sim = bus.get_object(MM, sim_path)
    sim.AddProperties(SIM_IFACE, {'SimIdentifier': SIM_ID, 'OperatorIdentifier': '00101'}, dbus_interface=MOCK)
    m = f"objects['{modem_path}']"
    sim.AddMethod(SIM_IFACE, 'SendPin', 's', '', '\n'.join([
        "if args[0] != '1234':",
        f"    left = {m}.Get('{MODEM_IFACE}', 'UnlockRetries')[{LOCK_SIM_PIN}] - 1",
        f"    {m}.UpdateProperties('{MODEM_IFACE}', {{'UnlockRetries': dbus.Dictionary("
        f"{{dbus.UInt32({LOCK_SIM_PIN}): dbus.UInt32(left)}}, signature='uu')}})",
        "    raise dbus.exceptions.DBusException('Incorrect password',"
        f" name='{MM}.Error.MobileEquipment.IncorrectPassword')",
        f"{m}.UpdateProperties('{MODEM_IFACE}', {{'UnlockRequired': dbus.UInt32({LOCK_NONE}),"
        f" 'State': dbus.Int32({STATE_REGISTERED})}})",
    ]), dbus_interface=MOCK)
    conn_path = bus.get_object(NM, NM_SETTINGS).AddConnection({
        'connection': {'id': 'TheOperator', 'uuid': '0f4a8e4e-6a7b-4b9e-9d55-2f1d1c3e8a01', 'type': 'gsm',
                       'autoconnect': False},
        'gsm': {'apn': 'internet', 'sim-id': SIM_ID},
    }, dbus_interface=NM + '.Settings')
    # libnm saves with Update2, which the template does not have. Like NetworkManager it replaces the settings: libnm
    # leaves out what has its default value (autoconnect=true), which the template's Update would merge away.
    bus.get_object(NM, conn_path).AddMethod(CONN_IFACE, 'Update2', 'a{sa{sv}}ua{sv}', 'a{sv}',
                                            "self.settings = args[0]\n"
                                            f"self.EmitSignal('{CONN_IFACE}', 'Updated', '', [])\n"
                                            "ret = dbus.Dictionary({}, signature='sv')", dbus_interface=MOCK)
    print(conn_path)


if len(sys.argv) > 1 and sys.argv[1] == 'setup':
    setup()
    sys.exit(0)

import gi  # noqa: E402
gi.require_version('Atspi', '2.0')
from gi.repository import Atspi  # noqa: E402

bus = dbus.SystemBus()
conn_path = sys.argv[1]


def autoconnect():
    settings = bus.get_object(NM, conn_path).GetSettings(dbus_interface=CONN_IFACE)
    return bool(settings['connection'].get('autoconnect', True))


def modem():
    modems = [p for p in bus.get_object(MM, MM_PATH).GetManagedObjects(
        dbus_interface='org.freedesktop.DBus.ObjectManager')]
    return bus.get_object(MM, modems[0])


def modem_prop(name):
    return modem().Get(MODEM_IFACE, name, dbus_interface='org.freedesktop.DBus.Properties')


def find_app():
    desk = Atspi.get_desktop(0)
    for i in range(desk.get_child_count()):
        a = desk.get_child_at_index(i)
        if a is not None and 'initial' in (a.get_name() or '').lower():
            return a
    return None


def walk(o, out, depth=0):
    if o is None or depth > 60:
        return out
    out.append(o)
    for i in range(o.get_child_count()):
        walk(o.get_child_at_index(i), out, depth + 1)
    return out


def showing(o):
    return o.get_state_set().contains(Atspi.StateType.SHOWING)


def sensitive(o):
    return o.get_state_set().contains(Atspi.StateType.SENSITIVE)


def shown(app):
    return [o for o in walk(app, []) if showing(o)]


def texts(app):
    return [o.get_name() or '' for o in shown(app)]


def has_text(app, part):
    return any(part in t for t in texts(app))


def entries(app):
    """Editable texts with none inside them: an entry row and its text field count once."""
    editable = [o for o in shown(app) if o.get_editable_text_iface() is not None]
    inner = set()
    for o in editable:
        for e in walk(o, [])[1:]:
            if e.get_editable_text_iface() is not None:
                inner.add(id(o))
    return [o for o in editable if id(o) not in inner]


def button(app, name):
    for o in shown(app):
        if o.get_role() == Atspi.Role.BUTTON and o.get_name() == name:
            return o
    return None


def switch(app):
    for o in shown(app):
        if o.get_role() in (Atspi.Role.SWITCH, Atspi.Role.TOGGLE_BUTTON):
            return o
    return None


def checked(o):
    return o.get_state_set().contains(Atspi.StateType.CHECKED)


def click(o):
    """AdwSwitchRow offers no action on the accessibility bus, and GTK takes no focus from it: click the row's middle
    with xdotool, on the Xvfb display, where the window sits at 0,0 without a window manager."""
    r = Atspi.Component.get_extents(o, Atspi.CoordType.WINDOW)
    if r.width <= 0 or r.height <= 0:
        return False
    subprocess.run(['xdotool', 'mousemove', str(r.x + r.width // 2), str(r.y + r.height // 2), 'click', '1'],
                   check=True)
    return True


def type_pin(app, pin):
    for e in entries(app):
        Atspi.EditableText.set_text_contents(e, pin)
    time.sleep(0.5)


app = until(find_app)
if app is None:
    print('FAIL Initial Setup is not on the accessibility bus', flush=True)
    sys.exit(1)
nxt = until(lambda: button(app, 'Next'))
check('a Next button', nxt is not None)
if nxt is None:
    sys.exit(1)
Atspi.Action.do_action(nxt, 0)  # language

check('the mobile network page says the SIM is locked', bool(until(lambda: has_text(app, 'Locked'))))
check('... with three attempts left', has_text(app, '3 attempts left'))
check('... and asks for the PIN in one entry', len(entries(app)) == 1, f'{len(entries(app))} entries')
check('... and no mobile data switch yet', switch(app) is None)
unlock = button(app, 'Unlock')
check('an Unlock button', unlock is not None)
if unlock is None or len(entries(app)) != 1:
    print('shown: ' + repr([t for t in texts(app) if t]), flush=True)
    sys.exit(1)
type_pin(app, '12')
check('two digits do not unlock', not sensitive(unlock))
type_pin(app, '0000')
check('four digits do', sensitive(unlock))
Atspi.Action.do_action(unlock, 0)
check('a wrong PIN says so', bool(until(lambda: has_text(app, 'Wrong PIN'))))
check('... with two attempts left', bool(until(lambda: has_text(app, '2 attempts left'))))
check('... and the SIM stays locked', int(modem_prop('UnlockRequired')) == LOCK_SIM_PIN)

type_pin(app, '1234')
Atspi.Action.do_action(button(app, 'Unlock'), 0)
check('the right PIN unlocks the SIM', bool(until(lambda: int(modem_prop('UnlockRequired')) == LOCK_NONE)))
check('... the page names the operator', bool(until(lambda: has_text(app, 'TheOperator'))))
check('... the PIN entry is gone', bool(until(lambda: len(entries(app)) == 0)))

sw = until(lambda: switch(app))
check('a mobile data switch, off as the connection is', sw is not None and not checked(sw))
check('... and the connection is off', not autoconnect())
if sw is not None:
    check('the switch has a place to click', click(sw))
    check('turning it on sets the connection to autoconnect', bool(until(autoconnect, 10)))
    time.sleep(1)  # not a double click
    click(sw)
    check('the switch is off again', bool(until(lambda: not checked(sw), 5)))
    check('turning it off clears that again', bool(until(lambda: not autoconnect(), 10)))

# a OnePlus 6T's modem, registered and connected, still reports SIM-PIN2 as the lock required
modem().UpdateProperties(MODEM_IFACE, {'UnlockRequired': dbus.UInt32(LOCK_SIM_PIN2)}, dbus_interface=MOCK)
time.sleep(1)
check('with SIM-PIN2 as the lock required the mobile data switch stays', switch(app) is not None)
check('... and no PIN entry shows', len(entries(app)) == 0)

Atspi.Action.do_action(button(app, 'Next'), 0)
check('on to the summary', bool(until(lambda: button(app, 'Next') is None)))
sys.exit(1 if fails else 0)
