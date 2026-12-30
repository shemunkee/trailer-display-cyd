"""Tests for usb_setup.py, no board needed: python tools/test_usb_setup.py"""

import contextlib
import io
import struct
import tempfile
import unittest
from pathlib import Path
from unittest import mock

import usb_setup as u

CONF = """# test values only
name=Test Unit
wifi_ssid = Fake Net
wifi_password="pass#with=signs"
cerbo_address=
cerbo_port=
gx_username=
gx_password=fake-gx-pw
vrm_portal_id=ABC123FAKE
vrm_email=nobody@example.com
CYD_VRM_TOKEN=Token faketoken999
Garmin_VRM_TOKEN=othertoken888
"""
SIZE = 0x5000
MATRIX = struct.pack("<6f", 0.09, 0.001, -20, 0.002, 0.07, -15)


def blob(ns, key, data):
    return [u.make_item(ns, u.BLOB_DATA, key, struct.pack("<HHI", len(data), 0xFFFF, u.crc(data)), data),
            u.make_item(ns, 0x48, key, struct.pack("<IBB", len(data), 1, 0))]


def board_items():
    return [u.make_item(0, u.U8, "settings", b"\1"), u.make_item(1, u.U8, "bright", b"\x46"),
            u.make_item(0, u.U8, "net", b"\2"), u.make_value(2, "name", "Old"),
            u.make_value(2, "ap_pass", "abcdefghjk"), u.make_value(2, "hs_ssid", "old hotspot"),
            u.make_item(2, u.U8, "setup", b"\1"), u.make_value(2, "vrm_token", "oldtoken"),
            u.make_item(0, u.U8, "touch", b"\3"), *blob(3, "m", MATRIX), u.make_item(3, u.U8, "v", b"\1")]


def values():
    return u.check_values(u.parse_conf(CONF)[0])


class FakeBoard:
    mac, port, python, chip = "00:11:22:33:44:55", "fake", "python", "ESP32"

    def __init__(self, nvs, broken=False):
        entry = struct.pack("<HBBII", 0x50AA, 1, 2, 0x9000, SIZE) + b"nvs".ljust(20, b"\0")
        self.flash = {0x8000: entry.ljust(0xC00, b"\xff"), 0x9000: nvs}
        self.broken, self.writes = broken, 0

    def read(self, offset, size):
        if (offset, size) == (0x8000, 0x6000):  # table and saved values in one go
            return self.flash[0x8000].ljust(0x1000, b"\xff") + self.flash[0x9000]
        return self.flash[offset]

    def write(self, offset, data):
        self.writes += 1
        self.flash[offset] = b"\xff" * len(data) if self.broken else data


