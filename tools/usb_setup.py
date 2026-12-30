"""Load a display's setup values over the USB cable (SPEC.md 6.9), so it boots
straight past the setup screen. Flash the firmware first, then from the project folder:
    python tools/usb_setup.py sabrina --dry-run    (reads only, changes nothing)
    python tools/usb_setup.py sabrina

Values come from ~/.config/trailer-display/<name>.conf, one key=value per line:
    name, wifi_ssid, wifi_password, cerbo_address, cerbo_port, gx_username,
    gx_password, vrm_portal_id, vrm_email, vrm_token (or CYD_VRM_TOKEN),
    SwitchBot_Token, SwitchBot_Key, SwitchBot_Sensors (all three optional)
Capitals in a key don't matter. SwitchBot_Sensors is a comma-separated list of the
thermometers to show, in that order, named as in the SwitchBot app; blank shows the
first five on the account.
The file is the whole setup: a blank value is cleared on the board too (a blank
Cerbo address or port means venus.local and 1883). Quotes around a value are
dropped. A line starting with # is a comment; a # inside a value is kept.

Only the setup values in the board's saved storage (NVS, namespace "net") change.
Everything else, such as touch calibration, settings and the setup network's
password, is copied back byte for byte and checked after writing.

Values are never printed. Needs esptool, which comes with PlatformIO.
"""

import argparse
import importlib.util
import os
import re
import stat
import struct
import subprocess
import sys
import tempfile
import time
import zlib
from pathlib import Path

CONF_DIR = Path.home() / ".config" / "trailer-display"
PIO_PYTHON = [Path.home() / ".platformio" / "penv" / p for p in ("bin/python", "Scripts/python.exe")]

# config file key -> NVS key, as in src/net_config.cpp
KEYS = {
    "name": "name",
    "wifi_ssid": "wf_ssid",
    "wifi_password": "wf_pass",
    "cerbo_address": "mq_host",
    "cerbo_port": "mq_port",
    "gx_username": "mq_user",
    "gx_password": "gx_pass",
    "vrm_portal_id": "portal",
    "vrm_email": "vrm_user",
    "vrm_token": "vrm_token",
    "switchbot_token": "sb_token",
    "switchbot_key": "sb_key",
    "switchbot_sensors": "sb_names",
}
SENSORS_MAX, SENSOR_NAME_MAX = 5, 20  # as in src/switchbot.h
ALIASES = {"cyd_vrm_token": "vrm_token"}
# Old hotspot values, and the one-shot "Run setup" flag that would open setup again
STALE = {"hs_ssid", "hs_pass", "setup"}


class SetupError(Exception):
    """A problem to show the user. Messages never contain a config value."""


# --- config file ---------------------------------------------------------

def parse_conf(text):
    """Returns (values by config key, names of ignored keys)."""
    values, ignored = {}, []
    for number, line in enumerate(text.lstrip("\ufeff").splitlines(), 1):
        line = line.strip()
        if not line or line.startswith("#"):
            continue
        key, eq, value = line.partition("=")
        if not eq:
            raise SetupError(f"Line {number} of the config file has no '='.")
        key, value = key.strip(), value.strip()
        if len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'":
            value = value[1:-1]
        known = ALIASES.get(key.lower(), key.lower())
        if known not in KEYS:
            ignored.append(key)
        elif values.get(known) and value and values[known] != value:
            raise SetupError(f"The config file sets {known} twice, with different values.")
        else:
            values[known] = value or values.get(known, "")
    return values, ignored


