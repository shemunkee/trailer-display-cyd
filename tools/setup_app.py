"""Display Setup: plug in a display, pick or make its config, set it up over USB (SPEC.md 6.9).
Double-click "tools/Display Setup.command", or from the project folder:
    python tools/setup_app.py

Opens a page in your browser, served only to this computer. Details are saved in
~/.config/trailer-display/<name>.conf, readable only by you. The page shows them
in full, passwords and tokens included. "Test VRM login" sends the token to
Victron's own server, and "Test SwitchBot" the token and a signature made with the
key to SwitchBot's, only when you press them. Otherwise a config goes from its
file to the plugged-in display and nowhere else. The app also asks GitHub for the
latest release's version number, and sends nothing with that.

Installing the display software builds it from this project with PlatformIO, which
may download build tools. The Windows download, or --release, instead downloads the
latest release and checks its signature. Neither is ever given the config.
"""

import base64
import getpass
import hashlib
import hmac
import inspect
import json
import os
import re
import secrets
import shutil
import socketserver
import subprocess
import sys
import tempfile
import threading
import time
import urllib.error
import urllib.request
import webbrowser
from concurrent.futures import ThreadPoolExecutor
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import usb_setup as usb

ROOT = Path(sys._MEIPASS) if usb.FROZEN else Path(__file__).resolve().parent.parent
PAGE = ROOT / "tools" / "setup_app.html"
FROM_RELEASE = usb.FROZEN or "--release" in sys.argv
# Displays the app can set up (SPEC.md 2.1). The chip tells them apart; the CYD's two screen types
# need its running software to ask the screen. A new board type gets a row here; id is its PlatformIO env.
MODELS = [
    {"id": "cyd_ili9341", "chip": "ESP32", "label": 'CYD 2.8" with the ILI9341 screen (most common)'},
    {"id": "cyd_st7789", "chip": "ESP32", "label": 'CYD 2.8" with the ST7789 screen'},
]
# What to call a plugged-in display. An ESP32-S3 is the 4.3B's chip, but other boards use it too, so the page says "looks like".
CHIPS = {"ESP32": 'CYD 2.8"', "ESP32-S3": 'Waveshare 4.3B'}
PROGRAM = "Display-Setup-Windows.exe"  # as .github/workflows/display-setup.yml names it
VRM_API = "https://vrmapi.victronenergy.com/v2"


# --- saved details -------------------------------------------------------

def conf_path(profile):
    if not re.fullmatch(r"[A-Za-z0-9_-]+", profile or ""):
        raise usb.SetupError("That isn't a saved display's name.")
    return usb.CONF_DIR / f"{profile}.conf"


def list_displays():
    out = []
    for path in sorted(usb.CONF_DIR.glob("*.conf")):
        try:
            values, _ = usb.load_conf(path.stem)
        except usb.SetupError as e:
            out.append({"profile": path.stem, "error": str(e)})
            continue
        out.append({"profile": path.stem, "values": {k: values.get(k, "") for k in usb.KEYS}})
    return out


def matching(saved):
    """The saved configs that hold exactly what's on the display."""
    out = []
    for path in sorted(usb.CONF_DIR.glob("*.conf")) if saved else []:
        try:
            if usb.check_values(usb.load_conf(path.stem)[0]) == saved:
                out.append(path.stem)
        except usb.SetupError:
            pass  # the list shows what's wrong with it
    return out


def quote(value):
    if len(value.splitlines()) > 1 or "\0" in value or value.endswith(("\n", "\r")):
        raise usb.SetupError("A value has a line break in it. Paste it again without one.")
    wrapped = len(value) >= 2 and value[0] == value[-1] and value[0] in "\"'"
    return f'"{value}"' if value != value.strip() or wrapped else value


def conf_text(old, values):
    """The old file with new values. Comments, other keys and key spellings stay."""
    lines, done = [], set()
    for line in old.splitlines():
        key = line.partition("=")[0].strip()
        known = usb.ALIASES.get(key.lower(), key.lower())
        if line.lstrip().startswith("#") or "=" not in line or known not in usb.KEYS:
            lines.append(line)
        elif known not in done:
            done.add(known)
            lines.append(f"{key}={quote(values[known])}")
    lines += [f"{key}={quote(values[key])}" for key in usb.KEYS if key not in done]
    return "\n".join(lines) + "\n"


