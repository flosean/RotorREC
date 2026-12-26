"""Wire compatibility, retry, package validation and host-side failure checks."""
import hashlib
import importlib.util
import io
import json
from pathlib import Path
import struct
import tempfile
import types
import unittest
from unittest.mock import Mock, patch
import zipfile

spec = importlib.util.spec_from_file_location("manager", Path(__file__).parents[1] / "tools/rotorrec_manager.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


def image():
    data = bytearray(1536)
    data[0] = 0xe9
    struct.pack_into("<H", data, 12, 5)
    struct.pack_into("<I", data, 32, 0xabcd5432)
    data[48:53] = b"1.1.0"
    data[80:112] = b"rotorrec_esp32c3".ljust(32, b"\0")
    data[176:208] = hashlib.sha256(b"elf").digest()
    return bytes(data)


class FakePort:
    def __init__(self, error=0, drop=False):
        self.requests = []
        self.output = b""
        self.error = error
        self.drop = drop

    def write(self, data):
        self.requests.append(data)
        cmd, session, sequence, payload = m.Parser().feed(data)[0]
        reply = m.encode(cmd | 0x80, session, sequence, struct.pack("<I", self.error) + b"ok")
        self.output += b"$X>noise" + (b"" if self.drop and len(self.requests) == 1 else reply)

    def read(self, size):
        out, self.output = self.output[:7], self.output[7:]
        return out


class UpdatePort:
    """A peripheral model; tests the real host client across reboot and ACK loss."""
    def __init__(self):
        self.output = b""
        self.data = bytearray()
        self.cache = {}
        self.committed = False
        self.aborted = False
        self.version = "1.0.0"
        self.elf = "old"
        self.lost_data_ack = False

    def write(self, wire):
        if wire in self.cache:
            self.output += self.cache[wire]
            return
        cmd, session, sequence, payload = m.Parser().feed(wire)[0]
        data = b""
        if cmd in (m.HELLO, m.INFO):
            data = json.dumps(dict(product="RotorREC", protocol=1, layout=1,
                board="rotorrec_esp32c3", capacity=4096, pending_verify=0,
                version=self.version, elf_sha256=self.elf)).encode()
        elif cmd == m.BEGIN:
            self.expected = struct.unpack("<II32s32s32s", payload)
        elif cmd == m.DATA:
            assert struct.unpack_from("<I", payload)[0] == len(self.data)
            self.data.extend(payload[4:])
        elif cmd == m.END:
            assert len(self.data) == self.expected[0]
            assert hashlib.sha256(self.data).digest() == self.expected[4]
            self.committed = True
        elif cmd == m.REBOOT:
            assert self.committed
            meta = m.image_metadata(self.data)
            self.version, self.elf = meta["version"], meta["elf_sha256"]
        elif cmd == m.ABORT:
            self.aborted = True
        reply = m.encode(cmd | 0x80, session, sequence, b"\0" * 4 + data)
        self.cache[wire] = reply
        if cmd == m.DATA and not self.lost_data_ack:
            self.lost_data_ack = True
        else:
            self.output += reply

    def read(self, size):
        data, self.output = self.output[:size], self.output[size:]
        return data


class Checks(unittest.TestCase):
    def test_uart_direction_capability_and_readback(self):
        client = Mock()
        current = dict(diagnostics=dict(uart_direction=1, saved_uart_direction=1, wait="No sample"))
        for info, choice in [({}, "auto"), (current, "gpio0"), (dict(diagnostics={}), "standard")]:
            with self.assertRaises(ValueError):
                m.set_uart_direction(client, info, choice)
        client.request.assert_not_called()
        for mode, choice in enumerate(m.UART_DIRECTIONS):
            client.info.return_value = dict(diagnostics=dict(current["diagnostics"], saved_uart_direction=mode))
            self.assertEqual(m.set_uart_direction(client, current, choice), client.info.return_value)
            client.request.assert_called_with(25, bytes([mode]))
        client.info.return_value = current
        with self.assertRaisesRegex(ValueError, "verify"):
            m.set_uart_direction(client, current, "auto")
        current["diagnostics"].update(wake_result="Already awake", wake_broadcasts=0,
                                      status_recovery="Fresh status after reconnect")
        report = m.describe_status(dict(current, camera=1))
        for text in ("Next startup standard", "Already awake", "Broadcasts sent 0", "Fresh status after reconnect"):
            self.assertIn(text, report)

    def test_settings_help_and_range_errors_are_readable(self):
        args = ["rotorrec_manager.py", "--port", "FAKE", "settings"]
        with patch("sys.argv", args + ["--help"]), patch("sys.stdout", new_callable=io.StringIO) as output:
            with self.assertRaises(SystemExit) as exit_code:
                m.main()
            self.assertEqual(exit_code.exception.code, 0)
            self.assertIn("--low-remaining-seconds 0..3600", output.getvalue())
            self.assertLess(len(output.getvalue()), 3000)
        with patch.object(m, "run_device") as run:
            for option, invalid in (("--low-remaining-seconds", "3601"), ("--stop-delay-seconds", "-1"),
                                    ("--led-percent", "0"), ("--low-battery-percent", "NaN")):
                with patch("sys.argv", args + [option, invalid]), patch("sys.stderr", new_callable=io.StringIO) as err:
                    with self.assertRaises(SystemExit) as exit_code:
                        m.main()
                    self.assertEqual(exit_code.exception.code, 2)
                    self.assertIn("must be an integer", err.getvalue())
                    self.assertLess(len(err.getvalue()), 2000)
            run.assert_not_called()
            with patch("sys.argv", args + ["--low-remaining-seconds", "3600", "--led-percent", "1",
                                           "--no-gopro-auto-wake", "--user", "2", "--record-mode", "Combi"]):
                m.main()
            self.assertEqual(m._settings_changes(run.call_args.args[0]), {
                "low_remaining_seconds": 3600, "led_percent": 1, "gopro_auto_wake": False,
                "user_mode_id": 41, "record_mode": 3})
            for option, enabled in (("--action2-auto-video", True), ("--no-action2-auto-video", False)):
                with patch("sys.argv", args + [option]):
                    m.main()
                self.assertEqual(m._settings_changes(run.call_args.args[0]), {"action2_auto_video": enabled})

    def test_invalid_edits_do_not_open_the_fc_port(self):
        serial_port = Mock()
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=serial_port)):
            for args in [dict(action="settings", user=None), dict(action="settings", user=2, hilight_user=2),
                         dict(action="osd", rows=["{bad}", "", "", ""]), dict(action="reset", confirm=False)]:
                with self.subTest(args=args), self.assertRaises(ValueError):
                    m.run_device(m.argparse.Namespace(port="FAKE", direct=False, **args))
            serial_port.assert_not_called()

    def test_info_prints_one_status_and_exits(self):
        messages = []
        port = Mock()
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=port)), patch.object(m, "Client") as factory:
            factory.return_value.info.return_value = dict(product="RotorREC")
            m.run_device(m.argparse.Namespace(port="FAKE", direct=True, action="info"), log=messages.append)
            factory.return_value.request.assert_called_once_with(m.EXIT, timeout=.3, retries=1)
            port.return_value.close.assert_called_once()
        self.assertEqual([json.loads(s) for s in messages if s.startswith("{")], [dict(product="RotorREC")])

    def test_osd_layout_validation_and_readback(self):
        rows = ["{state}", "{battery} {remaining}", "TEST {format}", "{preset} {tags} {eis}"]
        self.assertEqual(m.decode_layout(m.encode_layout(rows)), rows)
        for row in ("{typo}", "{state", "}", "caf\u00e9", "X" * 64, "{mode}" * 9):
            with self.assertRaises(ValueError): m.encode_layout([row, "", "", ""])
        client = m.Client(types.SimpleNamespace())
        with patch.object(client, "info", side_effect=[{"osd_layout_version": 1}, {"saved_osd_layout": rows}]), \
             patch.object(client, "request") as request, patch.object(client, "reboot", return_value={"osd_layout": rows}):
            self.assertEqual(client.set_layout(rows)["osd_layout"], rows)
            self.assertEqual(request.call_args.args, (m.SET_OSD_LAYOUT, m.encode_layout(rows)))

    def test_action2_tokens_require_new_firmware(self):
        rows = ["{voltage}", "{bat_temp}", "{current}", "{space}/{total}"]
        self.assertEqual(m.decode_layout(m.encode_layout(rows)), rows)
        client = m.Client(FakePort())
        info = dict(osd_layout_version=1, saved_osd_layout=rows)
        client.info = lambda: info
        client.reboot = lambda: {"osd_layout": rows}
        with self.assertRaisesRegex(ValueError, "Action 2 telemetry"):
            client.set_layout(rows)
        self.assertEqual(client.port.requests, [])
        info["action2_controls"] = 1
        self.assertEqual(client.set_layout(rows)["osd_layout"], rows)

    def test_dji_wake_is_bound_to_verified_peer(self):
        client = Mock()
        peer = "1823170A01FE01"
        current = dict(camera=1, wake_peer=peer, dji_wake=0)
        for change in (dict(camera=2), dict(camera=4), dict(wake_peer=peer[:-1]+"0"),
                       dict(dji_wake=None), dict(profile_save_error=1)):
            with self.assertRaises(ValueError):
                m.set_dji_wake(client, {**current, **change}, peer, True)
        client.request.assert_not_called()
        client.info.return_value = dict(current, dji_wake=1)
        saved = m.set_dji_wake(client, current, peer, True)
        client.request.assert_called_once_with(23, bytes.fromhex("01"+peer))
        client.info.return_value = current
        self.assertEqual(m.set_dji_wake(client, saved, peer, False), current)
        client.request.assert_called_with(23, bytes.fromhex("00"+peer))
        client.info.return_value = dict(saved, wake_peer=peer[:-1]+"0")
        with self.assertRaisesRegex(ValueError, "verify"):
            m.set_dji_wake(client, current, peer, True)

    def test_history_distinguishes_last_observations_and_current_state(self):
        history = dict(input="valid", user=0, armed=0, fc_age_s=12, request=0, request_age_s=15,
                       camera="standby", camera_age_s=0, issue="!NOT STOPPED", issue_age_s=10,
                       issue_warning="!CAM TOO HOT", osd="no_ack", ack_age_s=20)
        value = dict(camera=2, recording_valid=1, recording=0, telemetry=dict(history=history))
        self.assertNotIn("Module UART", m.describe_status(value))
        history.update(pending="review")
        self.assertIn("No automatic stop queued", m.describe_status(value))
        history.update(uart_tx=0, uart_rx=1, swapped=0, msp=0)
        self.assertIn("TX GPIO0 | RX GPIO1 | Standard | Management only", m.describe_status(value))
        history.update(uart_tx=19, uart_rx=18, swapped=1, msp=1)
        self.assertIn("TX GPIO19 | RX GPIO18 | Swapped | Betaflight identified", m.describe_status(value))
        status = m.describe_status(value)
        for text in ("Standby", "USER low / disarmed (12 s ago)", "stop (15 s ago)", "ACK (20 s ago)",
                     "!NOT STOPPED (10 s ago) !CAM TOO HOT"):
            self.assertIn(text, status)
        value["telemetry"]["history"] = dict(fc_age_s=None, user=-1, armed=-1)
        self.assertNotIn("disarmed", m.describe_status(value))
        self.assertNotIn("History at refresh", m.describe_status(dict(camera=2, telemetry={})))

    def test_action2_telemetry_distinguishes_starting_and_storage(self):
        telemetry = dict(starting=1, remain_capacity=11176, total_capacity=22817, remain_time=740,
                         mode="VIDEO", parameters="4K30 16:9", battery_mv=4372, battery_ma=-103, battery_temp_c10=-3)
        value = dict(camera=2, recording_valid=1, recording=0, telemetry=telemetry)
        status = m.describe_status(value)
        for text in ("Starting recording — awaiting camera confirmation", "Remaining 12:20",
                     "Storage 11176 MB free / 22817 MB total", "mode VIDEO", "4K30 16:9",
                     "Battery voltage 4372 mV", "Battery temp -0.3 °C", "Battery current -103 mA (experimental)"):
            self.assertIn(text, status)
        self.assertNotIn("Standby", status)
        self.assertNotIn("SD", status)
        self.assertIn("Recording start failed", m.describe_status(value | dict(record_result=3)))
        telemetry.update(starting=0, remain_capacity=0, total_capacity=None, warnings=4096,
                         battery_mv=None, battery_ma=0, battery_temp_c10=0)
        status = m.describe_status(value)
        self.assertIn("Standby", status)
        self.assertIn("Storage 0 MB", status)
        self.assertIn("Storage full", status)
        self.assertIn("0.0 °C", status)
        self.assertIn("0 mA", status)
        self.assertNotIn("None", status)
        self.assertNotIn("mV", status)

    def test_storage_preflight(self):
        for bit, reason in [(8192, "Check camera storage (zero free space)"),
                            (16384, "SD card busy"), (32768, "SD card changed")]:
            info = {"camera": 3, "phase": 7, "recording_valid": 1, "recording": 0,
                    "telemetry": {"warnings": bit, "remain_capacity": 0}}
            self.assertNotIn("New recordings are blocked", m.describe_status(info))
            info["telemetry"]["storage_block"] = 1
            self.assertIn("New recordings are blocked", m.describe_status(info))
            self.assertIn(reason, m.describe_status(info))

    def test_pilot_diagnostics_and_nano_windows(self):
        client = m.Client(types.SimpleNamespace())
        info = {"product": "RotorREC", "protocol": 1, "camera": 4, "diag_v": 1}
        diag = dict(wait="Hold the USER switch low for 200 ms", sample_age_s=12,
                    blocked="!INT FULL", blocked_age_s=18, stop="Standby confirmed",
                    stop_age_s=35, rec_age_s=37, retry_age_s=None,
                    nano_0280=dict(at_17="0001FE07", at_29="FFFF0123"))
        with patch.object(client, "request", side_effect=[json.dumps(info), json.dumps(diag)]) as req:
            value = client.info()
        self.assertEqual([c.args[0] for c in req.call_args_list], [m.INFO, 24])
        self.assertEqual(value["diagnostics"], diag)
        status = m.describe_status(value)
        for item in ["low for 200 ms (12 s ago)", "!INT FULL (18 s ago)", "Standby confirmed (35 s ago)",
                     "Camera reported recording (37 s ago)", "Last start retry | no sample",
                     "+17 0001FE07 | +29 FFFF0123"]:
            self.assertIn(item, status)

    def test_telemetry_reply_and_warning_text(self):
        client = m.Client(types.SimpleNamespace())
        with patch.object(client, "request", side_effect=[json.dumps({"product": "RotorREC", "protocol": 1,
                "telemetry_version": 1}), json.dumps({"record_time": 70000, "record_time_estimated": 1,
                "remain_time": None, "remain_capacity": 0, "warnings": 9})]) as request:
            value = client.info(hello=True)
        self.assertEqual([c.args[0] for c in request.call_args_list], [m.HELLO, m.TELEMETRY])
        text = m.describe_status(value)
        self.assertIn("REC ~1166:40", text)
        self.assertIn("Remaining Unknown", text)
        self.assertIn("SD 0 MB", text)
        self.assertIn("No SD card; SD write speed error", text)

    def test_cli_fragmented_comment_is_not_a_prompt(self):
        for split in (b"#", b"# ", b"version\r\n#", b"version\r\n# "):
            with self.subTest(split=split):
                output = split + (b" Betaflight / STM32\r\n# " if split.endswith(b"#")
                                  else b"Betaflight / STM32\r\n# ")
                chunks = iter((split, output[len(split):], b""))
                port = types.SimpleNamespace(write=lambda _: None,
                                             read=lambda _: next(chunks, b""))
                self.assertEqual(m.cli_response(port, b"version"), output.decode())

    def test_update_recovers_lost_commit_ack_by_verifying_boot(self):
        clock = [0.0]

        class LostEndPort(UpdatePort):
            def __init__(self):
                super().__init__()
                self.last_end = None
                self.commands = []

            def write(self, wire):
                cmd, _, _, _ = m.Parser().feed(wire)[0]
                self.commands.append(cmd)
                if self.last_end is not None and clock[0] - self.last_end >= 30:
                    meta = m.image_metadata(self.data)
                    self.version, self.elf = meta["version"], meta["elf_sha256"]
                    self.last_end = None
                    self.cache.clear()
                if cmd == m.END:
                    super().write(wire)
                    self.output = b""  # Commit succeeds but every END reply is lost.
                    self.last_end = clock[0]
                elif self.last_end is None:
                    super().write(wire)
                # The committed device ignores a different session until expiry.

            def read(self, size):
                clock[0] += .1
                return super().read(size)

        port = LostEndPort()
        client = m.Client(port)
        with patch.object(m.time, "monotonic", side_effect=lambda: clock[0]), \
             patch.object(m.time, "sleep", side_effect=lambda seconds: clock.__setitem__(0, clock[0] + seconds)):
            client.info(hello=True)
            result = client.update(m.image_metadata(image()), image(), progress=lambda _: None)
        self.assertEqual(result["elf_sha256"], m.image_metadata(image())["elf_sha256"])
        self.assertTrue(port.committed)
        self.assertNotIn(m.ABORT, port.commands)
        self.assertNotIn(m.REBOOT, port.commands)

    def test_nano_requires_capability_and_explicit_selection(self):
        args = m.argparse.Namespace(action="camera", camera="nano", port="FAKE", direct=True)
        port = types.SimpleNamespace(open=lambda: None, close=lambda: None)
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=lambda **kw: port)), \
             patch.object(m, "Client") as factory:
            client = factory.return_value
            client.info.return_value = dict(camera=2)
            with self.assertRaisesRegex(ValueError, "Update QuadREC"):
                m.run_device(args, log=lambda _: None)
            self.assertEqual(client.request.call_args.args, (m.EXIT,))
            self.assertEqual(client.request.call_count, 1)
            client.info.return_value = dict(camera=2, nano_capable=1)
            args.action = "pair"
            with self.assertRaisesRegex(ValueError, "Save the selected camera"):
                m.run_device(args, log=lambda _: None)
            args.action = "camera"
            client.reboot.return_value = dict(camera=4)
            m.run_device(args, log=lambda _: None)
            client.request.assert_any_call(m.SET_CAMERA, b"\x04")
            client.reboot.assert_called_once_with(camera=4)

    def test_nano_reboot_rejects_an_action2_fallback(self):
        client = m.Client(FakePort())
        client.info = lambda **kw: dict(camera=2, nano_capable=1)
        with self.assertRaisesRegex(RuntimeError, "Camera selection did not persist"):
            client.wait_for_boot(camera=m.CAMERAS["nano"])

    def test_nano_status_distinguishes_manual_wake_and_internal_storage(self):
        value = dict(camera=4, pairing_code=54, telemetry=dict(remain_capacity=0, warnings=2048))
        status = m.describe_status(value | dict(phase=4))
        self.assertIn("DJI Osmo Nano (experimental)", status)
        self.assertIn("Connecting Osmo Nano", status)
        self.assertIn("Wake Nano manually", status)
        self.assertIn("INT 0 MB", status)
        self.assertIn("Internal storage full", status)
        self.assertNotIn("Action 2", status)
        self.assertNotIn("SD", status)
        for phase in (3, 5):
            status = m.describe_status(value | dict(phase=phase))
            self.assertIn("Pairing code: 0054", status)
            self.assertIn("Vision Dock", status)
        self.assertIn("Connecting Action 2", m.describe_status(dict(camera=2, phase=4)))

    def test_targeted_pairing_and_scan(self):
        address = "AA:BB:CC:DD:EE:FF"
        cameras = [dict(name="Twin", address=address, type=t, rssi=-35-t) for t in (0, 1)]
        calls = []
        client = Mock()
        client.info.return_value = dict(phase=7)
        def request(cmd, payload=None):
            calls.append((cmd, payload))
            if cmd == m.NEARBY:
                return json.dumps(dict(id=789, state=next(states), cameras=cameras))
        client.request.side_effect = request
        args = types.SimpleNamespace(action="scan")
        states = iter(["waiting", "scanning", "ready"])
        with patch.object(m.time, "sleep"):
            messages = []
            m.select_camera(client, args, messages.append)
            self.assertIn(address + "/1", messages[1])
            self.assertEqual(calls[-1][0], m.CANCEL_SCAN)
            args.action = "pair"
            for args.address in ("", address, "BB:00:00:00:00:00/1"):
                states = iter(["ready"])
                with self.assertRaises(ValueError):
                    m.select_camera(client, args, messages.append)
            self.assertNotIn(m.CHOOSE, [c for c, _ in calls])
            args.address = address.lower() + "/1"
            for result in ("failed", "save_error", "saved"):
                states = iter(["ready", "queued", "pairing", result])
                if result == "saved":
                    self.assertEqual(m.select_camera(client, args, messages.append), dict(phase=7))
                else:
                    with self.assertRaises(ValueError):
                        m.select_camera(client, args, messages.append)
                self.assertEqual(calls[-4], (m.CHOOSE, struct.pack("<IB", 789, 1)))
            self.assertNotIn(m.PAIR, [c for c, _ in calls])

    def test_lost_scan_reply_does_not_reuse_sequence_for_cancel_or_exit(self):
        port, client = Mock(), Mock()
        client.info.return_value = dict(camera=3, telemetry=dict(picker_version=1))
        def request(command, **kwargs):
            if command == m.NEARBY:
                client.uncertain = True
                raise TimeoutError("lost reply")
        client.request.side_effect = request
        args = types.SimpleNamespace(action="scan", port="FAKE", direct=True)
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=lambda **kw: port)), \
             patch.object(m, "Client", return_value=client), self.assertRaisesRegex(TimeoutError, "lost reply"):
            m.run_device(args, log=lambda _: None)
        self.assertEqual([call.args[0] for call in client.request.call_args_list], [m.SCAN, m.NEARBY])
        port.close.assert_called_once()

    def test_legacy_firmware_rejects_specific_address_without_fallback(self):
        port, client = Mock(), Mock()
        client.info.return_value = dict(camera=3, phase=7)
        args = types.SimpleNamespace(action="pair", port="FAKE", direct=True, confirm=True, address="AA:BB:CC:DD:EE:FF/1")
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=lambda **kw: port)), \
             patch.object(m, "Client", return_value=client), self.assertRaisesRegex(ValueError, "Update QuadREC"):
            m.run_device(args, log=lambda _: None)
        client.request.assert_called_once_with(m.EXIT, timeout=.3, retries=1)
        port.close.assert_called_once()

    def test_pair_waits_for_slow_dji_handshake_and_closes_session(self):
        clock = [0]
        commands = []
        port = types.SimpleNamespace(open=lambda: None, close=lambda: commands.append("closed"))
        client = types.SimpleNamespace(
            info=lambda hello=False: dict(phase=7 if clock[0] >= 70 else 3, command_pending=0),
            request=lambda cmd, **kw: commands.append(cmd))
        args = m.argparse.Namespace(action="pair", port="FAKE", direct=True)
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=lambda **kw: port)), \
             patch.object(m, "Client", return_value=client), \
             patch.object(m.time, "monotonic", side_effect=lambda: clock[0]), \
             patch.object(m.time, "sleep", side_effect=lambda seconds: clock.__setitem__(0, clock[0] + seconds)):
            m.run_device(args, log=lambda _: None)
        self.assertEqual(clock[0], 70)
        self.assertEqual(commands, [m.PAIR, m.EXIT, "closed"])

    def test_gopro_search_requires_confirmation_and_reports_profile_errors(self):
        commands = []
        port = types.SimpleNamespace(open=lambda: None, close=lambda: None)
        client = types.SimpleNamespace(
            info=lambda hello=False: dict(camera=3, phase=7, command_pending=0, profile_save_error=int(not hello)),
            request=lambda cmd, **kw: commands.append(cmd))
        args = m.argparse.Namespace(action="pair", port="FAKE", direct=True)
        with patch.dict("sys.modules", serial=types.SimpleNamespace(Serial=lambda **kw: port)), \
             patch.object(m, "Client", return_value=client), patch.object(m.time, "sleep"):
            with self.assertRaisesRegex(ValueError, "pair --confirm"):
                m.run_device(args, log=lambda _: None)
            self.assertEqual(commands, [m.EXIT])
            args.confirm = True
            with self.assertRaisesRegex(ValueError, "profile not saved"):
                m.run_device(args, log=lambda _: None)
            self.assertEqual(commands, [m.EXIT, m.PAIR, m.EXIT])

    def test_settings_golden_and_validation(self):
        defaults = dict(gopro_auto_wake=True, hilight_user=0, action2_auto_video=False, user_mode_id=40, osd_lines=2, led_percent=5,
                        low_battery_percent=0, link_paused=False, owns_extra_lines=False)
        self.assertEqual(m.encode_settings(defaults), 0x01000050)
        self.assertEqual(m.encode_settings(defaults | dict(action2_auto_video=True)), 0x01080050)
        self.assertTrue(m.decode_settings(0x01080050)["action2_auto_video"])
        self.assertEqual(m.encode_settings(defaults | dict(hilight_user=2)), 0x01200050)
        self.assertEqual(m.decode_settings(0x01200050)["hilight_user"], 2)
        for bad in (1, 5, True, -1):
            with self.assertRaises(ValueError):
                m.encode_settings(defaults | dict(hilight_user=bad))
        self.assertEqual(m.decode_settings(0x01000050), defaults)
        for raw in (0, -1, 0x100000000, 0x02000050, 0x01000000, 0x01000054, True):
            with self.subTest(raw=raw), self.assertRaises(ValueError):
                m.decode_settings(raw)
        for change in (dict(user_mode_id=39), dict(osd_lines=3), dict(led_percent=0),
                       dict(led_percent=101), dict(low_battery_percent=101), dict(link_paused=1),
                       dict(user_mode_id=True), dict(action2_auto_video=1)):
            with self.subTest(change=change), self.assertRaises(ValueError):
                m.encode_settings(defaults | change)
        for user in range(40, 44):
            for lines in (2, 4):
                for percent in (1, 5, 25, 100):
                    for threshold in (0, 20, 100):
                        for pause in (False, True):
                            value = defaults | dict(user_mode_id=user, osd_lines=lines,
                                owns_extra_lines=lines == 4, led_percent=percent,
                                low_battery_percent=threshold, link_paused=pause)
                            self.assertEqual(m.decode_settings(m.encode_settings(value)), value)

    def test_settings_merge_and_verified_reboot(self):
        client = m.Client(FakePort())
        initial = dict(user_mode_id=43, osd_lines=4, led_percent=25,
                       low_battery_percent=20, link_paused=False, owns_extra_lines=True)
        raw = m.encode_settings(initial)
        client.info = lambda: dict(settings_raw=0x01000050, saved_settings_raw=raw)
        observed = []
        client.reboot = lambda **kw: observed.append(kw) or kw
        result = client.set_settings(osd_lines=2, link_paused=True)
        expected = m.encode_settings(initial | dict(osd_lines=2, link_paused=True))
        self.assertEqual(result, dict(settings_raw=expected))
        command, _, _, payload = m.Parser().feed(client.port.requests[0])[0]
        self.assertEqual((command, struct.unpack("<I", payload)[0]), (m.SET_SETTINGS, expected))
        self.assertTrue(m.decode_settings(expected)["owns_extra_lines"])

    def test_hilight_requires_capability_and_survives_other_changes(self):
        client = m.Client(FakePort())
        info = dict(settings_raw=0x01000050, control_raw=0x01400328)
        client.info = lambda: info
        client.reboot = lambda **kw: kw
        with self.assertRaises(ValueError): client.set_settings(hilight_user=2)
        info["gopro_controls"] = 1
        info.update(client.set_settings(hilight_user=2, gopro_auto_wake=False))
        self.assertEqual(client.set_settings(link_paused=True)["settings_raw"], 0x01A00058)
        with self.assertRaises(ValueError): client.set_settings(user_mode_id=41)

    def test_action2_auto_video_gated_and_preserved_across_cameras(self):
        client = m.Client(FakePort())
        info = dict(camera=2, settings_raw=0x01000050, control_raw=0x01400328)
        client.info = lambda: info
        client.reboot = lambda **kw: kw
        with self.assertRaisesRegex(ValueError, "Action 2 controls"):
            client.set_settings(action2_auto_video=True)
        info.update(saved_settings_raw=0x01080050)
        with self.assertRaisesRegex(ValueError, "Action 2 controls"):
            client.set_settings(link_paused=True)
        info.update(camera=4, action2_controls=1)
        with self.assertRaisesRegex(ValueError, "Select Action 2"):
            client.set_settings(action2_auto_video=False)
        self.assertEqual(client.port.requests, [])
        info.update(camera=2, saved_settings_raw=0x01A00050)
        result = client.set_settings(action2_auto_video=True)
        self.assertEqual(result, dict(settings_raw=0x01A80050, control_raw=0x01400328))
        self.assertIn("Action 2 auto video on", m.describe_status(info | result))
        info.update(camera=3, saved_settings_raw=result["settings_raw"])
        self.assertEqual(client.set_settings(link_paused=True)["settings_raw"], 0x01A80058)
        info.update(camera=2)
        self.assertEqual(client.set_settings(action2_auto_video=False)["settings_raw"], 0x01A00050)

    def test_settings_rejection_never_reboots(self):
        client = m.Client(FakePort(error=0x103))
        client.info = lambda: dict(settings_raw=0x01000050)
        client.reboot = lambda **kw: self.fail("Must not restart after rejecting settings")
        with self.assertRaises(m.DeviceError):
            client.set_settings(link_paused=True)
        client.port.requests.clear()
        client.info = lambda: dict(version="1.1.0")
        with self.assertRaisesRegex(ValueError, "update it first"):
            client.set_settings(osd_lines=4)
        self.assertEqual(client.port.requests, [])

    def test_reboot_detects_settings_loss(self):
        client = m.Client(FakePort())
        client.info = lambda **kw: dict(pending_verify=0, settings_raw=0x01000050)
        with self.assertRaisesRegex(RuntimeError, "Settings did not persist"):
            client.reboot(settings_raw=0x01040054)

    def test_pause_status_never_claims_standby(self):
        value = dict(phase=13, settings_raw=0x01000058, saved_settings_raw=0x01000058,
                     link_paused=1, recording_valid=0)
        result = m.describe_status(value)
        self.assertIn("Link Pause", result)
        self.assertIn("Recording status unavailable", result)
        self.assertNotIn("Standby", result)

    def test_status_distinguishes_busy_and_gopro_pairing(self):
        value = dict(camera=3, phase=3, recording_valid=0)
        self.assertNotIn("Pairing code", m.describe_status(value))
        self.assertIn("Pairing code: 0123", m.describe_status(value | dict(camera=1, pairing_code=123)))
        value.update(phase=7, recording_valid=1, recording=0, saving=1)
        self.assertIn("Camera busy / saving", m.describe_status(value))
        self.assertNotIn("Standby", m.describe_status(value))
        self.assertIn("Waiting for camera command", m.describe_status(value | dict(command_pending=1)))

    def test_extended_control_settings(self):
        control = dict(record_mode=0, stop_delay_seconds=5, auto_record=True, auto_stop=True,
                       low_remaining_seconds=0, heads_up_warnings=True)
        self.assertEqual(m.encode_control(control), 0x01400328)
        self.assertEqual(m.decode_control(0x01400328), control)
        for raw in (0, -1, True, 0x02000000, 0x01800000, 0x010000f8, 0x01000007):
            with self.assertRaises(ValueError):
                m.decode_control(raw)
        client = m.Client(FakePort())
        client.info = lambda: dict(settings_raw=0x01000050, control_raw=m.encode_control(control))
        client.reboot = lambda **expected: expected
        result = client.set_settings(record_mode=3, stop_delay_seconds=30, auto_stop=False)
        payload = m.Parser().feed(client.port.requests[0])[0][3]
        self.assertEqual(struct.unpack('<II', payload), (result['settings_raw'], result['control_raw']))
        self.assertEqual(m.decode_control(result['control_raw']), control | dict(record_mode=3, stop_delay_seconds=30, auto_stop=False))
        self.assertIn('not stopped recording', m.describe_status(dict(record_result=4)))
        client.info = lambda: dict(settings_raw=0x01000050)
        with self.assertRaises(ValueError):
            client.set_settings(record_mode=1)

    def test_packets(self):
        wire = m.encode(m.DATA, 0x12345678, 19, bytes(range(256)) * 4)
        for split in range(len(wire) + 1):
            parser = m.Parser()
            replies = parser.feed(wire[:split]) + parser.feed(wire[split:])
            self.assertEqual(replies, [(m.DATA, 0x12345678, 19, bytes(range(256)) * 4)])
        damaged = bytearray(wire); damaged[-1] ^= 1
        invalid = m.HEADER.pack(m.MAGIC, 1, m.DATA, 1, 0, 65535)
        self.assertEqual(len(m.Parser().feed(b"garbage" + damaged + invalid + wire + wire)), 2)

    def test_retry_identical(self):
        port = FakePort(drop=True)
        client = m.Client(port)
        self.assertEqual(client.request(m.PAIR, timeout=.002), b"ok")
        self.assertEqual(len(port.requests), 2)
        self.assertEqual(port.requests[0], port.requests[1])
        self.assertEqual(client.sequence, 1)

    def test_rejected_command_advances_sequence(self):
        port = FakePort(error=0x103)
        client = m.Client(port)
        with self.assertRaises(m.DeviceError):
            client.request(m.BEGIN)
        self.assertEqual(client.sequence, 1)
        self.assertEqual(len(port.requests), 1)

    def test_package(self):
        data = image()
        with tempfile.TemporaryDirectory() as folder:
            binary, output = Path(folder) / "app.bin", Path(folder) / "update.zip"
            binary.write_bytes(data)
            metadata = m.make_package(binary, output)
            self.assertEqual(metadata["product"], "RotorREC")
            self.assertEqual(m.load_package(output), (metadata, data))
            metadata["board"] = "rotorrec_esp32c6"
            with zipfile.ZipFile(output, "w") as package:
                package.writestr("app.bin", data)
                package.writestr("manifest.json", json.dumps(metadata))
            with self.assertRaises(ValueError):
                m.load_package(output)

    def test_wrong_image(self):
        with self.assertRaises(ValueError):
            m.image_metadata(b"factory")
        data = bytearray(image()); data[12] = 13
        with self.assertRaises(ValueError):
            m.image_metadata(data)

    def test_r4_is_distinct_from_other_c3_images(self):
        app = bytearray(image())
        app[80:112] = b"rotorrec_c3_mini_r4".ljust(32, b"\0")
        metadata = m.image_metadata(app)
        self.assertEqual(metadata["board"], "rotorrec_c3_mini_r4")
        for other in ("rotorrec_c3_mini_r1", "rotorrec_esp32c3"):
            client = m.Client(FakePort())
            client.info = lambda: dict(board=other, layout=1, capacity=999999)
            with self.assertRaises(ValueError):
                client.update(metadata, app)
            self.assertEqual(client.port.requests, [])

    def test_no_upload_to_wrong_board(self):
        client = m.Client(FakePort())
        client.info = lambda: dict(board="rotorrec_esp32c6", layout=1, capacity=999999)
        with self.assertRaises(ValueError):
            client.update(m.image_metadata(image()), image())
        self.assertEqual(client.port.requests, [])

    def test_reboot_detects_same_version_rollback(self):
        client = m.Client(FakePort())
        client.info = lambda **kw: dict(version="1.1.0", pending_verify=0, elf_sha256="old")
        with self.assertRaisesRegex(RuntimeError, "different image"):
            client.reboot(version="1.1.0", elf_sha256="new")

    def test_pending_boot_reset_restarts_handshake_and_detects_rollback(self):
        client = m.Client(FakePort())
        hellos = []

        def status(hello=False, **kw):
            hellos.append(hello)
            if len(hellos) == 1:
                client.sequence = 1
                return dict(pending_verify=1)
            if len(hellos) == 2:
                raise TimeoutError("pending image reset")
            return dict(pending_verify=0, version="1.1.0", elf_sha256="old")

        client.info = status
        with patch.object(m.time, "sleep"), self.assertRaisesRegex(RuntimeError, "different image"):
            client.wait_for_boot(version="1.1.0", elf_sha256="new")
        self.assertEqual(hellos, [True, False, True])

    def test_update_roundtrip_and_lost_ack(self):
        port = UpdatePort()
        client = m.Client(port)
        request = client.request
        client.request = lambda cmd, payload=b"", **kw: request(cmd, payload, timeout=.005)
        client.info(hello=True)
        result = client.update(m.image_metadata(image()), image(), progress=lambda _: None)
        self.assertEqual(result["version"], "1.1.0")
        self.assertTrue(port.committed)
        self.assertEqual(port.data, image())

    def test_cancel_never_commits(self):
        port = UpdatePort()
        client = m.Client(port)
        with self.assertRaisesRegex(RuntimeError, "cancelled"):
            client.update(m.image_metadata(image()), image(), cancelled=lambda: True)
        self.assertFalse(port.committed)
        self.assertTrue(port.aborted)
        self.assertEqual(port.data, b"")

    @patch.object(m.time, "sleep")
    def test_uart_formats(self, _sleep):
        for sample in json.loads(Path(__file__).with_name("uart_cases.json").read_text(encoding="utf8")):
            with self.subTest(name=sample["name"]):
                port = Mock()
                output = [b"# Betaflight / STM32\r\n# ", b"",
                          (sample["serial"].replace("\n", "\r\n") + "\r\n# ").encode(), b""]
                commands = [b"#", b"version\r\n", b"serial\r\n"]
                if "get" in sample:
                    commands.append((sample["get"] + "\r\n").encode())
                    output.extend([(sample["reply"] + "\r\n# ").encode(), b""])
                port.read.side_effect = output + [b"Forwarding"]
                if "target" in sample:
                    m.enter_passthrough(port, sample.get("uart"), log=lambda _: None)
                    commands.append(f"serialpassthrough {sample['target']} 115200 rxtx\r\n".encode())
                else:
                    with self.assertRaisesRegex(ValueError, "UART|MSP"):
                        m.enter_passthrough(port, sample.get("uart"), log=lambda _: None)
                self.assertEqual([call.args[0] for call in port.write.call_args_list], commands)

    def test_cli_does_not_probe_other_peripherals(self):
        class CLI:
            def __init__(self):
                self.output = b""; self.commands = []
            def write(self, data):
                self.commands.append(data)
                if data == b"version\r\n": self.output = b"# Betaflight / STM32 2025.12\r\n# "
                elif data == b"serial\r\n": self.output = b"serial 0 1 115200 0 0 0\r\nserial 1 64 115200 0 0 0\r\n# "
                elif data.startswith(b"serialpassthrough"): self.output = b"Forwarding, power cycle to exit"
            def read(self, size):
                data, self.output = self.output, b""; return data
            def reset_input_buffer(self): pass
        port = CLI()
        m.enter_passthrough(port, 1, log=lambda _: None)
        self.assertIn(b"serialpassthrough 0 115200 rxtx\r\n", port.commands)
        port = CLI()
        with self.assertRaises(ValueError):
            m.enter_passthrough(port, 2, log=lambda _: None)
        self.assertFalse(any(cmd.startswith(b"serialpassthrough") for cmd in port.commands))


