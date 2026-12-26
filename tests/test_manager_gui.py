"""Hidden Tk regression: connection locking, queued status and failure recovery."""
import importlib.util
import json
from pathlib import Path
import threading
import time
import tkinter as tk
from tkinter import ttk
import unittest
from unittest.mock import patch

spec = importlib.util.spec_from_file_location("manager", Path(__file__).parents[1] / "tools/rotorrec_manager.py")
m = importlib.util.module_from_spec(spec)
spec.loader.exec_module(m)


class ManagerGuiTests(unittest.TestCase):
    def test_status_connection_lock_and_failure_recovery(self):
        root = tk.Tk()
        root.withdraw()
        release = threading.Event()
        entered = threading.Event()
        calls = []

        def device(args, log, passthrough, cancelled):
            calls.append(args)
            entered.set()
            if not release.wait(3):
                raise RuntimeError("test worker timeout")
            if len(calls) == 2 or args.action == "update":
                raise RuntimeError("injected transport failure")
            passthrough()
            value = {"camera": 3, "settings_raw": m.encode_settings(dict(user_mode_id=42, osd_lines=4,
                led_percent=25, low_battery_percent=20, link_paused=False, owns_extra_lines=True))}
            if len(calls) >= 3:
                value["diagnostics"] = dict(wait="No sample", uart_direction=0,
                    saved_uart_direction=m.UART_DIRECTIONS.index(getattr(args, "direction", "auto")))
                value.update(gopro_controls=1, action2_controls=1, nano_capable=1, control_raw=0x01400328, reset_capable=1, reset_pending=0,
                    osd_layout_version=1, saved_osd_layout=['{state}', '', '', ''])
            if args.action in ("camera", "settings"):
                value["camera"] = m.CAMERAS[args.camera]
            if args.action == "dji-wake" or value["camera"] == 1:
                value.update(camera=1, wake_peer="1823170A01FE01", dji_wake=int(getattr(args, "wake", "") == "on"))
            if getattr(args, "action2_auto_video", False):
                value["settings_raw"] |= 1 << 19
            if args.action in ("scan", "pair"):
                value["camera"] = m.CAMERAS[args.camera]
                value["telemetry"] = dict(picker_version=1)
                log(json.dumps(value))
                if args.action == "scan":
                    args.on_scan([dict(name="Twin", address=prefix + ":11:22:33:44:55", type=1, rssi=-50)
                                  for prefix in ["AA", "BB"]])
            log(json.dumps(value))

        def widgets(parent):
            for child in parent.winfo_children():
                yield child
                yield from widgets(child)

        def pump_until(predicate):
            deadline = time.monotonic() + 3
            while not predicate() and time.monotonic() < deadline:
                root.update()
                time.sleep(.01)
            self.assertTrue(predicate(), "GUI completion timeout")

        def exercise():
            all_widgets = list(widgets(root))
            combos = [w for w in all_widgets if isinstance(w, ttk.Combobox)]
            peers = combos.pop()
            port, camera, user, osd, led, battery = combos[:6]
            auto_wake, auto_video = combos[-2:]
            uart = next(w for w in all_widgets if isinstance(w, ttk.Entry) and not isinstance(w, ttk.Combobox))
            direct = next(w for w in all_widgets if isinstance(w, ttk.Checkbutton))
            buttons = {w.cget("text"): w for w in all_widgets if isinstance(w, ttk.Button)}
            output = next(w for w in all_widgets if isinstance(w, tk.Text))
            self.assertTrue(buttons["Cancel update"].instate(["disabled"]))
            port.set("FAKE_A")
            buttons["Save settings & restart"].invoke()
            self.assertEqual(calls, [])
            self.assertIn("Read status on this connection", output.get("1.0", "end"))
            buttons["Read status"].invoke()
            self.assertTrue(entered.wait(1))
            for control in (*combos, peers, uart, direct):
                self.assertEqual(str(control.cget("state")), "disabled")
            self.assertTrue(all(button.instate(["disabled"]) for button in buttons.values()))
            buttons["Read status"].invoke()
            self.assertEqual(len(calls), 1)
            release.set()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual([w.get() for w in (user, osd, led, battery)], ["3", "4", "25", "20"])
            self.assertEqual(camera.get(), "gopro")
            self.assertTrue(buttons["UART direction"].instate(["disabled"]))
            for control in combos[6:]:
                self.assertEqual(str(control.cget("state")), "disabled") # old firmware cannot accept new controls
            self.assertTrue(root.getvar(direct.cget("variable")))
            for control in (camera, user, osd):
                self.assertEqual(str(control.cget("state")), "readonly")
            for control in (port, uart, led, battery, direct):
                self.assertEqual(str(control.cget("state")), "normal")
            # A change without key events (e.g. mouse paste) still invalidates the old status.
            port.set("FAKE_B")
            self.assertFalse(root.getvar(direct.cget("variable")))
            buttons["Save settings & restart"].invoke()
            self.assertEqual(len(calls), 1)
            entered.clear()
            release.clear()
            buttons["Read status"].invoke()
            self.assertTrue(entered.wait(1))
            release.set()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertIn("injected transport failure", output.get("1.0", "end"))
            self.assertEqual(calls[1].port, "FAKE_B")
            self.assertEqual(str(camera.cget("state")), "readonly")
            buttons["Save settings & restart"].invoke()
            self.assertEqual(len(calls), 2)
            buttons["Factory reset"].invoke()
            self.assertEqual(len(calls), 2) # new port still has no confirmed reset capability
            buttons["Read status"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual(len(calls), 3)
            for control in combos[6:-1]: self.assertNotEqual(str(control.cget("state")), "disabled")
            self.assertTrue(auto_video.instate(["disabled"]))
            combos[9].set("3601")
            buttons["Save settings & restart"].invoke()
            self.assertEqual(len(calls), 3)
            self.assertIn("low remaining seconds", output.get("1.0", "end"))
            combos[9].set("0")
            with patch("tkinter.filedialog.asksaveasfilename", return_value="fake.json"), \
                 patch.object(Path, "write_text", side_effect=PermissionError("read only")):
                buttons["Export diagnostics"].invoke()
                self.assertIn("Could not export diagnostics: read only", output.get("1.0", "end"))
            buttons["Edit OSD"].invoke()
            popup = root.grab_current()
            self.assertIsInstance(popup, tk.Toplevel)
            self.assertTrue(any("{bat_temp}" in w.cget("text") for w in widgets(popup) if isinstance(w, ttk.Label)))
            first = next(w for w in widgets(popup) if isinstance(w, ttk.Entry))
            first.insert("end", "{unsupported}")
            with patch("tkinter.messagebox.showerror") as error:
                next(w for w in widgets(popup) if isinstance(w, ttk.Button)).invoke()
                self.assertIs(error.call_args.kwargs["parent"], popup)
                self.assertEqual(len(calls), 3)
            popup.destroy()
            with patch("tkinter.messagebox.askyesno", return_value=False):
                buttons["Pair camera"].invoke()
                buttons["Factory reset"].invoke()
                self.assertEqual(len(calls), 3)
            with patch("tkinter.messagebox.askyesno", return_value=True):
                buttons["Remove all camera pairings"].invoke()
                pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual((calls[-1].action, calls[-1].scope, calls[-1].confirm), ("reset", "pairings", True))
            self.assertIn("nano", camera.cget("values"))
            camera.set("nano")
            buttons["Save camera & restart"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual((calls[-1].action, calls[-1].camera, camera.get()), ("camera", "nano", "nano"))
            self.assertIn("DJI Osmo Nano (experimental)", output.get("1.0", "end"))
            self.assertTrue(auto_wake.instate(["disabled"]))
            self.assertTrue(auto_video.instate(["disabled"]))
            buttons["Save settings & restart"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertFalse(hasattr(calls[-1], "action2_auto_video"))
            camera.set("action2")
            self.assertTrue(auto_video.instate(["disabled"]))
            buttons["Save camera & restart"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertTrue(auto_video.instate(["readonly", "!disabled"]))
            self.assertEqual(auto_video.get(), "Off")
            auto_video.set("On")
            buttons["Save settings & restart"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertTrue(calls[-1].action2_auto_video)
            self.assertEqual(auto_video.get(), "On")
            self.assertIn("Action 2 auto video on", output.get("1.0", "end"))
            buttons["Scan nearby"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual(peers.current(), -1)
            buttons["Pair camera"].invoke()
            self.assertEqual(calls[-1].action, "scan")
            peers.current(1)
            buttons["Pair camera"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual(calls[-1].address, "BB:11:22:33:44:55/1")
            self.assertEqual(peers.current(), -1)
            wake = buttons["Enable DJI wake"]
            self.assertTrue(wake.instate(["disabled"]))
            camera.set("dji-rsdk")
            buttons["Save camera & restart"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertTrue(wake.instate(["!disabled"]))
            with patch("tkinter.messagebox.askyesno", return_value=False):
                wake.invoke()
                self.assertEqual(calls[-1].action, "camera")
            with patch("tkinter.messagebox.askyesno", return_value=True):
                wake.invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual((calls[-1].peer, calls[-1].wake), ("1823170A01FE01", "on"))
            self.assertEqual(wake.cget("text"), "Disable DJI wake")
            wake.invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual(calls[-1].wake, "off")
            with patch("tkinter.simpledialog.askstring", return_value="reversed"):
                buttons["UART direction"].invoke()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertEqual((calls[-1].action, calls[-1].direction), ("uart-direction", "reversed"))
            entered.clear()
            release.clear()
            with patch("tkinter.filedialog.askopenfilename", return_value="fake.zip"):
                buttons["Update firmware"].invoke()
            self.assertTrue(entered.wait(1))
            self.assertTrue(buttons["Cancel update"].instate(["!disabled"]))
            release.set()
            pump_until(lambda: str(port.cget("state")) == "normal")
            self.assertTrue(buttons["Cancel update"].instate(["disabled"]))
            # Failed reboot verification cannot authorize edits using the previous firmware.
            count = len(calls)
            buttons["Save settings & restart"].invoke()
            self.assertEqual(len(calls), count)
            self.assertTrue(root.getvar(direct.cget("variable")))
            uart.insert(0, "2")
            self.assertFalse(root.getvar(direct.cget("variable")))

        try:
            with patch("tkinter.Tk", return_value=root), patch.object(root, "mainloop", exercise), \
                 patch("serial.tools.list_ports.comports", return_value=[]), patch.object(m, "run_device", device):
                m.gui()
        finally:
            release.set()
            root.destroy()


if __name__ == "__main__":
    unittest.main()