def write_private(path, text):
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    fd, temp = tempfile.mkstemp(dir=path.parent, prefix=".saving-")  # made readable only by you
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(temp, path)
    except BaseException:
        Path(temp).unlink(missing_ok=True)
        raise


def save_display(profile, form):
    """Saves the form, blanks included, and returns the profile."""
    form = {k: str(form.get(k) or "") for k in usb.KEYS}
    values = {k: v if k in ("wifi_password", "gx_password") else v.strip() for k, v in form.items()}
    values["vrm_token"] = values["vrm_token"].strip().removeprefix("Token ").strip()
    if profile:
        path = conf_path(profile)
        usb.load_conf(profile)  # refuses a missing or shared file
        old = path.read_text(encoding="utf-8")
    else:
        if not values["name"]:
            raise usb.SetupError("Give the display a name first.")
        usb.check_values(values)
        profile, old = re.sub(r"[ -]+", "-", values["name"].lower()).strip("-"), ""
        path = conf_path(profile)
        if path.exists():
            raise usb.SetupError(f"There's already a saved display called {profile}. Choose it from the list.")
    usb.check_values(values)
    write_private(path, conf_text(old, values))
    return profile


def import_config(filename, text):
    """Saves a config picked in the browser into the config folder, readable only by you. The original stays as it is."""
    if len(text) > 16 * 1024:
        raise usb.SetupError("That file is too big to be a display's config.")
    if "\ufffd" in text or "\0" in text:  # how the browser shows bytes that aren't text
        raise usb.SetupError("That isn't a text file, so it can't be a display's config.")
    text = "\n".join(text.splitlines()) + "\n"
    if "wifi_ssid" not in usb.parse_conf(text)[0]:
        raise usb.SetupError("That doesn't look like a display's config. It needs a wifi_ssid line.")
    base = re.sub(r"[^A-Za-z0-9_-]+", "-", Path(filename).stem).strip("-") or "display"
    profile, number = base, 1
    while (path := conf_path(profile)).exists():
        if path.read_text(encoding="utf-8").splitlines() == text.splitlines():
            return profile  # already here
        number += 1
        profile = f"{base}-{number}"
    write_private(path, text)
    return profile


# --- VRM -----------------------------------------------------------------

def vrm_get(path, token):
    request = urllib.request.Request(VRM_API + path, headers={"X-Authorization": f"Token {token}",
                                                              "User-Agent": "display-setup"})
    with urllib.request.urlopen(request, timeout=15) as reply:
        return json.load(reply)


def test_vrm(profile, get=vrm_get):
    v = usb.check_values(usb.load_conf(profile)[0])
    if not (v["portal"] and v["vrm_user"] and v["vrm_token"]):
        raise usb.SetupError("Fill in the VRM portal ID, email and token first.")
    try:
        user = get("/users/me", v["vrm_token"])["user"]
        if str(user.get("email", "")).lower() != v["vrm_user"].lower():
            raise usb.SetupError("The token works, but it belongs to a different VRM user than this email.")
        sites = get(f"/users/{int(user['id'])}/installations", v["vrm_token"])["records"]
    except urllib.error.HTTPError as e:
        if e.code in (401, 403):
            raise usb.SetupError("VRM didn't accept the token. Make a new one and paste it in.") from None
        raise usb.SetupError(f"VRM answered with an error ({e.code}). Try again later.") from None
    except (OSError, ValueError, KeyError, TypeError):
        raise usb.SetupError("Couldn't check with VRM. Is this computer online?") from None
    if not any(str(s.get("identifier", "")).lower() == v["portal"] for s in sites):
        raise usb.SetupError("The login works, but this VRM user can't see an installation with that portal ID.")
    return "VRM login works, and it can see this installation."


# --- SwitchBot -----------------------------------------------------------

def switchbot_get(token, key):
    """The account's device list, asked for the way the display does (src/switchbot.cpp)."""
    now, nonce = str(int(time.time() * 1000)), secrets.token_hex(16)
    sign = base64.b64encode(hmac.new(key.encode(), (token + now + nonce).encode(), hashlib.sha256).digest()).decode()
    request = urllib.request.Request("https://api.switch-bot.com/v1.1/devices", headers={
        "Authorization": token, "sign": sign, "t": now, "nonce": nonce, "User-Agent": "display-setup"})
    with urllib.request.urlopen(request, timeout=15) as reply:
        return json.load(reply)