def check_values(values):
    """Same rules as the setup page (src/setup_portal.cpp). Returns NVS key -> str or int."""
    v = {key: values.get(key, "") for key in KEYS}
    if any("\0" in value for value in v.values()):
        raise SetupError("The config file has a value with a NUL character in it.")
    if not re.fullmatch(r"[A-Za-z0-9 -]{0,20}", v["name"]):
        raise SetupError("name can be up to 20 letters, digits, spaces or dashes.")
    if not v["wifi_ssid"]:
        raise SetupError("wifi_ssid is empty. The display needs a WiFi to join.")
    if len(v["wifi_ssid"].encode()) > 32:
        raise SetupError("wifi_ssid can be at most 32 bytes.")
    if v["wifi_password"] and not 8 <= len(v["wifi_password"].encode()) <= 64:
        raise SetupError("wifi_password must be 8 to 64 characters, or empty for an open network.")
    port = v["cerbo_port"] or "1883"
    if not re.fullmatch(r"[0-9]{1,5}", port) or not 1 <= int(port) <= 65535:
        raise SetupError("cerbo_port must be a number between 1 and 65535.")
    if re.fullmatch(r"venus-[^.]+", v["cerbo_address"], re.I):
        raise SetupError("cerbo_address looks like the Cerbo's own WiFi name. Use venus.local, or leave it blank.")
    v["cerbo_address"] = v["cerbo_address"] or "venus.local"
    v["vrm_portal_id"] = v["vrm_portal_id"].lower()
    v["vrm_token"] = v["vrm_token"].removeprefix("Token ").strip()
    for key in ("switchbot_token", "switchbot_key"):
        if not re.fullmatch(r"[!-~]*", v[key]):
            raise SetupError(f"{key} has a space or a character a key can't have. Copy it again.")
    if bool(v["switchbot_token"]) != bool(v["switchbot_key"]):
        raise SetupError("SwitchBot needs both the token and the key. Fill in both, or leave both blank.")
    names = [name.strip() for name in v["switchbot_sensors"].split(",") if name.strip()]
    if len(names) > SENSORS_MAX:
        raise SetupError(f"switchbot_sensors can list at most {SENSORS_MAX} sensors.")
    if any(len(name.encode()) > SENSOR_NAME_MAX for name in names):
        raise SetupError(f"switchbot_sensors has a name longer than {SENSOR_NAME_MAX} characters. "
                         "Shorten it in the SwitchBot app and here.")
    v["switchbot_sensors"] = ",".join(names)
    for key, value in v.items():
        if len(value.encode()) > 1000:
            raise SetupError(f"{key} is too long.")
    out = {KEYS[key]: value for key, value in v.items()}
    out["mq_port"] = int(port)
    return out


def load_conf(name):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", name):
        raise SetupError("Give just the config's name, such as: sabrina")
    path = CONF_DIR / f"{name}.conf"
    try:
        mode = path.stat().st_mode
        if os.name == "posix" and mode & (stat.S_IRWXG | stat.S_IRWXO):
            raise SetupError(f"Other users can read {path}. Run: chmod 600 {path}")
        text = path.read_text(encoding="utf-8")
    except FileNotFoundError:
        raise SetupError(f"There is no {path}") from None
    except UnicodeDecodeError:
        raise SetupError(f"{path} is not a UTF-8 text file.") from None
    return parse_conf(text)


# --- NVS partition format (ESP-IDF, version 2) ---------------------------

PAGE, ENTRY, ENTRIES = 4096, 32, 126
EMPTY_STATE, ACTIVE, FULL, FREEING = 0xFFFFFFFF, 0xFFFFFFFE, 0xFFFFFFFC, 0xFFFFFFF8
U8, U16, STRING, BLOB_V1, BLOB_DATA = 0x01, 0x02, 0x21, 0x41, 0x42


def crc(data):
    return zlib.crc32(data, 0xFFFFFFFF)


class Item:
    """One stored value: its raw bytes, copied as they are, plus what's needed to find it."""

    def __init__(self, raw):
        self.raw = bytes(raw)
        self.ns, self.type, self.span, self.chunk = self.raw[:4]
        self.key = self.raw[8:24].split(b"\0")[0].decode("ascii", "replace")

    @property
    def id(self):
        return self.ns, self.key, self.type, self.chunk

    @property
    def payload(self):
        size = struct.unpack_from("<H", self.raw, 24)[0]
        return self.raw[ENTRY:ENTRY + size]

    def check(self):
        ok = struct.unpack_from("<I", self.raw, 4)[0] == crc(self.raw[:4] + self.raw[8:32])
        if ok and self.type in (STRING, BLOB_V1, BLOB_DATA):
            ok = struct.unpack_from("<I", self.raw, 28)[0] == crc(self.payload)
        if not ok:
            raise SetupError("The board's saved storage has a damaged entry. Nothing was changed.")


def make_item(ns, kind, key, data, payload=b""):
    span = 1 + (len(payload) + ENTRY - 1) // ENTRY
    head = bytes([ns, kind, span, 0xFF])
    body = key.encode().ljust(16, b"\0") + data.ljust(8, b"\xff")
    return Item(head + struct.pack("<I", crc(head + body)) + body + payload.ljust((span - 1) * ENTRY, b"\xff"))


def make_value(ns, key, value):
    if isinstance(value, int):
        return make_item(ns, U16, key, struct.pack("<H", value))
    payload = value.encode() + b"\0"
    return make_item(ns, STRING, key, struct.pack("<HHI", len(payload), 0xFFFF, crc(payload)), payload)


