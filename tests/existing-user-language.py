# existing-user-language.sh's driver: "change" picks Deutsch on the language page, goes on to the summary and logs out
# from there; "keep" goes on in the session's English and starts. Prints PASS/FAIL lines; the shell script checks what
# reached the session manager.
import subprocess
import sys
import time

import gi
gi.require_version('Atspi', '2.0')
from gi.repository import Atspi  # noqa: E402

fails = 0
case = sys.argv[1]
# the Log Out button's name in English, and in German where the build's catalogues are installed
LOGOUT = ('Log Out Now', 'Jetzt abmelden')
NEXT = ('Next', 'Weiter')
# the start button is "Start Using NAME", in German "NAME starten" (_Start Using %s, %s _starten)


def check(name, ok, detail=''):
    global fails
    print(('PASS ' if ok else 'FAIL ') + f'{case}: {name}' + (f' ({detail})' if detail else ''), flush=True)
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


def named(app, names, role=None):
    for o in walk(app, []):
        if (role is None or o.get_role() == role) and o.get_name() in names and showing(o):
            return o
    return None


def click(o):
    """A language row offers no action on the accessibility bus: click its middle with xdotool, on the Xvfb display,
    where the window sits at 0,0 without a window manager."""
    r = Atspi.Component.get_extents(o, Atspi.CoordType.WINDOW)
    subprocess.run(['xdotool', 'mousemove', str(r.x + r.width // 2), str(r.y + r.height // 2), 'click', '1'],
                   check=True)


app = until(find_app)
if app is None:
    print(f'FAIL {case}: Initial Setup is not on the accessibility bus', flush=True)
    sys.exit(1)
nxt = until(lambda: named(app, NEXT, Atspi.Role.BUTTON))
check('a Next button on the language page', nxt is not None)
if nxt is None:
    sys.exit(1)
if case == 'change':
    row = until(lambda: named(app, ('Deutsch',)))
    check('Deutsch among the languages', row is not None)
    if row is None:
        sys.exit(1)
    click(row)
    time.sleep(1.5)
    nxt = until(lambda: named(app, NEXT, Atspi.Role.BUTTON))
Atspi.Action.do_action(nxt, 0)
start = until(lambda: [o for o in walk(app, []) if o.get_role() == Atspi.Role.BUTTON and showing(o) and
                       ((o.get_name() or '').startswith('Start Using') or (o.get_name() or '').endswith(' starten'))
                       and sensitive(o)])
check('the summary, its start button ready', bool(start))
if not start:
    sys.exit(1)
logout = named(app, LOGOUT, Atspi.Role.BUTTON)
words = ' '.join(o.get_name() or '' for o in walk(app, []) if showing(o)) + ' ' + \
    ' '.join(o.get_description() or '' for o in walk(app, []) if showing(o))
if case == 'change':
    check('a Log Out button', logout is not None and sensitive(logout))
    check('the summary says when the new language comes',
          'next login' in words or 'nächsten Anmeldung' in words, words[-200:])
    if logout is not None:
        Atspi.Action.do_action(logout, 0)
else:
    check('no Log Out button', logout is None)
    check('nothing said about a new language', 'next login' not in words and 'nächsten Anmeldung' not in words)
    Atspi.Action.do_action(start[0], 0)
time.sleep(1)
sys.exit(1 if fails else 0)