def test_switchbot(profile, get=switchbot_get):
    v = usb.check_values(usb.load_conf(profile)[0])
    if not v["sb_token"]:
        raise usb.SetupError("Fill in the SwitchBot token and key first.")
    refused = "SwitchBot didn't accept the token and key. Copy both again, and check that this computer's clock is right."
    try:
        answer = get(v["sb_token"], v["sb_key"])
        if answer["statusCode"] == 401:
            raise usb.SetupError(refused)
        if answer["statusCode"] != 100:
            raise usb.SetupError(f"SwitchBot answered with an error ({int(answer['statusCode'])}). Try again later.")
        kinds = [str(device.get("deviceType", "")) for device in answer["body"]["deviceList"]]
    except urllib.error.HTTPError as e:
        raise usb.SetupError(refused if e.code in (401, 403) else
                             f"SwitchBot answered with an error ({e.code}). Try again later.") from None
    except (OSError, ValueError, KeyError, TypeError, AttributeError):
        raise usb.SetupError("Couldn't check with SwitchBot. Is this computer online?") from None
    count = sum("Meter" in kind or "IOSensor" in kind for kind in kinds)
    if not count:
        raise usb.SetupError("The token and key work, but there are no thermometers the display can read. They need a "
                             "SwitchBot hub, and Cloud Services turned on in the SwitchBot app.")
    return f"SwitchBot works. It has {count} thermometer{'' if count == 1 else 's'} the display can show."


# --- board ---------------------------------------------------------------

def our_layout(table):
    """True if the partition table is this project's (partitions_ota.csv), so our software is likely on it."""
    want = {(0, 0x10, 0x10000, 0x1F0000), (0, 0x11, 0x200000, 0x1F0000), (1, 2, 0x9000, 0x5000)}
    found = set()
    for start in range(0, len(table) - 31, 32):
        if table[start:start + 2] != b"\xaa\x50":
            break
        kind, subtype = table[start + 2:start + 4]
        found.add((kind, subtype, *(int.from_bytes(table[start + i:start + i + 4], "little") for i in (4, 8))))
    return want <= found


def find_model(model_id):
    for model in MODELS:
        if model["id"] == model_id:
            return model
    raise usb.SetupError("Choose which display you have.")


def check_chip(board, model):
    if board.chip != model["chip"]:
        raise usb.SetupError(f"This display has an {board.chip} chip, so that software isn't for it. Nothing was changed.")


def start_log(port):
    """Restarts the display and returns the first lines it reports."""
    import serial
    import time
    s = serial.Serial(port, 115200, timeout=0.2)
    s.dtr = False
    s.rts = True
    time.sleep(0.1)
    s.rts = False
    end, log = time.time() + 5, b""
    while time.time() < end and not (b"panel ID read" in log and log.endswith(b"\n")):
        log += s.read(4096)
    s.close()
    return log.decode("utf-8", "replace")


# Run by the Python that has the serial library, which may not be this one
START_LOG = f"import sys\n{inspect.getsource(start_log)}\nsys.stdout.write(start_log(sys.argv[1]))" if not usb.FROZEN else ""


def from_version_h(name):
    return re.search(rf'#define {name} "([^"]+)"', (ROOT / "include" / "version.h").read_text(encoding="utf-8"))[1]


def get_release_file(name, limit, get=urllib.request.urlopen):
    url = f"https://github.com/{from_version_h('OTA_REPO')}/releases/latest/download/{name}"
    with get(urllib.request.Request(url, headers={"User-Agent": "display-setup"}), timeout=8 if limit < 5000 else 60) as reply:
        return reply.read(limit)


def published_version(get=urllib.request.urlopen):
    """The latest release's version on GitHub, or None if it can't be read."""
    try:
        version = str(json.loads(get_release_file("manifest.json", 4096, get))["version"])
    except (OSError, ValueError, KeyError, TypeError):
        return None
    return version if numbers(version) else None


