# existing-user-password.sh's driver: finds Initial Setup on the accessibility bus, types into the password page's two
# entries and goes on to the summary, which saves the pages. Prints PASS/FAIL lines; the shell script checks the rest.
import sys
import time

import gi
gi.require_version('Atspi', '2.0')
from gi.repository import Atspi  # noqa: E402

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


def entries(app):
    return [o for o in walk(app, []) if o.get_role() == Atspi.Role.PASSWORD_TEXT and showing(o)]


def button(app, name):
    for o in walk(app, []):
        if o.get_role() == Atspi.Role.BUTTON and o.get_name() == name and showing(o):
            return o
    return None


def sensitive(o):
    return o.get_state_set().contains(Atspi.StateType.SENSITIVE)


def type_both(app, text):
    for e in entries(app):
        Atspi.EditableText.set_text_contents(e, text)
    time.sleep(1.2)  # the page validates 600 ms after the last change


app = until(find_app)
if app is None:
    desk = Atspi.get_desktop(0)
    names = [desk.get_child_at_index(i).get_name() for i in range(desk.get_child_count())]
    print(f'FAIL Initial Setup is not on the accessibility bus (there: {names})', flush=True)
    sys.exit(1)
nxt = until(lambda: button(app, 'Next'))
check('a Next button', nxt is not None)
if nxt is None:
    sys.exit(1)
Atspi.Action.do_action(nxt, 0)  # language
pw = until(lambda: len(entries(app)) == 2 and entries(app))
check('the password page shows two password entries', bool(pw), f'{len(entries(app))} showing')
if not pw:
    sys.exit(1)
nxt = button(app, 'Next')
check('Next waits for a password', not sensitive(nxt))
type_both(app, '258')
check('three digits are too short', not sensitive(nxt))
type_both(app, '2580')
check('four digits will do', sensitive(nxt))
Atspi.Action.do_action(nxt, 0)
done = until(lambda: button(app, 'Next') is None and len(entries(app)) == 0)
check('on to the summary', bool(done))
time.sleep(2)
sys.exit(1 if fails else 0)
