"""Display Setup: fill in a display's details, then set it up over USB (SPEC.md 6.9).
Double-click "tools/Display Setup.command", or from the project folder:
    python tools/setup_app.py

Opens a page in your browser, served only to this computer. Details are saved in
~/.config/trailer-display/<name>.conf, readable only by you. Saved passwords and
tokens are never sent back to the page. "Test VRM login" sends the token to
Victron's own server; nothing else leaves the computer.

Installing the display software builds it from this project, so it needs PlatformIO.
"""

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
import urllib.error
import urllib.request
import webbrowser
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path

import usb_setup as usb

ROOT = Path(__file__).resolve().parent.parent
PAGE = Path(__file__).with_name("setup_app.html")
SECRETS = ("wifi_password", "gx_password", "vrm_token")
# Displays the app can set up (SPEC.md 2.1). The chip tells them apart; the CYD's two screen types
# need its running software to ask the screen. A new board type gets a row here; id is its PlatformIO env.
MODELS = [
    {"id": "cyd_ili9341", "chip": "ESP32", "label": 'CYD 2.8" with the ILI9341 screen (most common)'},
    {"id": "cyd_st7789", "chip": "ESP32", "label": 'CYD 2.8" with the ST7789 screen'},
]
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
        out.append({"profile": path.stem,
                    "values": {k: values.get(k, "") for k in usb.KEYS if k not in SECRETS},
                    "saved": {k: bool(values.get(k)) for k in SECRETS}})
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


def save_display(profile, form, clear=()):
    """Saves the form and returns the profile. A blank secret keeps the saved one unless it's in clear."""
    form = {k: str(form.get(k) or "") for k in usb.KEYS}
    values = {k: v if k in SECRETS else v.strip() for k, v in form.items()}
    values["vrm_token"] = values["vrm_token"].strip().removeprefix("Token ").strip()
    if profile:
        path = conf_path(profile)
        saved, _ = usb.load_conf(profile)
        old = path.read_text(encoding="utf-8")
        for key in SECRETS:
            if not values[key] and key not in clear:
                values[key] = saved.get(key, "")
    else:
        if not values["name"]:
            raise usb.SetupError("Give the display a name first.")
        usb.check_values(values)
        profile, old = re.sub(r"[ -]+", "-", values["name"].lower()).strip("-"), ""
        path = conf_path(profile)
        if path.exists():
            raise usb.SetupError(f"There's already a saved display called {profile}. Choose it from the list.")
    usb.check_values(values)
    text = conf_text(old, values)
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    fd, temp = tempfile.mkstemp(dir=path.parent, prefix=".saving-")  # made readable only by you
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            f.write(text)
        os.replace(temp, path)
    except BaseException:
        Path(temp).unlink(missing_ok=True)
        raise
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


START_LOG = """import serial, sys, time
s = serial.Serial(sys.argv[1], 115200, timeout=0.2)
s.dtr = False; s.rts = True; time.sleep(0.1); s.rts = False
end = time.time() + 5; log = b""
while time.time() < end and not (b"panel ID read" in log and log.endswith(b"\\n")): log += s.read(4096)
sys.stdout.write(log.decode("utf-8", "replace"))"""


def read_screen(board):
    """Restarts the display and returns the screen its software found: a CYD model id, or None if it didn't say."""
    try:
        done = subprocess.run([board.python, "-c", START_LOG, board.port], capture_output=True, text=True, timeout=20)
    except subprocess.TimeoutExpired:
        return None
    found = re.search(r"panel ID read 0x([0-9A-F]{4})", done.stdout)
    return found and ("cyd_ili9341" if found[1] == "9341" else "cyd_st7789")


def look_at_board(make_board=usb.Board, screen=read_screen):
    with tempfile.TemporaryDirectory() as folder:
        board = make_board(None, folder)
        try:
            table = board.read(0x8000, 0xC00)
            if board.chip not in {model["chip"] for model in MODELS}:
                raise usb.SetupError(f"This display has an {board.chip} chip. There's no software for that one yet.")
            info = {"mac": board.mac, "port": board.port, "software": our_layout(table),
                    "name": "", "calibrated": False, "screen": None}
            if info["software"]:
                items = usb.parse_nvs(board.read(*usb.find_nvs(table)))
                info.update(name=usb.saved_name(items), calibrated=usb.has_calibration(items))
        finally:
            release(board)
        if info["software"]:
            info["screen"] = screen(board)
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
    command = [find_pio(), "run", "-d", str(ROOT), "-e", env, "-t", "upload", "--upload-port", port]
    process = subprocess.Popen(command, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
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
        raise usb.SetupError("The software didn't install. " + (errors[-1] if errors else "See the Terminal window.")
                             + "\nThe saved details on the display weren't touched. Check the cable and try again.")


class Job:
    """The one setup running, or the last one."""

    def __init__(self):
        self.lock = threading.Lock()  # held while anything uses the USB port
        self.state = {"running": False}

    def progress(self, step, percent=None):
        print(step if percent is None else f"{step}: {percent}%")
        self.state = {"running": True, "step": step, "percent": percent}

    def start(self, profile, mac, port, install, model):
        values = usb.check_values(usb.load_conf(profile)[0])
        if not self.lock.acquire(blocking=False):
            raise usb.SetupError("The display is busy. Wait for it to finish.")
        self.progress("Starting")
        threading.Thread(target=self.run, args=(values, mac, port, install, model)).start()

    def run(self, values, mac, port, install, model, make_board=usb.Board, installer=install_software,
            screen=read_screen):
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
                        self.progress("Building the software (the first time takes several minutes)")
                        installer(model["id"], port, self.progress)
                    self.progress("Loading the details")
                    if not usb.update_board(board, values, confirm=lambda _: "y" if board.mac == mac else "n"):
                        raise usb.SetupError("A different display is plugged in now. Nothing was loaded.")
                finally:
                    release(board)
                found = screen(board) if install else None
            self.state = {"running": False, "done": True, "other_screen": bool(found) and found != model["id"]}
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
            if not 0 <= size <= 20000:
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
        return look_at_board()
    finally:
        server.job.lock.release()


def do_save(server, body):
    form, clear = body.get("values"), body.get("clear")
    profile = save_display(str(body.get("profile") or ""), form if isinstance(form, dict) else {},
                           clear if isinstance(clear, list) else ())
    return {"profile": profile, "displays": list_displays()}


def do_setup(server, body):
    server.job.start(str(body.get("profile") or ""), str(body.get("mac")), str(body.get("port")),
                     body.get("install") is True, find_model(body.get("model")))
    return {}


def do_quit(server, body):
    if server.job.state["running"]:
        raise usb.SetupError("Wait for the display to finish first.")
    threading.Thread(target=server.shutdown).start()
    return {}


ACTIONS = {
    "/displays": lambda server, body: {"displays": list_displays(), "models": MODELS},
    "/save": do_save,
    "/test-vrm": lambda server, body: {"message": test_vrm(str(body.get("profile") or ""))},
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


def main():
    server = make_server()
    url = f"http://127.0.0.1:{server.server_port}/#{server.key}"
    print("Display Setup is open in your browser. Keep this window open while you use it.")
    if "--no-browser" in sys.argv or not webbrowser.open(url):
        print(url)
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    print("Display Setup is closed. You can close this window.")


if __name__ == "__main__":
    main()