def signed_by_us(manifest, signature):
    """The same check a display makes before it updates (SPEC.md 5.7)."""
    from cryptography.exceptions import InvalidSignature
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    key = "".join(re.findall(r'"([^"]*)\\n"', (ROOT / "include" / "ota_pubkey.h").read_text(encoding="utf-8"))[1:-1])
    try:
        serialization.load_der_public_key(base64.b64decode(key)).verify(signature, manifest, ec.ECDSA(hashes.SHA256()))
    except InvalidSignature:
        return False
    return True


def download_release(env, get=get_release_file):
    """The latest release for one board type, checked, as [(where it goes, data)]."""
    try:
        manifest = get("manifest.json", 4096)
        if not signed_by_us(manifest, get("manifest.sig", 200)):
            raise usb.SetupError("The downloaded software isn't signed by its maker, so it wasn't installed.")
        release = json.loads(manifest)
        if env not in release.get("boot", {}):
            raise usb.SetupError(f"Release {release['version']} is too old for this app to install. Look for a newer release.")
        files = []
        for entry in (release["boot"][env], release["builds"][env]):
            data = get(entry["file"], entry["size"] + 1)
            if len(data) != entry["size"] or hashlib.sha256(data).hexdigest() != entry["sha256"]:
                raise usb.SetupError("The software didn't download completely. Try again.")
            files.append(data)
    except (OSError, ValueError, KeyError, TypeError):
        raise usb.SetupError("Couldn't download the software from GitHub. Is this computer online?") from None
    parts, at = [], 0
    for offset, size in release["boot"][env]["parts"]:
        parts.append((offset, files[0][at:at + size]))
        at += size
    return [*parts, (0x10000, files[1])]


def numbers(version):
    return re.fullmatch(r"\d+\.\d+\.\d+", version or "") and [int(n) for n in version.split(".")]


def up_to_date(found, published, ours):
    """True if installing wouldn't help: the display has the published version or newer, or already
    has all this project can install (it then gets the published one over WiFi by itself)."""
    return bool(numbers(found)) and numbers(found) >= min(numbers(published or ours), numbers(ours))


def app_update(get=urllib.request.urlopen):
    """Is there a newer Display Setup? Only for the Windows program: on the Mac the app comes with the project.
    It only gives the download link, and never replaces itself."""
    if not usb.FROZEN:
        return {}
    ours, published = from_version_h("FW_VERSION"), published_version(get)
    newer, link = bool(published) and numbers(published) > numbers(ours), ""
    if newer:  # GitHub adds the program a few minutes after the release itself
        url = f"https://github.com/{from_version_h('OTA_REPO')}/releases/latest/download/{PROGRAM}"
        try:
            with get(urllib.request.Request(url, headers={"User-Agent": "display-setup"}, method="HEAD"), timeout=8):
                link = url
        except OSError:
            pass
    return {"version": ours, "published": published, "newer": newer, "link": link}


def read_start(board):
    """Restarts the display and returns what its software reports: (screen as a CYD model id, version), or None for each."""
    try:
        log = start_log(board.port) if usb.FROZEN else subprocess.run(
            [board.python, "-c", START_LOG, board.port], capture_output=True, text=True, timeout=20,
            encoding="utf-8", errors="replace", env=usb.UTF8).stdout
    except (subprocess.TimeoutExpired, OSError):  # OSError: the serial library's errors are of this kind
        return None, None
    screen = re.search(r"panel ID read 0x([0-9A-F]{4})", log)
    version = re.search(r"OTA: firmware (\d+\.\d+\.\d+) ", log)
    return screen and ("cyd_ili9341" if screen[1] == "9341" else "cyd_st7789"), version and version[1]


def look_at_board(make_board=usb.Board, start=read_start):
    with tempfile.TemporaryDirectory() as folder:
        board = make_board(None, folder)
        restarted = False
        try:
            # One read for the partition table and, right after it in our layout, the saved values.
            # Every separate read costs a new connection of several seconds.
            flash = board.read(0x8000, 0x6000)
            table = flash[:0xC00]
            if board.chip not in CHIPS:
                raise usb.SetupError(f"This has an {board.chip} chip, so it isn't a display this app knows.")
            ready = board.chip in {model["chip"] for model in MODELS}  # is there software for it yet?
            info = {"mac": board.mac, "port": board.port, "label": CHIPS[board.chip], "ready": ready,
                    "software": ready and our_layout(table), "name": "", "calibrated": False, "screen": None,
                    "saved": None, "version": None, "ours": from_version_h("FW_VERSION"), "published": None, "current": False}
            if info["software"]:
                offset, size = usb.find_nvs(table)
                items = usb.parse_nvs(flash[offset - 0x8000:offset - 0x8000 + size])
                info.update(name=usb.saved_name(items), calibrated=usb.has_calibration(items),
                            saved=usb.saved_values(items))
                restarted = True  # reading the start log restarts the display
                info["screen"], info["version"] = start(board)
        finally:
            if not restarted:
                release(board)
        return info


