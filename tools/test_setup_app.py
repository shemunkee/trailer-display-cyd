"""Tests for setup_app.py, no board needed: python tools/test_setup_app.py"""

import contextlib
import hashlib
import http.client
import importlib.util
import io
import json
import tempfile
import threading
import unittest
import urllib.error
from pathlib import Path
from unittest import mock

import setup_app as app
import test_usb_setup as base
import usb_setup as usb

FORM = {"name": "Test Unit", "wifi_ssid": "Fake Net", "wifi_password": ' "odd#pass=" ', "vrm_token": "Token faketoken999",
        "vrm_portal_id": "ABC123FAKE", "vrm_email": "nobody@example.com"}


class Tests(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.dir = Path(folder.name) / "conf"
        patch = mock.patch.object(usb, "CONF_DIR", self.dir)
        patch.start()
        self.addCleanup(patch.stop)

    def test_new_display_round_trip(self):
        self.assertEqual(app.save_display("", FORM), "test-unit")
        values, _ = usb.load_conf("test-unit")
        self.assertEqual(values["wifi_password"], FORM["wifi_password"])
        self.assertEqual(values["vrm_token"], "faketoken999")
        if app.os.name == "posix":
            self.assertEqual((self.dir / "test-unit.conf").stat().st_mode & 0o077, 0)
        with self.assertRaises(usb.SetupError):
            app.save_display("", FORM)
        shown = app.list_displays()[0]["values"]  # in full, so a wrong one can be spotted
        self.assertEqual((shown["wifi_password"], shown["vrm_token"]), (FORM["wifi_password"], "faketoken999"))

    def test_edit_keeps_comments_and_other_keys(self):
        self.dir.mkdir()
        path = self.dir / "me.conf"
        path.write_text("# mine\nwifi_ssid=Old\nwifi_password=oldpassword\nCYD_VRM_TOKEN=tok1\nGarmin_VRM_TOKEN=tok2\n")
        path.chmod(0o600)
        app.save_display("me", {**app.list_displays()[0]["values"], "wifi_ssid": "New"})
        text = path.read_text(encoding="utf-8")
        for line in ("# mine", "wifi_ssid=New", "wifi_password=oldpassword", "CYD_VRM_TOKEN=tok1", "Garmin_VRM_TOKEN=tok2"):
            self.assertIn(line, text.splitlines())
        app.save_display("me", {"wifi_ssid": "New", "vrm_token": "tok3"})
        values, _ = usb.load_conf("me")
        self.assertEqual((values["wifi_password"], values["vrm_token"]), ("", "tok3"))

    def test_switchbot_lines_kept_and_shown(self):
        self.dir.mkdir()
        path = self.dir / "me.conf"
        path.write_text("wifi_ssid=Net\nSwitchBot_Token=tok1\nSwitchBot_Key=key1\n")
        path.chmod(0o600)
        shown = app.list_displays()[0]["values"]
        self.assertEqual((shown["switchbot_token"], shown["switchbot_key"]), ("tok1", "key1"))
        app.save_display("me", {**shown, "switchbot_key": "key2"})
        for line in ("SwitchBot_Token=tok1", "SwitchBot_Key=key2"):
            self.assertIn(line, path.read_text(encoding="utf-8").splitlines())
        page = (Path(app.__file__).parent / "setup_app.html").read_text(encoding="utf-8")
        for key in usb.KEYS:  # every config line can be seen and edited
            self.assertIn(f'id="{key}"', page)

    def test_import(self):
        text = "# note\r\nwifi_ssid=Fake Net\r\nwifi_password=fakepass123\r\n"  # as saved on Windows
        self.assertEqual(app.import_config("My Trailer!.txt", text), "My-Trailer")
        copy = self.dir / "My-Trailer.conf"
        self.assertEqual(copy.read_text(encoding="utf-8"), text.replace("\r\n", "\n"))
        if app.os.name == "posix":
            self.assertEqual(copy.stat().st_mode & 0o077, 0)
        self.assertEqual(app.import_config("My Trailer!.txt", text), "My-Trailer")  # same file again
        self.assertEqual(app.import_config("My-Trailer.conf", copy.read_text(encoding="utf-8")), "My-Trailer")  # from the config folder itself
        self.assertEqual(app.import_config("My Trailer!.txt", "wifi_ssid=Changed\n"), "My-Trailer-2")  # never replaces a different one
        self.assertIn("Fake Net", copy.read_text(encoding="utf-8"))
        self.assertEqual(app.import_config("../../evil/x.conf", "wifi_ssid=a\n"), "x")
        before = sorted(p.name for p in self.dir.iterdir())
        for bad in ("\ufffd\ufffd\0", "hello=1\n", "sekrit-line\n", "", "wifi_ssid=x\n" * 9000):
            with self.assertRaises(usb.SetupError) as e:
                app.import_config("bad.conf", bad)
            self.assertNotIn("sekrit", str(e.exception))
        self.assertEqual(sorted(p.name for p in self.dir.iterdir()), before)

    def test_bad_input_changes_nothing(self):
        app.save_display("", FORM)
        path = self.dir / "test-unit.conf"
        before = path.read_text(encoding="utf-8")
        for bad in ({"wifi_ssid": ""}, {**FORM, "wifi_password": "two\nlines here"}, {**FORM, "cerbo_port": "0"}):
            with self.assertRaises(usb.SetupError):
                app.save_display("test-unit", bad)
        with self.assertRaises(usb.SetupError):
            app.save_display("../x", FORM)
        self.assertEqual(path.read_text(encoding="utf-8"), before)
        self.assertEqual([p.name for p in self.dir.iterdir()], ["test-unit.conf"])

    def test_vrm(self):
        app.save_display("", FORM)

        def answers(email="nobody@example.com", portal="abc123fake"):
            return lambda path, token: {"user": {"id": 1, "email": email}} if path == "/users/me" \
                else {"records": [{"identifier": portal}]}
        self.assertIn("works", app.test_vrm("test-unit", answers()))
        for get in (answers(email="other@example.com"), answers(portal="zzz"),
                    mock.Mock(side_effect=urllib.error.HTTPError("", 401, "", {}, None)), mock.Mock(side_effect=OSError)):
            with self.assertRaises(usb.SetupError):
                app.test_vrm("test-unit", get)

    def test_switchbot(self):
        with self.assertRaises(usb.SetupError):  # none in the config
            app.save_display("", FORM)
            app.test_switchbot("test-unit", mock.Mock(side_effect=AssertionError))
        app.save_display("test-unit", {**FORM, "switchbot_token": "tok1", "switchbot_key": "key1"})
        answer = lambda *kinds, code=100: lambda token, key: {"statusCode": code, "body": {"deviceList": [{"deviceType": k} for k in kinds]}}
        self.assertIn("2 thermometers", app.test_switchbot("test-unit", answer("MeterPro", "Hub Mini", "WoIOSensor", "Bot")))
        self.assertIn("1 thermometer the", app.test_switchbot("test-unit", answer("Meter")))
        for get, says in ((answer("Bot"), "no thermometers"), (answer(code=401), "didn't accept"), (answer(code=190), "(190)"),
                          (mock.Mock(side_effect=urllib.error.HTTPError("", 401, "", {}, None)), "didn't accept"),
                          (mock.Mock(side_effect=OSError), "online"), (lambda token, key: [], "online")):
            with self.assertRaises(usb.SetupError) as e:
                app.test_switchbot("test-unit", get)
            self.assertIn(says, str(e.exception))
            self.assertNotIn("tok1", str(e.exception))
        with mock.patch.object(app.urllib.request, "urlopen", return_value=io.BytesIO(b"{}")) as sent:
            app.switchbot_get("tok1", "key1")
        request = sent.call_args.args[0]
        self.assertEqual((request.get_method(), request.host), ("GET", "api.switch-bot.com"))
        self.assertNotIn("key1", repr((request.full_url, request.header_items())))  # only a signature made with it

    def release(self, **changes):
        """A pretend release: (files by name, the get that serves them)."""
        boot, firmware = bytes(range(256)) * 160, b"firmware" * 1000
        entry = lambda name, data: {"file": name, "size": len(data), "sha256": hashlib.sha256(data).hexdigest()}
        files = {"boot.bin": boot, "fw.bin": firmware, "manifest.sig": b"sig", "manifest.json": json.dumps({
            "version": "1.0.8", "builds": {"cyd_ili9341": entry("fw.bin", firmware)},
            "boot": {"cyd_ili9341": {**entry("boot.bin", boot), "parts": [[0x1000, 0x8000], [0xE000, 0x2000]]}}}).encode(), **changes}

        def get(name, limit):
            if files[name] is None:
                raise OSError
            return files[name][:limit]
        return files, get

    def test_download_release(self):
        files, get = self.release()
        with mock.patch.object(app, "signed_by_us", return_value=True):
            parts = app.download_release("cyd_ili9341", get)
            self.assertEqual([(at, len(data)) for at, data in parts], [(0x1000, 0x8000), (0xE000, 0x2000), (0x10000, 8000)])
            self.assertEqual(parts[0][1] + parts[1][1], files["boot.bin"])
            for at, data in parts:  # never over the saved settings
                self.assertFalse(at < 0xE000 and at + len(data) > 0x9000)
            old = json.dumps({"version": "1.0.7", "builds": {}}).encode()
            for changes, says in (({"fw.bin": b"x" * 8000}, "completely"), ({"boot.bin": b"short"}, "completely"), ({"fw.bin": None}, "online"),
                                  ({"manifest.json": old}, "1.0.7 is too old"), ({"manifest.json": b"<html>"}, "online")):
                with self.assertRaises(usb.SetupError) as e:
                    app.download_release("cyd_ili9341", self.release(**changes)[1])
                self.assertIn(says, str(e.exception))
        with self.assertRaises(usb.SetupError) as e, mock.patch.object(app, "signed_by_us", return_value=False):
            app.download_release("cyd_ili9341", get)
        self.assertIn("isn't signed", str(e.exception))

    def test_install_release(self):
        seen = {}

        def popen(command, **kwargs):
            pairs = command[command.index("write-flash") + 1:]
            seen.update({at: Path(path).read_bytes() for at, path in zip(pairs[::2], pairs[1::2])}, kwargs=kwargs, command=command)
            return mock.Mock(stdout=iter(["Writing at 0x00001000 [=] 100.0% 1/1 bytes\n", "Writing at 0x00010000 [=] 40.0% 1/2 bytes\n"]), wait=lambda: 0)
        steps = mock.Mock()
        with mock.patch.object(app.subprocess, "Popen", popen), mock.patch.object(usb, "esptool_python", return_value="python"):
            app.install_release("cyd_ili9341", "COM7", steps, lambda env: [(0x1000, b"a"), (0xE000, b"b"), (0x10000, b"c")])
        self.assertEqual((seen["0x1000"], seen["0xe000"], seen["0x10000"]), (b"a", b"b", b"c"))
        self.assertIn("COM7", seen["command"])
        self.assertEqual(steps.call_args_list[-1].args, ("Installing the software", 40))
        with mock.patch.object(app, "run_installer") as run, self.assertRaises(usb.SetupError):  # nothing is written after a failed download
            app.install_release("cyd_ili9341", "COM7", steps, mock.Mock(side_effect=usb.SetupError("no")))
        run.assert_not_called()

    def test_board_info_from_a_release(self):
        server = mock.Mock(job=app.Job())
        for version, published, current in (("1.0.7", "1.0.8", False), ("1.0.8", "1.0.8", True), ("1.0.9", "1.0.8", True), ("1.0.7", None, True), (None, None, False)):
            info = {"software": True, "version": version, "ours": "9.9.9", "saved": None}
            with mock.patch.object(app, "FROM_RELEASE", True), mock.patch.object(app, "look_at_board", return_value=info), \
                    mock.patch.object(app, "published_version", return_value=published):
                found = app.do_board(server, {})
            self.assertEqual((found["current"], found["ours"]), (current, published))

    def run_job(self, board, mac, installer, install=True, load=True):
        self.dir.mkdir(exist_ok=True)
        job = app.Job()
        job.lock.acquire()
        with contextlib.redirect_stdout(io.StringIO()):
            job.run(base.values() if load else None, mac, "fake", install, app.find_model("cyd_ili9341"),
                    lambda port, folder: board, installer, lambda b: ("cyd_st7789", "1.0.5"))
        self.assertFalse(job.lock.locked())
        return job.state

    def board(self):
        board = base.FakeBoard(usb.build_nvs(base.board_items(), base.SIZE))
        board.restart = mock.Mock()
        return board

    def test_job(self):
        board, installer = self.board(), mock.Mock()
        state = self.run_job(board, board.mac, installer)
        self.assertTrue(state["done"] and state["other_screen"])
        installer.assert_called_once_with("cyd_ili9341", "fake", mock.ANY)
        self.assertEqual(board.writes, 1)
        board.restart.assert_called_once()

    def test_job_without_install_only_loads_the_config(self):
        board, installer = self.board(), mock.Mock()
        state = self.run_job(board, board.mac, installer, False)
        self.assertTrue(state["done"] and not state["other_screen"])
        installer.assert_not_called()
        self.assertEqual(board.writes, 1)

    def test_keeping_the_config_updates_only_the_software(self):
        board, installer = self.board(), mock.Mock()
        self.assertTrue(self.run_job(board, board.mac, installer, True, False)["done"])
        installer.assert_called_once()
        self.assertEqual(board.writes, 0)

    def test_finds_the_config_on_the_display(self):
        app.save_display("", FORM)
        app.save_display("", {**FORM, "name": "Other"})
        loaded = usb.check_values(usb.load_conf("test-unit")[0])
        items = usb.parse_nvs(usb.build_nvs(usb.merge(base.board_items(), loaded), base.SIZE))
        saved = usb.saved_values(items)
        self.assertEqual(saved, loaded)
        self.assertEqual(app.matching(saved), ["test-unit"])
        for key, value in saved.items():  # one difference is enough
            self.assertEqual(app.matching({**saved, key: 1884 if key == "mq_port" else value + "x"}), [])
        self.assertEqual(app.matching(None), [])
        (self.dir / "broken.conf").write_text("nonsense")
        (self.dir / "broken.conf").chmod(0o600)
        self.assertEqual(app.matching(saved), ["test-unit"])
        app.save_display("test-unit", {**FORM, "wifi_password": "changed-since"})
        self.assertEqual(app.matching(saved), [])
        blank = usb.saved_values([])
        self.assertEqual((blank["mq_host"], blank["mq_port"], blank["wf_ssid"]), ("venus.local", 1883, ""))

    def test_versions(self):
        for found, published, ours, same in (
                ("1.0.4", "1.0.4", "1.0.4", True), ("1.0.3", "1.0.4", "1.0.4", False), ("1.0.10", "1.0.9", "1.0.9", True),
                ("1.0.4", "1.0.4", "1.0.5", True),  # 1.0.5 isn't published yet
                ("1.0.4", "1.0.5", "1.0.4", True),  # this project can't install 1.0.5, WiFi can
                ("1.0.4", "1.0.5", "1.0.5", False), ("1.0.4", None, "1.0.4", True), ("1.0.3", None, "1.0.4", False),
                (None, "1.0.4", "1.0.4", False)):
            self.assertIs(app.up_to_date(found, published, ours), same)
        for body, version in ((b'{"version":"1.0.4","builds":{}}', "1.0.4"), (b'{"version":"odd"}', None), (b"<html>", None)):
            self.assertEqual(app.published_version(lambda request, timeout: io.BytesIO(body)), version)
        self.assertIsNone(app.published_version(mock.Mock(side_effect=OSError)))
        self.assertRegex(app.from_version_h("FW_VERSION"), r"^\d+\.\d+\.\d+$")
        log = "OTA: firmware 1.0.4 (cyd_ili9341) in app0\nDisplay: built for ILI9341, panel ID read 0x9341 (ok)\n"
        for text, result in ((log, ("cyd_ili9341", "1.0.4")), ("noise", (None, None))):
            with mock.patch.object(app.subprocess, "run", return_value=mock.Mock(stdout=text)):
                self.assertEqual(app.read_start(mock.Mock(python="p", port="x")), result)

    def test_usb_failure_says_nothing_changed(self):
        board = self.board()
        board.read = mock.Mock(side_effect=usb.UsbError("The USB connection to the display failed."))
        state = self.run_job(board, board.mac, mock.Mock(), False)
        self.assertIn("weren't changed", state["error"])
        self.assertEqual(board.writes, 0)

    def test_job_stops_on_other_board_or_failed_install(self):
        for mac, installer, message in (
                ("other", mock.Mock(), "A different display is plugged in now. Check it again first."),
                (None, mock.Mock(side_effect=usb.SetupError("no")), "no")):
            board = self.board()
            self.assertEqual(self.run_job(board, mac or board.mac, installer)["error"], message)
            self.assertEqual(board.writes, 0)
            board.restart.assert_called_once()

    def test_wrong_model_is_refused(self):
        board, installer = self.board(), mock.Mock()
        board.chip = "ESP32-S3"
        self.assertIn("isn't for it", self.run_job(board, board.mac, installer)["error"])
        installer.assert_not_called()
        self.assertEqual(board.writes, 0)
        screen = mock.Mock()
        info = app.look_at_board(lambda port, folder: board, screen)  # recognized, but no software for it yet
        self.assertEqual((info["label"], info["ready"], info["software"]), ("Waveshare 4.3B", False, False))
        screen.assert_not_called()
        board.chip = "ESP32-C3"
        with self.assertRaises(usb.SetupError):
            app.look_at_board(lambda port, folder: board)
        for model in ("nonsense", None):
            with self.assertRaises(usb.SetupError):
                app.find_model(model)

    def test_look_at_board(self):
        board, screen = self.board(), mock.Mock(return_value=("cyd_ili9341", "1.0.4"))
        info = app.look_at_board(lambda port, folder: board, screen)  # a partition table that isn't ours
        self.assertEqual((info["software"], info["screen"]), (False, None))
        screen.assert_not_called()
        entry = lambda kind, sub, at, size: base.struct.pack("<HBBII", 0x50AA, kind, sub, at, size) + bytes(20)
        board.flash[0x8000] = (entry(1, 2, 0x9000, 0x5000) + entry(0, 0x10, 0x10000, 0x1F0000)
                               + entry(0, 0x11, 0x200000, 0x1F0000)).ljust(0xC00, b"\xff")
        info = app.look_at_board(lambda port, folder: board, screen)
        self.assertEqual((info["software"], info["name"], info["calibrated"], info["screen"]),
                         (True, "Old", True, "cyd_ili9341"))
        self.assertEqual(info["version"], "1.0.4")
        self.assertEqual(board.restart.call_count, 1)  # only for the first one: the start log restarts it by itself
        self.assertEqual(board.writes, 0)

    def test_install_gets_no_config_and_sends_no_reports(self):
        app.save_display("", FORM)
        process = mock.Mock(stdout=iter(["Writing at 0x00010000... (50 %)\n"]), wait=lambda: 0)
        with mock.patch.object(app.subprocess, "Popen", return_value=process) as popen, \
                mock.patch.object(app, "find_pio", return_value="pio"):
            app.install_software("cyd_ili9341", "fake", mock.Mock())
        self.assertEqual(popen.call_args.kwargs["env"]["PLATFORMIO_SETTING_ENABLE_TELEMETRY"], "No")
        for secret in ("odd#pass", "faketoken999", "Fake Net"):
            self.assertNotIn(secret, repr(popen.call_args))

    @unittest.skipUnless(importlib.util.find_spec("cryptography"), "needs cryptography")
    def test_signature(self):
        folder = Path(__file__).parent / "test_release"  # 1.0.7's, public
        manifest, signature = (folder / "manifest.json").read_bytes(), (folder / "manifest.sig").read_bytes()
        self.assertTrue(app.signed_by_us(manifest, signature))
        self.assertFalse(app.signed_by_us(manifest.replace(b"1.0.7", b"1.0.9"), signature))
        self.assertFalse(app.signed_by_us(manifest, b"junk"))

    def test_newer_setup_program(self):
        ours = app.from_version_h("FW_VERSION")
        asked = []

        def github(version, program=True):
            def get(request, timeout):
                asked.append(request.full_url)
                if request.full_url.endswith("manifest.json"):
                    if version is None:
                        raise urllib.error.URLError("offline")
                    return io.BytesIO(json.dumps({"version": version}).encode())
                if not program:
                    raise urllib.error.HTTPError(request.full_url, 404, "Not Found", {}, None)
                return io.BytesIO(b"")
            return get
        self.assertEqual(app.app_update(github("99.0.0")), {})  # on the Mac it comes with the project
        self.assertEqual(asked, [])
        with mock.patch.object(usb, "FROZEN", True):
            new = app.app_update(github("99.0.0"))
            self.assertEqual((new["version"], new["published"]), (ours, "99.0.0"))
            self.assertRegex(new["link"], r"^https://github\.com/shemunkee/.+/latest/download/Display-Setup-Windows\.exe$")
            self.assertEqual(app.app_update(github("99.0.0", program=False))["link"], "")  # GitHub is still building it
            for version in (ours, "0.0.1"):
                self.assertEqual(app.app_update(github(version)), {"version": ours, "published": version, "newer": False, "link": ""})
            self.assertIsNone(app.app_update(github(None))["published"])

    def test_page_keeps_secrets_from_the_browser(self):
        page = app.PAGE.read_text(encoding="utf-8")
        self.assertNotIn("type:'password'", page)  # browsers offer to save and sync those
        self.assertNotIn('type="password"', page)
        self.assertNotRegex(page, r"https?://")

    def test_chip_names(self):
        board = object.__new__(usb.Board)
        board.python, board.port = "python", "fake"
        for text, chip in (("ESP32-D0WD-V3 (revision v3.1)", "ESP32"), ("ESP32-S3 (QFN56) (revision v0.2)", "ESP32-S3")):
            done = mock.Mock(returncode=0, stdout=f"Chip type:          {text}\n", stderr="")
            with mock.patch.object(usb.subprocess, "run", return_value=done):
                board.esptool("read-mac")
            self.assertEqual(board.chip, chip)

    def test_server_only_answers_its_own_page(self):
        app.save_display("", FORM)
        server = app.make_server()
        threading.Thread(target=server.serve_forever).start()
        self.addCleanup(server.server_close)
        self.addCleanup(server.shutdown)
        host = f"127.0.0.1:{server.server_port}"

        def ask(method, path, headers):
            c = http.client.HTTPConnection("127.0.0.1", server.server_port, timeout=5)
            c.request(method, path, body="{}" if method == "POST" else None, headers=headers)
            reply = c.getresponse()
            return reply.status, reply.read().decode()
        self.assertEqual(server.server_address[0], "127.0.0.1")
        self.assertEqual(ask("GET", "/", {"Host": "evil.example"})[0], 404)
        self.assertEqual(ask("POST", "/displays", {})[0], 403)
        self.assertEqual(ask("POST", "/displays", {"Host": "evil.example", "X-Setup-Key": server.key})[0], 403)
        status, page = ask("GET", "/", {"Host": host})
        self.assertEqual(status, 200)
        self.assertNotIn(server.key, page)
        status, body = ask("POST", "/displays", {"X-Setup-Key": server.key})
        self.assertEqual(status, 200)
        self.assertIn("faketoken999", body)
        self.assertNotIn("faketoken999", page)


if __name__ == "__main__":
    unittest.main()