class ResetAndRebootTests(unittest.TestCase):
    def test_extended_settings_actual_reboot_readback(self):
        client = m.Client(None)
        state = dict(product="RotorREC", protocol=1, settings_raw=0x01000050, control_raw=0x01400328)
        commands = []
        def request(command, payload=b"", **options):
            commands.append(command)
            if command == m.SET_SETTINGS:
                state["settings_raw"], state["control_raw"] = m.struct.unpack("<II", payload)
            return b""
        with patch.object(client, "info", side_effect=lambda **kw: dict(state)), patch.object(client, "request", side_effect=request):
            result = client.set_settings(record_mode=3, stop_delay_seconds=30)
            self.assertEqual(m.decode_control(result["control_raw"])["record_mode"], 3)
            self.assertIn(m.REBOOT, commands)
            with self.assertRaisesRegex(RuntimeError, "Recording settings"):
                client.reboot(control_raw=0x01400328)

    def test_reset_persisted_then_rebooted_and_old_firmware_rejected(self):
        client = m.Client(None)
        state = dict(reset_capable=1, reset_pending=0, storage_error=0, settings_raw=0x01000058)
        calls = []
        def request(command, payload=b"", **options):
            calls.append(command)
            if command == m.RESET: state["reset_pending"] = payload[0]
            elif command == m.REBOOT: state["reset_pending"] = 0
            return b""
        with patch.object(client, "info", side_effect=lambda **kw: dict(state)), patch.object(client, "request", side_effect=request):
            self.assertEqual(client.reset_device(1)["reset_pending"], 0)
            self.assertEqual(calls, [m.RESET, m.REBOOT])
            with self.assertRaises(ValueError): client.reset_device(True)
            state["reset_capable"] = 0
            with self.assertRaisesRegex(ValueError, "Update firmware"): client.reset_device(2)
            state.update(reset_capable=1, wifi_active=1)
            with self.assertRaisesRegex(ValueError, "Wi-Fi web"): client.reset_device(2)

if __name__ == "__main__":
    unittest.main()