def release(board):
    try:
        board.restart()
    except usb.SetupError:
        pass  # unplugged, or never answered; the first error says more


def find_pio():
    # A Homebrew pio can run on a Python the ESP32 tools reject, so it's the last choice
    for path in (Path.home() / "pio-env/bin/pio", Path.home() / ".platformio/penv/bin/pio",
                 Path.home() / ".platformio/penv/Scripts/pio.exe"):
        if path.exists():
            return str(path)
    found = shutil.which("pio")
    if not found:
        raise usb.SetupError("PlatformIO isn't installed, so the software can't be built.")
    return found


def install_software(env, port, progress):
    """Builds this project and installs it."""
    progress("Building the software (the first time takes several minutes)")
    run_installer([find_pio(), "run", "-d", str(ROOT), "-e", env, "-t", "upload", "--upload-port", port], progress)


def install_release(env, port, progress, download=download_release):
    """Installs the latest release. Nothing on the display changes until all of it is here and checked."""
    progress("Downloading the software")
    parts = download(env)
    with tempfile.TemporaryDirectory() as folder:
        args = []
        for offset, data in parts:
            path = Path(folder) / f"{offset:x}.bin"
            path.write_bytes(data)
            args += [hex(offset), str(path)]
        progress("Installing the software", 0)
        run_installer([*usb.esptool_command(usb.esptool_python()), "--port", port, "--baud", "115200", "write-flash", *args], progress)


def run_installer(command, progress):
    quiet = {**usb.UTF8, "PLATFORMIO_SETTING_ENABLE_TELEMETRY": "No"}  # no usage reports
    process = subprocess.Popen(command, env=quiet, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, encoding="utf-8", errors="replace")
    last, big = [], False
    for line in process.stdout:  # universal newlines: esptool's progress updates arrive as lines too
        line = line.strip()
        last = (last + [line])[-200:] if line else last
        big = big or "at 0x00010000" in line
        percent = re.search(r"Writing at .*?([\d.]+)\s?%", line)
        if percent and big:
            progress("Installing the software", int(float(percent[1])))
    if process.wait():
        errors = [line for line in last if re.search(r"error", line, re.I) and "[upload]" not in line]
        raise usb.SetupError("The software didn't install. " + (errors[-1] if errors else "Check that nothing else is using the display.")
                             + "\nThe saved details on the display weren't touched. Check the cable and try again.")


class Job:
    """The one setup running, or the last one."""

    def __init__(self):
        self.lock = threading.Lock()  # held while anything uses the USB port
        self.state = {"running": False}
        self.saved = None  # the setup values on the display last looked at

    def progress(self, step, percent=None):
        print(step if percent is None else f"{step}: {percent}%")
        self.state = {"running": True, "step": step, "percent": percent}

    def start(self, profile, mac, port, install, load, model):
        """load=False leaves the config on the display as it is."""
        values = usb.check_values(usb.load_conf(profile)[0]) if load else None
        if not self.lock.acquire(blocking=False):
            raise usb.SetupError("The display is busy. Wait for it to finish.")
        self.progress("Starting")
        threading.Thread(target=self.run, args=(values, mac, port, install, model)).start()

    def run(self, values, mac, port, install, model, make_board=usb.Board,
            installer=install_release if FROM_RELEASE else install_software, start=read_start):
        try:
            with tempfile.TemporaryDirectory() as folder:
                board = make_board(port, folder)
                try:
                    self.progress("Checking the display")
                    board.read(0x8000, 0xC00)
                    if board.mac != mac:
                        raise usb.SetupError("A different display is plugged in now. Check it again first.")
                    check_chip(board, model)
                    if install:
                        installer(model["id"], port, self.progress)
                    if values:
                        self.progress("Loading the details")
                    if values and not usb.update_board(board, values, confirm=lambda _: "y" if board.mac == mac else "n"):
                        raise usb.SetupError("A different display is plugged in now. Nothing was loaded.")
                    self.saved = values or self.saved
                finally:
                    release(board)
                found = start(board)[0] if install else None
            self.state = {"running": False, "done": True, "other_screen": bool(found) and found != model["id"]}
        except usb.UsbError as e:  # before anything was loaded; a failed write says where the backup is instead
            self.state = {"running": False, "error": f"{e}\nThe saved details on the display weren't changed. "
                                                     "Close anything else using the display, check the cable, and try again."}
        except usb.SetupError as e:
            self.state = {"running": False, "error": str(e)}
        except Exception as e:  # keep the page informed; the type alone can't hold a secret
            self.state = {"running": False, "error": f"Something went wrong ({type(e).__name__})."}
        finally:
            self.lock.release()


