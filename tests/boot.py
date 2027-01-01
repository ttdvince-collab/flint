"""Boots flint.iso in QEMU with a FLINT disk and uses it with the keyboard and mouse, saving pictures.

boot.py flint.iso out-folder                     uses the desktop, App Maker, the browser and the lock screen
boot.py flint.iso out-folder setup               only looks at the first setup screens
boot.py old.iso out-folder flint-update.tar      starts an older flint that has downloaded an update

Needs qemu-system-x86_64, mkfs.vfat and mtools.
"""

import hashlib
import json
import os
import shutil
import socket
import subprocess
import sys
import time

iso, out = sys.argv[1], sys.argv[2]
mode = sys.argv[3] if len(sys.argv) > 3 else "tour"
shots = out + "/shots"
shutil.rmtree(out, ignore_errors=True)
os.makedirs(shots)
disk, serial, control = out + "/disk.img", shots + "/serial.txt", out + "/qmp"

# A made-up staff account that is already signed in, so no real vinbid password is needed.
salt = bytes(range(16))
digest = hashlib.sha256(salt + b"test").digest()
for _ in range(1999):
    digest = hashlib.sha256(digest + salt).digest()
with open(out + "/accounts.cfg", "w") as f:
    f.write(f"tester\t{salt.hex()}\t{digest.hex()}\t\t1000\ttester@vinbid.store\n")
with open(out + "/settings.cfg", "w") as f:
    f.write("signed_in\ttester@vinbid.store\n")
subprocess.run(["truncate", "-s", "64M", disk], check=True)
subprocess.run(["mkfs.vfat", "-F", "32", "-n", "FLINT", disk], check=True, stdout=subprocess.DEVNULL)
if mode != "setup":
    subprocess.run(["mcopy", "-i", disk, out + "/accounts.cfg", out + "/settings.cfg", "::"], check=True)
if mode not in ("setup", "tour"):
    subprocess.run(["mcopy", "-i", disk, mode, "::update.tar"], check=True)

qemu = subprocess.Popen(["qemu-system-x86_64", "-M", "q35", "-m", "512M", "-accel", "kvm", "-accel", "tcg",
                         "-nic", "user,model=e1000", "-cdrom", iso, "-boot", "d", "-display", "none",
                         "-drive", f"file={disk},if=none,id=d0,format=raw", "-device", "ide-hd,drive=d0,bus=ide.1",
                         "-serial", "file:" + serial, "-qmp", f"unix:{control},server=on,wait=off"])
for _ in range(50):
    try:
        link = socket.socket(socket.AF_UNIX)
        link.connect(control)
        break
    except OSError:
        time.sleep(0.2)
stream = link.makefile("rw")
stream.readline()


def ask(command, **arguments):
    stream.write(json.dumps({"execute": command, "arguments": arguments}) + "\n")
    stream.flush()
    while True:
        reply = json.loads(stream.readline())
        if "error" in reply:
            raise RuntimeError(reply["error"])
        if "return" in reply:
            return reply["return"]


def log():
    with open(serial, errors="replace") as f:
        return f.read()


def check(good, what):
    print(("ok   " if good else "FAIL ") + what, flush=True)
    if not good:
        failures.append(what)


def shot(name):
    path = os.path.abspath(f"{shots}/{name}.png")
    ask("screendump", filename=path, format="png")
    with open(path, "rb") as f:
        header = f.read(24)
    return int.from_bytes(header[16:20], "big"), int.from_bytes(header[20:24], "big")


def move(dx, dy):
    while dx or dy:
        x, y = max(-100, min(100, dx)), max(-100, min(100, dy))
        ask("input-send-event", events=[{"type": "rel", "data": {"axis": "x", "value": x}},
                                        {"type": "rel", "data": {"axis": "y", "value": y}}])
        dx, dy = dx - x, dy - y
        time.sleep(0.03)


def click(x, y):
    move(-3000, -3000)
    move(x, y)
    time.sleep(0.2)
    for down in True, False:
        ask("input-send-event", events=[{"type": "btn", "data": {"button": "left", "down": down}}])
        time.sleep(0.15)
    time.sleep(0.5)