class Tests(unittest.TestCase):
    def test_switchbot_lines(self):
        def check(extra):
            return u.check_values(u.parse_conf(CONF + extra)[0])
        out = check("SwitchBot_Token=tok123\nSwitchBot_Key = key456\nSwitchBot_Sensors= Fridge , Freezer,\n")
        self.assertEqual((out["sb_token"], out["sb_key"], out["sb_names"]), ("tok123", "key456", "Fridge,Freezer"))
        self.assertEqual([check("")[k] for k in ("sb_token", "sb_key", "sb_names")], ["", "", ""])
        items = u.merge(board_items(), out)
        self.assertEqual(u.saved_values(items), out)
        self.assertEqual(u.saved_values(u.merge(items, check("")))["sb_token"], "")  # a config without it clears it
        for bad in ("SwitchBot_Token=tok123\n", "SwitchBot_Key=key456\n", "SwitchBot_Token=tok 123\nSwitchBot_Key=k\n",
                    "SwitchBot_Sensors=a,b,c,d,e,f\n", "SwitchBot_Sensors=" + "x" * 21 + "\n"):
            with self.assertRaises(u.SetupError) as e:
                check(bad)
            self.assertNotIn("123", str(e.exception))
            self.assertNotIn("456", str(e.exception))

    def test_usb_glitches_are_retried(self):
        bad = mock.Mock(returncode=2, stderr="", stdout="Reading\n\x1b[31mA fatal error occurred: Failed to enter flash "
                        "download mode (result was 0105: The format of the received message is invalid)\x1b[0m\n\x1b[0m")
        gone = mock.Mock(returncode=2, stdout="", stderr="Could not open fake, the port is busy or doesn't exist")
        good = mock.Mock(returncode=0, stdout="MAC: 00:11:22:33:44:55\nChip type: ESP32-D0WD-V3", stderr="")
        with mock.patch.object(u, "esptool_python", return_value="p"), mock.patch.object(u.time, "sleep"), \
                mock.patch.object(u.subprocess, "run") as run:
            board = u.Board("fake", ".")
            for results, calls in (([bad, bad, good], 3), ([good], 1)):
                run.reset_mock()
                run.side_effect = results
                board.esptool("read-mac")
                self.assertEqual((run.call_count, board.mac), (calls, "00:11:22:33:44:55"))
            for results, calls in (([bad] * 3, 3), ([gone], 1)):
                run.reset_mock()
                run.side_effect = results
                with self.assertRaises(u.UsbError) as e:
                    board.esptool("read-mac")
                self.assertEqual(run.call_count, calls)
                self.assertNotIn("\x1b", str(e.exception))

    def test_config(self):
        raw, ignored = u.parse_conf(CONF)
        self.assertEqual(ignored, ["Garmin_VRM_TOKEN"])
        v = u.check_values(raw)
        self.assertEqual(v["wf_pass"], "pass#with=signs")
        self.assertEqual((v["mq_host"], v["mq_port"]), ("venus.local", 1883))
        self.assertEqual((v["portal"], v["vrm_token"]), ("abc123fake", "faketoken999"))

    def test_config_errors_hide_values(self):
        for bad in ("wifi_ssid=", "wifi_ssid=n\nwifi_password=short7!", "wifi_ssid=n\ncerbo_port=99999", "wifi_ssid=n\ncerbo_address=venus-HQ123-abc",
                    "wifi_ssid=n\nname=bad_name!", "sekrit-line", "vrm_token=aaa1\nCYD_VRM_TOKEN=bbb2"):
            with self.assertRaises(u.SetupError) as e:
                u.check_values(u.parse_conf(bad)[0])
            for text in ("HQ123", "short7!", "99999", "bad_name!", "sekrit", "aaa1", "bbb2"):
                self.assertNotIn(text, str(e.exception))

    def test_only_setup_values_change(self):
        old = board_items()
        new = u.parse_nvs(u.build_nvs(u.merge(old, values()), SIZE))
        kept = {i.raw for i in new}
        for item in old:
            changed = item.ns == 2 and item.key in ("name", "hs_ssid", "setup", "vrm_token")
            self.assertEqual(item.raw in kept, not changed, item.key)
        self.assertTrue(u.has_calibration(new))
        self.assertEqual(u.saved_name(new), "Test Unit")

    def test_empty_storage(self):
        new = u.merge(u.parse_nvs(b"\xff" * SIZE), values())
        self.assertEqual(u.saved_name(u.parse_nvs(u.build_nvs(new, SIZE))), "Test Unit")

    def test_several_pages_and_full(self):
        many = [u.make_value(1, f"k{i}", "x" * 300) for i in range(30)]
        self.assertEqual([i.raw for i in u.parse_nvs(u.build_nvs(many, SIZE))], [i.raw for i in many])
        with self.assertRaises(u.SetupError):
            u.build_nvs(many * 2, SIZE)

    def test_erased_and_newer_entries(self):
        image = bytearray(u.build_nvs([u.make_value(1, "a", "old"), u.make_value(1, "a", "new"),
                                       u.make_value(1, "b", "gone")], SIZE))
        image[33] = 0xF0  # entries 4 and 5, "b", marked erased
        self.assertEqual([(i.key, i.payload) for i in u.parse_nvs(bytes(image))], [("a", b"new\0")])

    def test_damage_is_refused(self):
        image = bytearray(u.build_nvs(board_items(), SIZE))
        image[64 + 40] ^= 1
        with self.assertRaises(u.SetupError):
            u.parse_nvs(bytes(image))

    def run_update(self, board, folder, **kw):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            kw.setdefault("confirm", lambda _: "y")
            result = u.update_board(board, values(), backup_dir=Path(folder), **kw)
        for secret in ("Fake Net", "pass#with", "fake-gx", "abc123", "nobody@", "faketoken", "oldtoken", "abcdefghjk"):
            self.assertNotIn(secret, out.getvalue())
        return result

    def test_update(self):
        with tempfile.TemporaryDirectory() as folder:
            start = u.build_nvs(board_items(), SIZE)
            for kw in ({"dry_run": True}, {"confirm": lambda _: ""}):
                board = FakeBoard(start)
                self.assertFalse(self.run_update(board, folder, **kw))
                self.assertEqual(board.writes, 0)
            self.assertTrue(self.run_update(board, folder))
            self.assertEqual(list(Path(folder).iterdir()), [])

    def test_failed_write_keeps_backup(self):
        with tempfile.TemporaryDirectory() as folder:
            start = u.build_nvs(board_items(), SIZE)
            with self.assertRaises(u.SetupError):
                self.run_update(FakeBoard(start, broken=True), folder)
            backup, = Path(folder).iterdir()
            self.assertEqual(backup.read_bytes(), start)
            self.assertEqual(backup.stat().st_mode & 0o077, 0)


if __name__ == "__main__":
    unittest.main()