# --- page server ---------------------------------------------------------

class Handler(BaseHTTPRequestHandler):
    def log_message(self, *args):
        pass

    def reply(self, code, body, kind="application/json"):
        data = body if isinstance(body, bytes) else json.dumps(body).encode()
        self.send_response(code)
        for name, value in {
            "Content-Type": kind + "; charset=utf-8", "Content-Length": str(len(data)), "Cache-Control": "no-store",
            "Referrer-Policy": "no-referrer", "X-Content-Type-Options": "nosniff", "X-Frame-Options": "DENY",
            "Content-Security-Policy": "default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
                                       "connect-src 'self'; base-uri 'none'; form-action 'none'; frame-ancestors 'none'",
        }.items():
            self.send_header(name, value)
        self.end_headers()
        self.wfile.write(data)

    def local(self):
        # Other websites open in the browser can't use this server: they'd have the wrong Host
        return self.headers.get("Host") == f"127.0.0.1:{self.server.server_port}"

    def do_GET(self):
        if not self.local() or self.path != "/":
            return self.reply(404, {"error": "Not found"})
        self.reply(200, PAGE.read_bytes(), "text/html")

    def do_POST(self):
        # The key is in the link after "#", which browsers never send anywhere by themselves
        key = self.headers.get("X-Setup-Key", "")
        if not self.local() or not secrets.compare_digest(key.encode(), self.server.key.encode()):
            return self.reply(403, {"error": "Open this page from Display Setup again."})
        try:
            size = int(self.headers.get("Content-Length", 0))
            if not 0 <= size <= 100000:
                raise ValueError
            body = json.loads(self.rfile.read(size) or b"{}")
            action = ACTIONS[self.path]
            if not isinstance(body, dict):
                raise ValueError
        except (ValueError, KeyError):
            return self.reply(400, {"error": "Bad request"})
        try:
            self.reply(200, action(self.server, body))
        except usb.SetupError as e:
            self.reply(400, {"error": str(e)})
        except OSError as e:
            self.reply(500, {"error": f"Couldn't read or save the file ({type(e).__name__})."})


def do_board(server, body):
    if not server.job.lock.acquire(blocking=False):
        raise usb.SetupError("The display is busy. Wait for it to finish.")
    try:
        server.job.saved = None
        with ThreadPoolExecutor(1) as pool:  # asks GitHub while the display is being read
            published = pool.submit(published_version)
            info = look_at_board()
            info["published"] = published.result()
        if FROM_RELEASE:
            info["ours"] = info["published"]  # what this app would install
        known = info["published"] or info["ours"]
        info["current"] = info["software"] and (up_to_date(info["version"], info["published"], info["ours"] or known)
                                                if known else bool(info["version"]))  # offline: only the config can be loaded
        server.job.saved = info.pop("saved")
        return {**info, "matches": matching(server.job.saved)}
    finally:
        server.job.lock.release()


def configs(server):
    return {"displays": list_displays(), "matches": matching(server.job.saved)}


def do_save(server, body):
    form = body.get("values")
    profile = save_display(str(body.get("profile") or ""), form if isinstance(form, dict) else {})
    return {"profile": profile, **configs(server)}


def do_import(server, body):
    profile = import_config(str(body.get("filename") or ""), str(body.get("text") or ""))
    return {"profile": profile, **configs(server)}


def do_setup(server, body):
    server.job.start(str(body.get("profile") or ""), str(body.get("mac")), str(body.get("port")),
                     body.get("install") is not False, body.get("load") is not False, find_model(body.get("model")))
    return {}