def parse_nvs(image):
    """The live items of an NVS partition, oldest first."""
    pages = []
    for start in range(0, len(image), PAGE):
        page = image[start:start + PAGE]
        state, seq = struct.unpack_from("<II", page)
        if state == EMPTY_STATE:
            continue
        if state not in (ACTIVE, FULL, FREEING) or page[8] != 0xFE \
                or struct.unpack_from("<I", page, 28)[0] != crc(page[4:28]):
            raise SetupError("The board's saved storage isn't in a format this tool knows. Nothing was changed.")
        pages.append((seq, page))
    items = {}
    for _, page in sorted(pages, key=lambda p: p[0]):
        i = 0
        while i < ENTRIES:
            if page[32 + i // 4] >> (i % 4 * 2) & 3 != 2:  # 2 = written, 3 = empty, 0 = erased
                i += 1
                continue
            start = 64 + i * ENTRY
            span = page[start + 2]
            if not 1 <= span <= ENTRIES - i:
                raise SetupError("The board's saved storage has a damaged entry. Nothing was changed.")
            item = Item(page[start:start + span * ENTRY])
            item.check()
            items.pop(item.id, None)  # after a power cut both copies can exist; the newer wins
            items[item.id] = item
            i += span
    return list(items.values())


def build_nvs(items, size):
    pages, current, used = [], [], 0
    for item in items:
        if used + item.span > ENTRIES:
            pages.append(current)
            current, used = [], 0
        current.append(item)
        used += item.span
    pages.append(current)
    if len(pages) > size // PAGE - 1:  # NVS needs one page free
        raise SetupError("The setup values don't fit in the board's saved storage. Nothing was changed.")
    out = b""
    for seq, page_items in enumerate(pages):
        head = struct.pack("<I", seq) + b"\xfe" + b"\xff" * 19
        state = ACTIVE if seq == len(pages) - 1 else FULL
        body = b"".join(item.raw for item in page_items)
        bitmap = bytearray(b"\xff" * 32)
        for i in range(len(body) // ENTRY):
            bitmap[i // 4] &= ~(1 << (i % 4 * 2)) & 0xFF
        out += (struct.pack("<I", state) + head + struct.pack("<I", crc(head)) + bitmap + body).ljust(PAGE, b"\xff")
    return out.ljust(size, b"\xff")


def namespaces(items):
    return {item.key: item.raw[24] for item in items if item.ns == 0}


def merge(items, values):
    """Items with the setup values replaced. Every other item is the same object."""
    known = namespaces(items)
    ns, added = known.get("net"), []
    if ns is None:
        ns = next(i for i in range(1, 255) if i not in known.values())
        added.append(make_item(0, U8, "net", bytes([ns])))
    replaced = set(values) | STALE
    kept = [item for item in items if not (item.ns == ns and item.key in replaced)]
    return kept + added + [make_value(ns, key, value) for key, value in values.items()]


def saved_name(items):
    ns = namespaces(items).get("net")
    for item in items:
        if item.ns == ns and item.key == "name" and item.type == STRING:
            return item.payload.rstrip(b"\0").decode("utf-8", "replace")
    return ""


def saved_values(items):
    """The board's setup values, in the form check_values returns."""
    ns, found = namespaces(items).get("net"), {}
    for item in items:
        if item.ns == ns and item.key in KEYS.values():
            if item.type == STRING:
                found[item.key] = item.payload.rstrip(b"\0").decode("utf-8", "replace")
            elif item.type == U16:
                found[item.key] = struct.unpack_from("<H", item.raw, 24)[0]
    defaults = {"mq_host": "venus.local", "mq_port": 1883}
    return {key: found.get(key) or defaults.get(key, "") for key in KEYS.values()}


def has_calibration(items):
    ns = namespaces(items).get("touch")
    return ns is not None and {"m", "v"} <= {item.key for item in items if item.ns == ns}


def find_nvs(table):
    """(offset, size) of the nvs partition in a partition table."""
    for start in range(0, len(table) - 31, 32):
        magic, kind, subtype, offset, size = struct.unpack_from("<HBBII", table, start)
        if magic != 0x50AA:
            break
        if (kind, subtype) == (1, 2) and size % PAGE == 0 and size >= 3 * PAGE:
            return offset, size
    raise SetupError("The board has no firmware on it yet. Flash it first, then run this again.")


# --- board ---------------------------------------------------------------

def esptool_python():
    if importlib.util.find_spec("esptool"):
        return sys.executable
    for python in PIO_PYTHON:
        if python.exists():
            return str(python)
    raise SetupError("esptool not found. Install PlatformIO, or run: pip install esptool")


def list_ports(python):
    code = "from serial.tools import list_ports as l\nfor p in l.comports():\n if p.vid: print(p.device)"
    return subprocess.run([python, "-c", code], capture_output=True, text=True).stdout.split()


class UsbError(SetupError):
    """Talking to the board failed, even after trying again."""


# Data garbled or lost on the way, which trying again usually gets past. Not a missing or silent board.
GLITCH = re.compile(r"received message is invalid|packet|stopped|corrupt|checksum|serial noise|timed out|"
                    r"digest|MD5|Failed to (enter|leave|write|read)", re.I)


class Board:
    def __init__(self, port, folder):
        self.python, self.folder = esptool_python(), Path(folder)
        self.port = port or self.find_port()
        self.mac, self.chip = "?", "?"

    def find_port(self):
        ports = list_ports(self.python)
        if len(ports) != 1:
            found = ", ".join(ports) or "none"
            raise SetupError(f"Expected one USB serial port, found: {found}. Plug in one board, or give --port.")
        return ports[0]

    def esptool(self, *args, after="no-reset"):
        command = [self.python, "-m", "esptool", "--port", self.port, "--baud", "115200", "--after", after]
        for attempt in range(3):  # every command here is safe to repeat
            done = subprocess.run([*command, *map(str, args)], capture_output=True, text=True)
            if not done.returncode:
                break
            lines = re.sub(r"\x1b\[[0-9;]*m", "", done.stdout + done.stderr).split("\n")
            lines = [line.strip() for line in lines if line.strip()]
            error = lines[-1] if lines else "failed"
            if attempt == 2 or not GLITCH.search(error):
                raise UsbError(f"The USB connection to the display failed. (esptool: {error})")
            time.sleep(1)
        found = re.search(r"MAC:\s*([0-9a-fA-F:]{17})", done.stdout)
        if found:
            self.mac = found[1]
        found = re.search(r"Chip type:\s*(ESP32(?:-[A-Z]\d+(?![\dA-Z]))?)", done.stdout)
        if found:
            self.chip = found[1]  # the family: ESP32 for a CYD's ESP32-D0WD-V3, or ESP32-S3

    def read(self, offset, size):
        path = self.folder / "read.bin"
        self.esptool("read-flash", hex(offset), hex(size), path)
        data = path.read_bytes()
        path.unlink()
        if len(data) != size:
            raise SetupError("The board sent back less than expected. Nothing was changed.")
        return data

    def write(self, offset, data):
        path = self.folder / "write.bin"
        path.write_bytes(data)
        self.esptool("write-flash", hex(offset), path)
        path.unlink()

    def restart(self):
        self.esptool("read-mac", after="hard-reset")


def save_backup(path, data):
    path.unlink(missing_ok=True)
    fd = os.open(path, os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
    with os.fdopen(fd, "wb") as f:
        f.write(data)


def update_board(board, values, dry_run=False, confirm=input, backup_dir=None):
    offset, size = find_nvs(board.read(0x8000, 0xC00))
    before = board.read(offset, size)
    items = parse_nvs(before)
    image = build_nvs(merge(items, values), size)
    print(f"Board {board.mac} on {board.port}, now named: {saved_name(items) or '(not named)'}")
    print("Touch calibration: " + ("saved, will be kept" if has_calibration(items)
                                   else "none saved, the display will ask for it"))
    if dry_run:
        print("Dry run: nothing was changed.")
        return False
    if confirm(f"Set this board up as {values['name'] or '(not named)'}? [y/N] ").strip().lower() not in ("y", "yes"):
        print("Nothing was changed.")
        return False
    backup = (backup_dir or CONF_DIR) / f"backup-{board.mac.replace(':', '')}.bin"
    save_backup(backup, before)
    try:
        board.write(offset, image)
        if board.read(offset, size) != image:
            raise SetupError("What the board saved doesn't match what was sent.")
    except (SetupError, KeyboardInterrupt) as e:
        raise SetupError(f"{e or 'Interrupted.'}\nThe board's old storage, calibration included, is in {backup}\n"
                         f"(it holds passwords). To put it back:\n  \"{board.python}\" -m esptool --port {board.port} "
                         f"write-flash {offset:#x} \"{backup}\"") from None
    backup.unlink()
    print("Written and checked. The display is restarting.")
    return True


def main():
    parser = argparse.ArgumentParser(description="Load a display's setup values over USB.")
    parser.add_argument("name", help="config to use: ~/.config/trailer-display/<name>.conf")
    parser.add_argument("--port", help="serial port, needed only with more than one plugged in")
    parser.add_argument("--dry-run", action="store_true", help="read and check everything, change nothing")
    args = parser.parse_args()
    try:
        raw, ignored = load_conf(args.name)
        values = check_values(raw)
        print("Config: " + ", ".join(f"{key} {'set' if raw.get(key) else 'blank'}" for key in KEYS))
        if ignored:
            print("Ignored in the config: " + ", ".join(ignored))
        if not (values["portal"] and values["vrm_user"] and values["vrm_token"]):
            print("Note: without the VRM portal ID, email and token there's no cloud fallback.")
        with tempfile.TemporaryDirectory() as folder:  # readable only by you
            board = Board(args.port, folder)
            try:
                update_board(board, values, args.dry_run)
            finally:
                board.restart()
    except SetupError as e:
        sys.exit(f"Error: {e}")
    except KeyboardInterrupt:
        sys.exit("\nStopped.")


if __name__ == "__main__":
    main()