KEYS = {" ": "spc", ".": "dot", "-": "minus", "/": "slash", "\n": "ret"}


def type_text(text):
    for c in text:
        ask("send-key", keys=[{"type": "qcode", "data": KEYS.get(c, c)}])
        time.sleep(0.15)


def wait_boot(count):
    for _ in range(90):
        if log().count("proc: started desktop") >= count:
            time.sleep(12)
            return True
        time.sleep(1)
    return False


def start_menu(apps=0):
    """Opens the start menu. Every open app makes the taskbar wider."""
    click((W - (7 + apps) * 46) // 2 + 23, H - 24)


def power_item(index, apps=0):
    start_menu(apps)
    click((W - 372) // 2 + 18 + index * 68 + 32, H - 48 - 10 - 44 + 14)


def tour():
    start_menu()
    shot("02-start-menu")
    top = H - 48 - 414 - 10
    click((W - 372) // 2 + 18 + 56, top + 46 + 2 * 84 + 30)
    time.sleep(2)
    shot("03-app-maker")
    width = min(W - 60, 860)
    left, bar = (W - width) // 2, 14 + 32 + 25
    room = width - 256
    click(left + 12 + (room - 80) * 3 // 5 + 40, bar)
    type_text("tester")
    click(left + width - 128, bar)
    time.sleep(2)
    shot("04-saved")
    click(left + width - 50, bar)
    time.sleep(3)
    shot("05-installer")
    button = (W - 440) // 2 + 26 + 361, 38 + 32 + 291
    click(*button)
    time.sleep(3)
    shot("06-installed")
    click(*button)
    time.sleep(3)
    shot("07-made-app")

    start_menu(2)
    click((W - 372) // 2 + 18 + 112 + 56, top + 46 + 30)
    time.sleep(2)
    type_text("web -r example.com\n")
    time.sleep(12)
    type_text("ls\n")
    time.sleep(2)
    shot("08-terminal")
    type_text("browser example.com\n")
    time.sleep(20)
    shot("09-browser")

    power_item(3, 3)
    check(wait_boot(2), "restarts from the menu")
    shot("10-still-signed-in")
    power_item(0)
    time.sleep(2)
    shot("11-locked")
    click(W - 2 * 108 - 12 + 48, H - 50 + 15)
    check(wait_boot(3), "restarts from the lock screen")
    shot("12-asks-for-password")
    type_text("test\n")
    time.sleep(4)
    shot("13-password-works")


def look_at_setup():
    shot("01-hello")
    for name in "02-network", "03-install", "04-time-zone", "05-sign-in":
        type_text("\n")
        time.sleep(2)
        shot(name)


def look_at_update():
    """Only the updated desktop knows how to stay signed in, so getting past the login screen proves it runs."""
    shot("01-updated")
    start_menu()
    shot("02-start-menu")
    click((W - 372) // 2 + 18 + 112 + 56, H - 48 - 414 - 10 + 46 + 30)
    time.sleep(2)
    type_text("fetch\n")
    time.sleep(3)
    shot("03-version")


failures = []
ask("qmp_capabilities")
try:
    check(wait_boot(1), "flint starts")
    W, H = shot("01-start")
    print(f"screen {W}x{H}")
    {"tour": tour, "setup": look_at_setup}.get(mode, look_at_update)()
except Exception as error:
    check(False, f"stopped early: {error!r}")
finally:
    qemu.terminate()
    qemu.wait()

text = log()
print(text[-6000:])
check("\npanic: " not in text, "no kernel panic")
check("safe mode" not in text, "no start fell back to safe mode")
if mode != "tour":
    sys.exit(bool(failures))
files = subprocess.run(["mdir", "-b", "-i", disk, "::"], capture_output=True, text=True).stdout.lower()
print(files)
check("counter.fli" in files, "App Maker saved a .fli on the disk")
check("counter.app" in files, "the installer installed it")
settings = subprocess.run(["mtype", "-i", disk, "::settings.cfg"], capture_output=True, text=True).stdout
check("signed_in\ttester@vinbid.store" in settings, "logging in again is remembered")
sys.exit(bool(failures))