def do_quit(server, body):
    if server.job.state["running"]:
        raise usb.SetupError("Wait for the display to finish first.")
    threading.Timer(0.5, server.shutdown).start()  # after the page has its answer
    return {}


ACTIONS = {
    "/displays": lambda server, body: configs(server),
    "/save": do_save,
    "/import": do_import,
    "/test-vrm": lambda server, body: {"message": test_vrm(str(body.get("profile") or ""))},
    "/test-switchbot": lambda server, body: {"message": test_switchbot(str(body.get("profile") or ""))},
    "/ports": lambda server, body: {"ports": usb.list_ports(usb.esptool_python())},
    "/app": lambda server, body: app_update(),
    "/board": do_board,
    "/setup": do_setup,
    "/progress": lambda server, body: server.job.state,
    "/quit": do_quit,
}


class Server(ThreadingHTTPServer):
    def server_bind(self):
        # HTTPServer looks up this computer's network name here, which can take half a minute
        socketserver.TCPServer.server_bind(self)
        self.server_name, self.server_port = self.server_address


def make_server():
    server = Server(("127.0.0.1", 0), Handler)
    server.key, server.job = secrets.token_urlsafe(24), Job()
    return server


def running_file():
    return Path(tempfile.gettempdir()) / f"display-setup-{getpass.getuser()}.json"


def close_other():
    """Closes a copy left open earlier, since two would both use the display. Returns its link if it's busy."""
    try:
        other = json.loads(running_file().read_text(encoding="utf-8"))
        port, key = int(other["port"]), str(other["key"])
        request = urllib.request.Request(f"http://127.0.0.1:{port}/quit", b"{}", {"X-Setup-Key": key})
        direct = urllib.request.build_opener(urllib.request.ProxyHandler({}))
        with direct.open(request, timeout=5):
            pass
        time.sleep(1)  # it lets go of the display
    except urllib.error.HTTPError as e:
        return f"http://127.0.0.1:{port}/#{key}" if e.code == 400 else None
    except (OSError, ValueError, KeyError, TypeError):
        pass  # none, or closed without tidying up
    return None


def self_check():
    """For the Windows build: is everything the program needs inside it, and does it start?"""
    done = subprocess.run([*usb.esptool_command(usb.esptool_python()), "version"], capture_output=True, text=True)
    assert "5.2.0" in done.stdout, "esptool doesn't run"
    usb.list_ports(usb.esptool_python())
    from_version_h("FW_VERSION")
    manifest = get_release_file("manifest.json", 4096)
    assert signed_by_us(manifest, get_release_file("manifest.sig", 200)), "the latest release's signature isn't ours"
    assert not signed_by_us(manifest + b" ", get_release_file("manifest.sig", 200)), "a changed file passes as signed"
    server = make_server()
    threading.Thread(target=server.serve_forever, daemon=True).start()
    with urllib.request.urlopen(f"http://127.0.0.1:{server.server_port}/", timeout=10) as reply:
        assert b"Display Setup" in reply.read(), "the page doesn't open"
    server.shutdown()
    print("Display Setup has everything it needs.")


def main():
    if "--self-check" in sys.argv:
        return self_check()
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(errors="replace")  # a display's name may have letters this window can't show
    if busy := close_other():
        print("Display Setup is already open and setting up a display. Use that one.")
        webbrowser.open(busy)
        return
    server = make_server()
    url = f"http://127.0.0.1:{server.server_port}/#{server.key}"
    write_private(running_file(), json.dumps({"port": server.server_port, "key": server.key}))
    print("Display Setup is open in your browser. Keep this window open while you use it.")
    if "--no-browser" in sys.argv or not webbrowser.open(url):
        print(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    try:  # unless a newer copy has taken over
        if json.loads(running_file().read_text(encoding="utf-8"))["key"] == server.key:
            running_file().unlink()
    except (OSError, ValueError, KeyError):
        pass
    print("Display Setup is closed. You can close this window.")


if __name__ == "__main__":
    try:
        main()
    except Exception as e:
        if not usb.FROZEN:
            raise
        print(f"Display Setup couldn't open ({type(e).__name__}: {e}).")
        if "--self-check" in sys.argv:
            sys.exit(1)
        input("Press Enter to close this window.")
