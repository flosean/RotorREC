"""RotorREC serial management. Only pyserial is required; GUI uses stdlib tkinter."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import secrets
import struct
import time
import zipfile
import zlib

MAGIC = b"RREC"
HEADER = struct.Struct("<4sBBIIH")
HELLO, INFO, SET_CAMERA, PAIR, BEGIN, DATA, END, ABORT, REBOOT, EXIT = range(1, 11)
SET_SETTINGS = 11
TELEMETRY = 12
OSD_LAYOUT, SET_OSD_LAYOUT = 13, 14
RESET = 18
SCAN, NEARBY, CHOOSE, CANCEL_SCAN = range(19, 23)
DJI_WAKE = 23
DIAGNOSTICS = 24
SET_UART_DIRECTION = 25
UART_DIRECTIONS = ("auto", "standard", "reversed")
OSD_TOKENS = "{state} {battery} {elapsed} {remaining} {format} {space} {mode} {preset} {tags} {eis}"
ACTION2_TOKENS = "{voltage} {bat_temp} {current} {total}"
OSD_TOKEN = re.compile("|".join(map(re.escape, OSD_TOKENS.split() + ACTION2_TOKENS.split())))
CAMERAS = {"action2": 2, "dji-rsdk": 1, "gopro": 3, "nano": 4}
ACTION2_HINT = "On a recording request in photo standby, switch to video and verify before recording."
NANO_LABEL = "DJI Osmo Nano (experimental)"
NANO_HINT = "Wake Nano manually. First pairing may require approval on the Vision Dock."
BOARDS = {"rotorrec_esp32c3": 5, "rotorrec_c3_mini_r1": 5, "rotorrec_c3_mini_r4": 5, "rotorrec_esp32c6": 13}
RECORD_MODES = {"USER": 0, "ARM": 1, "Button": 2, "Combi": 3, "Off": 4}
MODE_NAMES = {number: name for name, number in RECORD_MODES.items()}
CONTROL_KEYS = {"record_mode", "stop_delay_seconds", "auto_record", "auto_stop", "low_remaining_seconds", "heads_up_warnings"}
GOPRO_KEYS = {"gopro_auto_wake", "hilight_user"}
SETTINGS_KEYS = {"osd_lines", "led_percent", "low_battery_percent", "action2_auto_video"} | CONTROL_KEYS | GOPRO_KEYS
NUMERIC_LIMITS = {"led_percent": (1, 100), "low_battery_percent": (0, 100),
                  "stop_delay_seconds": (0, 30), "low_remaining_seconds": (0, 3600)}
MAX_PAYLOAD = 1040
PHASES = ("Starting", "Idle", "Searching", "Waiting for approval", "Connecting Action 2",
          "Approve pairing on the camera", "Waiting for camera status", "Connected",
          "Reconnecting", "Camera not found", "Unsupported camera services",
          "Pairing rejected", "Status subscription failed", "Link Pause — hold BOOT to resume")


def encode_layout(rows, *, action2_tokens=True):
    if not isinstance(rows, list) or len(rows) != 4:
        raise ValueError("OSD needs four rows")
    wire = bytearray(257)
    wire[0] = 1
    for i, row in enumerate(rows):
        if not isinstance(row, str) or len(row) > 63 or any(not 32 <= ord(c) <= 126 for c in row):
            raise ValueError("Each OSD row allows 63 ASCII characters and displays 16 cells")
        literal, count = OSD_TOKEN.subn("", row)
        if "{" in literal or "}" in literal or count > 8:
            raise ValueError("Unknown OSD token or more than eight tokens in one row")
        if not action2_tokens and any(token in row for token in ACTION2_TOKENS.split()):
            raise ValueError("Update firmware to use Action 2 telemetry tokens")
        wire[1 + i * 64:1 + i * 64 + len(row)] = row.encode("ascii")
    return bytes(wire)


def decode_layout(wire):
    if len(wire) != 257 or wire[0] != 1:
        raise ValueError("Invalid OSD layout version / length")
    rows = []
    for i in range(4):
        row = wire[1 + i * 64:65 + i * 64]
        if b"\0" not in row:
            raise ValueError("Unterminated OSD row")
        rows.append(row.split(b"\0", 1)[0].decode("ascii"))
    encode_layout(rows)
    return rows


def decode_settings(raw):
    if type(raw) is not int or raw < 0 or raw > 0xFFFFFFFF or raw & 0xFF000000 != 0x01000000:
        raise ValueError("Unsupported or invalid settings format")
    value = dict(gopro_auto_wake=not (raw & (1 << 23)), hilight_user=(raw >> 20) & 7,
                 action2_auto_video=bool(raw & (1 << 19)),
                 user_mode_id=40 + (raw & 3), osd_lines=4 if raw & 4 else 2,
                 link_paused=bool(raw & 8), led_percent=(raw >> 4) & 127,
                 low_battery_percent=(raw >> 11) & 127, owns_extra_lines=bool(raw & (1 << 18)))
    encode_settings(value)
    return value


def _valid_number(key, value):
    low, high = NUMERIC_LIMITS[key]
    return type(value) is int and low <= value <= high


def encode_settings(value):
    wake = value.get("gopro_auto_wake", True)
    if type(wake) is not bool:
        raise ValueError("Invalid GoPro auto wake value")
    auto_video = value.get("action2_auto_video", False)
    if type(auto_video) is not bool:
        raise ValueError("Invalid Action 2 auto video value")
    tag = value.get("hilight_user", 0)
    if type(tag) is not int or not 0 <= tag <= 4 or tag + 39 == value.get("user_mode_id"):
        raise ValueError("HiLight needs a separate USER 1-4 or 0 to disable")
    if (type(value.get("user_mode_id")) is not int or not 40 <= value["user_mode_id"] <= 43 or
            type(value.get("osd_lines")) is not int or value["osd_lines"] not in (2, 4) or
            type(value.get("link_paused")) is not bool or type(value.get("owns_extra_lines")) is not bool or
            not _valid_number("led_percent", value.get("led_percent")) or
            not _valid_number("low_battery_percent", value.get("low_battery_percent")) or
            (value["osd_lines"] == 4 and not value["owns_extra_lines"])):
        raise ValueError("Invalid USER, OSD, LED, battery threshold or pause setting")
    return (0x01000000 | (int(not wake) << 23) | (tag << 20) | (int(auto_video) << 19) |
            (value["user_mode_id"] - 40) | (4 if value["osd_lines"] == 4 else 0) |
            (8 if value["link_paused"] else 0) | (value["led_percent"] << 4) |
            (value["low_battery_percent"] << 11) | (int(value["owns_extra_lines"]) << 18))


def encode_control(value):
    if (type(value.get("record_mode")) is not int or value["record_mode"] not in MODE_NAMES or
            not _valid_number("stop_delay_seconds", value.get("stop_delay_seconds")) or
            not _valid_number("low_remaining_seconds", value.get("low_remaining_seconds")) or
            any(type(value.get(key)) is not bool for key in ("auto_record", "auto_stop", "heads_up_warnings"))):
        raise ValueError("Invalid recording mode, stop delay or warning threshold")
    return (0x01000000 | value["record_mode"] | (value["stop_delay_seconds"] << 3) |
            (int(value["auto_record"]) << 8) | (int(value["auto_stop"]) << 9) |
            (value["low_remaining_seconds"] << 10) | (int(value["heads_up_warnings"]) << 22))


def decode_control(raw):
    if type(raw) is not int or not 0 <= raw <= 0xFFFFFFFF or raw & 0xFF800000 != 0x01000000:
        raise ValueError("Unsupported recording settings format")
    value = dict(record_mode=raw & 7, stop_delay_seconds=(raw >> 3) & 31,
                 auto_record=bool(raw & (1 << 8)), auto_stop=bool(raw & (1 << 9)),
                 low_remaining_seconds=(raw >> 10) & 4095, heads_up_warnings=bool(raw & (1 << 22)))
    encode_control(value)
    return value


def _saved_settings(info):
    saved = decode_settings(info.get("saved_settings_raw", info["settings_raw"]))
    if "control_raw" in info:
        saved.update(decode_control(info.get("saved_control_raw", info["control_raw"])))
    return saved


def _can_set_action2_video(info):
    return info.get("camera") == CAMERAS["action2"] and info.get("action2_controls") == 1


def describe_status(value):
    phase = value.get("phase", 0)
    telemetry = value.get("telemetry")
    nano = value.get("camera") == CAMERAS["nano"]
    action2 = value.get("camera") == CAMERAS["action2"]
    camera = {1: "DJI R SDK", 2: "DJI Action 2", 3: "GoPro", 4: NANO_LABEL}.get(value.get("camera"), "Unknown")
    recording = "Recording" if value.get("recording") else "Standby"
    if value.get("command_pending"):
        recording = "Waiting for camera command"
    elif value.get("saving"):
        recording = "Camera busy / saving"
    elif not value.get("recording_valid"):
        recording = "Recording status unavailable"
    feedback = {1: "Starting recording — awaiting camera confirmation", 2: "Waiting for recording stop",
                3: "Recording start failed", 4: "Camera has not stopped recording",
                5: "Recording state unknown — check camera",
                6: "Recording stopped unexpectedly — check camera"}
    if value.get("record_result") in feedback:
        recording = feedback[value["record_result"]]
    elif value.get("stop_delay_remaining"):
        recording = f"Stop requested in {value['stop_delay_remaining']} seconds; wait for camera confirmation"
    elif telemetry and telemetry.get("starting"):
        recording = feedback[1]
    battery = f"{value['battery']}%" if value.get("battery_valid") else "Unavailable"
    phase_label = PHASES[phase] if 0 <= phase < len(PHASES) else "Unknown state"
    if nano and phase == 4:
        phase_label = "Connecting Osmo Nano"
    result = (f"RotorREC {value.get('version', '?')} | {camera}\n"
              f"{phase_label} | {recording} | Battery: {battery}")
    if phase in (3, 5) and value.get("camera") != CAMERAS["gopro"]:
        result += f"\nPairing code: {value.get('pairing_code', 0):04d} — check the camera screen."
    if nano and phase != 7:
        result += "\n" + NANO_HINT
    if value.get("pending_verify"):
        result += "\nChecking the new firmware…"
    if value.get("profile_save_error"):
        result += "\nCamera profile not saved. Check storage and verify the camera after restart."
    if value.get("storage_error"):
        result += "\nSettings storage needs recovery; camera changes are unavailable."
    if value.get("stop_storage_error"):
        result += "\nPending STOP could not be saved; check the camera before restart or power off."
    if telemetry is not None:
        def duration(seconds):
            return "Unknown" if seconds is None else f"{seconds // 60}:{seconds % 60:02d}"
        storage = "Storage" if action2 else "INT" if nano else "SD"
        free = telemetry.get("remain_capacity")
        capacity = f"{free} MB" if free is not None else "Unknown"
        if telemetry.get("total_capacity") is not None:
            capacity += f" free / {telemetry['total_capacity']} MB total"
        result += (f"\nREC {'~' if telemetry.get('record_time_estimated') else ''}{duration(telemetry.get('record_time'))}"
                   f" | Remaining {duration(telemetry.get('remain_time'))}"
                   f" | {storage} {capacity}"
                   f" | {telemetry.get('parameters') or 'Format unknown'}")
        for key in ("mode", "eis", "preset", "hilights"):
            if telemetry.get(key) not in (None, ""):
                result += f" | {key} {telemetry[key]}"
        if telemetry.get("battery_mv") is not None:
            result += f" | Battery voltage {telemetry['battery_mv']} mV"
        if telemetry.get("battery_temp_c10") is not None:
            result += f" | Battery temp {telemetry['battery_temp_c10'] / 10:.1f} °C"
        if telemetry.get("battery_ma") is not None:
            result += f" | Battery current {telemetry['battery_ma']} mA (experimental)"
        warnings = {1: "No SD card", 2: "SD full", 4: "SD format error", 8: "SD write speed error",
                    16: "Select video mode", 32: "Camera hot", 64: "Camera cold",
                    128: "Low remaining recording time", 256: "Low camera battery",
                    512: "Wake camera", 1024: "Pre-record buffer only", 2048: "Internal storage full",
                    4096: "Storage full", 8192: "Check camera storage (zero free space)",
                    16384: "SD card busy", 32768: "SD card changed"}
        if telemetry.get("storage_block"):
            result += "\nNew recordings are blocked. Check camera storage before the next clip."
        active = [message for bit, message in warnings.items() if telemetry.get("warnings", 0) & bit]
        if active:
            result += "\nWARNING: " + "; ".join(active)
        history = telemetry.get("history")
        if history:
            if history.get("uart_tx", -1) >= 0 and history.get("uart_rx", -1) >= 0:
                direction = "Swapped" if history.get("swapped") else "Standard"
                handshake = "Betaflight identified this boot" if history.get("msp") else "Management only"
                result += (f"\nModule UART | TX GPIO{history['uart_tx']} | RX GPIO{history['uart_rx']}"
                           f" | {direction} | {handshake}")
            def observed(label, key):
                age = history.get(key + "_age_s")
                return f"{label} ({age} s ago)" if age is not None else "no sample"

            signal = history.get("input", "").replace("_", " ")
            if history.get("user") in (0, 1):
                signal += " / USER " + ("high" if history["user"] else "low")
            if history.get("armed") in (0, 1):
                signal += " / " + ("armed" if history["armed"] else "disarmed")
            target = {0: "stop", 1: "start"}.get(history.get("request"), "unknown")
            pending = history.get("pending", "none")
            if pending == "review":
                pending = "Previous stop unconfirmed. Check the camera. No automatic stop queued."
            result += (f"\nHistory at refresh | FC {observed(signal, 'fc')} | Request {observed(target, 'request')}"
                       f" | Pending at pause {pending} | Camera {observed(history.get('camera'), 'camera')}"
                       f" | OSD {history.get('osd') or 'unknown'} | Last {observed('ACK', 'ack')}")
            if history.get("issue"):
                issue = history["issue"].replace("_", " ")
                result += f"\nLast issue this boot | {observed(issue, 'issue')} {history.get('issue_warning', '')}".rstrip()
    diag = value.get("diagnostics")
    if diag:
        if supports_direction(value):
            active = UART_DIRECTIONS[diag["uart_direction"]]
            saved = UART_DIRECTIONS[diag["saved_uart_direction"]]
            result += f"\nModule UART | Active setting {active} | Next startup {saved}"
        if diag.get("wake_result"):
            result += f"\nDJI wake this boot | {diag['wake_result']} | Broadcasts sent {diag['wake_broadcasts']}"
        if diag.get("status_recovery"):
            result += "\nDJI status recovery | " + diag["status_recovery"]
        def observation(key, label):
            seconds = diag.get(key + "_age_s")
            return f"{label} ({seconds} s ago)" if seconds is not None else "no sample"
        result += "\nBefore setup | " + (observation("sample", diag["wait"])
                                        if diag.get("sample_age_s") is not None else diag["wait"])
        result += "\nLast stop request | " + observation("stop", diag.get("stop"))
        result += "\nLast blocked start | " + observation("blocked", diag.get("blocked"))
        result += "\nLast confirmed REC | " + observation("rec", "Camera reported recording")
        result += "\nLast start retry | " + observation("retry", "Recording still requested after 20 s")
        if diag.get("nano_0280"):
            raw = diag["nano_0280"]
            result += f"\nNano 02/80 raw bytes | +17 {raw['at_17']} | +29 {raw['at_29']}"
    if value.get("camera") == CAMERAS["dji-rsdk"] and "dji_wake" in value:
        peer = value.get("wake_peer", "")
        result += "\nDJI auto wake at startup: " + (
            ("On" if value["dji_wake"] else "Off") + " | Saved peer " + peer
            if peer else "Pair and save a camera first")
    if "settings_raw" in value:
        settings = decode_settings(value["settings_raw"])
        result += (f"\nUSER{settings['user_mode_id'] - 39} | {settings['osd_lines']} OSD lines | "
                   f"LED {settings['led_percent']}% | Low battery: "
                   f"{str(settings['low_battery_percent']) + '%' if settings['low_battery_percent'] else 'Off'}")
        if not nano and not settings["gopro_auto_wake"]:
            result += " | GoPro auto wake off"
        if _can_set_action2_video(value):
            result += " | Action 2 auto video " + ("on" if settings["action2_auto_video"] else "off")
        if settings["hilight_user"]:
            result += f" | GoPro HiLight USER{settings['hilight_user']}"
        if value.get("saved_settings_raw", value["settings_raw"]) != value["settings_raw"]:
            result += "\nSaved settings are waiting for restart."
    if "control_raw" in value:
        control = decode_control(value["control_raw"])
        name = MODE_NAMES[control["record_mode"]]
        result += f"\nRecording: {name} | Stop delay: {control['stop_delay_seconds']} s"
        if value.get("saved_control_raw", value["control_raw"]) != value["control_raw"]:
            result += "\nSaved recording settings are waiting for restart."
    return result


def encode(command, session, sequence, payload=b""):
    if len(payload) > MAX_PAYLOAD:
        raise ValueError("Packet too large")
    frame = HEADER.pack(MAGIC, 1, command, session, sequence, len(payload)) + payload
    return frame + struct.pack("<I", zlib.crc32(frame))


class Parser:
    def __init__(self):
        self.buffer = bytearray()

    def feed(self, data):
        self.buffer.extend(data)
        packets = []
        while self.buffer:
            if not MAGIC.startswith(self.buffer[:min(4, len(self.buffer))]):
                del self.buffer[0]
                continue
            if len(self.buffer) < HEADER.size:
                break
            _, version, command, session, sequence, length = HEADER.unpack_from(self.buffer)
            if version != 1 or length > MAX_PAYLOAD:
                del self.buffer[0]
                continue
            size = HEADER.size + length + 4
            if len(self.buffer) < size:
                break
            if zlib.crc32(self.buffer[:size - 4]) != struct.unpack_from("<I", self.buffer, size - 4)[0]:
                del self.buffer[0]
                continue
            packets.append((command, session, sequence, bytes(self.buffer[HEADER.size:size - 4])))
            del self.buffer[:size]
        return packets


def image_metadata(image):
    if len(image) < 288 or image[0] != 0xE9 or struct.unpack_from("<I", image, 32)[0] != 0xABCD5432:
        raise ValueError("Expected an ESP application image, not a merged factory image")
    def field(offset):
        value = image[offset:offset + 32]
        if b"\0" not in value:
            raise ValueError("Invalid application descriptor")
        return value.split(b"\0", 1)[0].decode("ascii")
    board, version = field(80), field(48)
    if board not in BOARDS or not re.fullmatch(r"[A-Za-z0-9_.+\-]{1,31}", version) or struct.unpack_from("<H", image, 12)[0] != BOARDS[board]:
        raise ValueError("Image board/chip is not supported")
    return dict(product="RotorREC", board=board, version=version, protocol=1, layout=1,
                size=len(image), sha256=hashlib.sha256(image).hexdigest(),
                elf_sha256=image[176:208].hex())


def make_package(binary, output):
    image = Path(binary).read_bytes()
    metadata = image_metadata(image)
    with zipfile.ZipFile(output, "w", zipfile.ZIP_DEFLATED) as package:
        package.writestr("manifest.json", json.dumps(metadata, indent=2))
        package.writestr("app.bin", image)
    return metadata


def load_package(path):
    with zipfile.ZipFile(path) as package:
        if sorted(package.namelist()) != ["app.bin", "manifest.json"]:
            raise ValueError("Package must contain only app.bin and manifest.json")
        if package.getinfo("app.bin").file_size > 0x3F0000 or package.getinfo("manifest.json").file_size > 4096:
            raise ValueError("Package exceeds supported size")
        metadata = json.loads(package.read("manifest.json"))
        image = package.read("app.bin")
    if metadata != image_metadata(image):
        raise ValueError("Manifest does not match the application image")
    return metadata, image


class DeviceError(RuntimeError):
    pass


class Client:
    def __init__(self, port):
        self.port = port
        self._new_session()

    def _new_session(self):
        self.parser = Parser()
        self.session = secrets.randbelow(0xFFFFFFFF) + 1
        self.sequence = 0
        self.uncertain = False

    def request(self, command, payload=b"", timeout=5, retries=3):
        wire = encode(command, self.session, self.sequence, payload)
        for _ in range(retries):
            self.port.write(wire)
            deadline = time.monotonic() + timeout
            while time.monotonic() < deadline:
                for cmd, session, sequence, data in self.parser.feed(self.port.read(2048)):
                    if (cmd, session, sequence) != (command | 0x80, self.session, self.sequence):
                        continue
                    if len(data) < 4:
                        raise ValueError("Short device response")
                    self.sequence += 1
                    error = struct.unpack_from("<I", data)[0]
                    if error:
                        raise DeviceError(f"Device rejected command {command}: 0x{error:x}")
                    return data[4:]
            self.parser = Parser()  # Drop a truncated reply before retrying the identical request.
        self.uncertain = True
        raise TimeoutError("No response. Check power/UART; a previous session expires after 30 seconds.")

    def info(self, hello=False, **request_options):
        value = json.loads(self.request(HELLO if hello else INFO, **request_options))
        if value.get("product") != "RotorREC" or value.get("protocol") != 1:
            raise ValueError("Unsupported device")
        if value.get("telemetry_version") == 1:
            value["telemetry"] = json.loads(self.request(TELEMETRY, **request_options))
        if value.get("diag_v") == 1:
            value["diagnostics"] = json.loads(self.request(DIAGNOSTICS, **request_options))
        if value.get("osd_layout_version") == 1:
            layouts = self.request(OSD_LAYOUT, **request_options)
            if len(layouts) != 514:
                raise ValueError("Incomplete OSD layout reply")
            value["osd_layout"], value["saved_osd_layout"] = decode_layout(layouts[:257]), decode_layout(layouts[257:])
        return value

    def set_layout(self, rows):
        current = self.info()
        if current.get("osd_layout_version") != 1:
            raise ValueError("Update firmware to edit the OSD layout")
        wire = encode_layout(rows, action2_tokens=current.get("action2_controls") == 1)
        self.request(SET_OSD_LAYOUT, wire)
        if self.info().get("saved_osd_layout") != rows:
            raise ValueError("Saved OSD layout did not match")
        value = self.reboot()
        if value.get("osd_layout") != rows:
            raise ValueError("OSD layout did not match after reboot")
        return value

    def reboot(self, version=None, camera=None, elf_sha256=None, settings_raw=None, control_raw=None):
        try:
            self.request(REBOOT, timeout=1, retries=1)
        except TimeoutError:
            pass  # The ESP may reboot before the reply reaches the host.
        return self.wait_for_boot(version, camera, elf_sha256, settings_raw, control_raw)

    def wait_for_boot(self, version=None, camera=None, elf_sha256=None, settings_raw=None, control_raw=None):
        # A lost END ACK is also recoverable: the receiver reboots on session expiry.
        # Only HELLO/INFO here, so we never extend the old committed session.
        deadline = time.monotonic() + 40
        self._new_session()
        while time.monotonic() < deadline:
            try:
                value = self.info(hello=self.sequence == 0,
                                  timeout=min(3, max(.1, deadline - time.monotonic())), retries=1)
                if value.get("pending_verify"):
                    time.sleep(.5)
                    continue
                if version is not None and value["version"] != version:
                    raise RuntimeError("Version verification failed; device may have rolled back")
                if camera is not None and value["camera"] != camera:
                    raise RuntimeError("Camera selection did not persist")
                if elf_sha256 is not None and value.get("elf_sha256") != elf_sha256:
                    raise RuntimeError("Device booted a different image (possibly rollback)")
                if settings_raw is not None and value.get("settings_raw") != settings_raw:
                    raise RuntimeError("Settings did not persist or the device booted older firmware")
                if control_raw is not None and value.get("control_raw") != control_raw:
                    raise RuntimeError("Recording settings did not persist after reboot")
                return value
            except TimeoutError:
                # A pending image can roll back after accepting our HELLO.
                if self.sequence:
                    self._new_session()
                time.sleep(.2)
        raise TimeoutError("Reboot could not be verified; reconnect and inspect device status")

    def reset_device(self, scope):
        if type(scope) is not int or scope not in (1, 2):
            raise ValueError("Reset scope must be 1 (pairings) or 2 (factory)")
        current = self.info()
        if current.get("reset_capable") != 1:
            raise ValueError("Update firmware before resetting this device")
        if current.get("wifi_active"):
            raise ValueError("Use the Wi-Fi web page to reset a device in Wi-Fi mode")
        self.request(RESET, bytes([scope]))
        if self.info().get("reset_pending") != scope:
            raise RuntimeError("Reset request was not saved")
        value = self.reboot()
        if value.get("reset_pending") != 0 or value.get("storage_error") != 0:
            raise RuntimeError("Reset did not finish; reconnect and inspect storage status")
        if scope == 1 and not decode_settings(value["settings_raw"])["link_paused"]:
            raise RuntimeError("Pairing removal did not enable Link Pause")
        return value

    def set_settings(self, **changes):
        if changes.keys() - SETTINGS_KEYS - {"user_mode_id", "link_paused"}:
            raise ValueError("Unknown setting")
        current = self.info()
        if "settings_raw" not in current:
            raise ValueError("This firmware does not support saved settings; update it first")
        value = _saved_settings(current)
        extended = "control_raw" in current
        if not extended and changes.keys() & CONTROL_KEYS:
            raise ValueError("Update firmware before changing recording controls")
        if changes.keys() & GOPRO_KEYS and current.get("gopro_controls") != 1:
            raise ValueError("Update firmware before changing GoPro controls")
        if current.get("action2_controls") != 1 and ("action2_auto_video" in changes or value["action2_auto_video"]):
            raise ValueError("Update firmware before changing Action 2 controls")
        if "action2_auto_video" in changes and current.get("camera") != CAMERAS["action2"]:
            raise ValueError("Select Action 2 before changing auto video")
        value.update(changes)
        value["owns_extra_lines"] |= value["osd_lines"] == 4
        raw = encode_settings(value)
        expected = dict(settings_raw=raw)
        payload = struct.pack("<I", raw)
        if extended:
            expected["control_raw"] = encode_control(value)
            payload += struct.pack("<I", expected["control_raw"])
        self.request(SET_SETTINGS, payload)
        return self.reboot(**expected)

    def update(self, metadata, image, progress=print, cancelled=lambda: False):
        current = self.info()
        if metadata["board"] != current["board"] or metadata["layout"] != current["layout"]:
            raise ValueError("Wrong board or partition layout")
        if len(image) > current["capacity"]:
            raise ValueError("Application does not fit the update partition")
        payload = struct.pack("<II32s32s32s", len(image), metadata["layout"],
                              metadata["board"].encode(), metadata["version"].encode(),
                              bytes.fromhex(metadata["sha256"]))
        commit_started = False
        try:
            self.request(BEGIN, payload)
            last_percent = -1
            for offset in range(0, len(image), 1024):
                if cancelled():
                    raise RuntimeError("Update cancelled; the current firmware remains selected")
                chunk = image[offset:offset + 1024]
                self.request(DATA, struct.pack("<I", offset) + chunk)
                percent = (offset + len(chunk)) * 100 // len(image)
                if percent != last_percent:
                    progress(f"Updating: {percent}%")
                    last_percent = percent
            if cancelled():
                raise RuntimeError("Update cancelled; the current firmware remains selected")
            # After END is sent, a missing reply cannot prove that commit failed.
            commit_started = True
            try:
                self.request(END)
            except TimeoutError:
                progress("Final acknowledgement lost; waiting for automatic restart and verifying the image.")
                return self.wait_for_boot(version=metadata["version"], elf_sha256=metadata["elf_sha256"])
            except DeviceError:
                commit_started = False
                raise
            return self.reboot(version=metadata["version"], elf_sha256=metadata["elf_sha256"])
        except Exception:
            if not commit_started:
                try:
                    self.request(ABORT, timeout=1, retries=1)
                except (TimeoutError, DeviceError):
                    pass
            raise


def cli_response(port, command, timeout=3):
    port.write(command + b"\r\n")
    data = bytearray()
    deadline = time.monotonic() + timeout
    while time.monotonic() < deadline:
        chunk = port.read(2048)
        data.extend(chunk)
        # Comments also begin '# '. Require a full prompt and an idle read,
        # otherwise a USB packet boundary inside '# Betaflight' truncates it.
        if not chunk and data.endswith(b"\n# "):
            return data.decode("ascii", errors="replace")
    raise TimeoutError("Betaflight CLI did not respond. Close Configurator; if already in passthrough use --direct.")


def msp_port(text, uart):
    ports, settings = [], {}
    for line in text.splitlines():
        row = re.match(r"^serial (UART)?([0-9]+) ([0-9]+) ([0-9]+) ", line)
        if row and int(row[3]) & 1:
            # Only legacy numeric port identifiers are zero-based.
            number = int(row[2]) + (0 if row[1] else 1)
            if 1 <= number <= 20:
                target = f"UART{number}" if row[1] else str(number - 1)
                ports.append((number, target, row[4], None))
        field = re.fullmatch(r"set (msp_[0-9]+_(?:uart|baud)) = (\S+)", line)
        if field:
            if field[1] in settings:
                raise ValueError("Duplicate MSP setting in Betaflight response")
            settings[field[1]] = field[2]
    for key, target in settings.items():
        if key.endswith("_uart") and re.fullmatch(r"UART(?:[1-9]|1[0-9]|20)", target):
            baud_key = key.removesuffix("_uart") + "_baud"
            ports.append((int(target[4:]), target, settings.get(baud_key), baud_key))
    matches = [p for p in ports if uart is None or p[0] == uart]
    if len(matches) != 1:
        raise ValueError(f"Select the UART wired to RotorREC with --uart. MSP candidates: {[p[0] for p in ports]}")
    return matches[0]


def enter_passthrough(port, uart=None, log=print):
    port.write(b"#")
    time.sleep(.3)
    port.reset_input_buffer()
    version = cli_response(port, b"version")
    if "Betaflight" not in version:
        raise ValueError("This serial port did not identify itself as Betaflight")
    log("Betaflight identified; checking the selected UART.")
    _, target, baud, baud_key = msp_port(cli_response(port, b"serial"), uart)
    if baud is None:
        # Newer CLI listings omit default rates. Read only the selected MSP slot.
        reply = cli_response(port, f"get {baud_key}".encode())
        values = [line for line in reply.splitlines() if line.startswith(f"{baud_key} = ")]
        if len(values) != 1:
            raise ValueError("Cannot verify the selected MSP baud rate")
        baud = values[0].split(" = ", 1)[1]
    if baud != "115200":
        raise ValueError("Selected UART must already have MSP enabled at 115200 in Betaflight")
    port.write(f"serialpassthrough {target} 115200 rxtx\r\n".encode())
    deadline = time.monotonic() + 3
    data = bytearray()
    while time.monotonic() < deadline:
        data.extend(port.read(2048))
        if b"Forwarding" in data:
            return
    raise TimeoutError("Betaflight did not confirm passthrough")


def _setting_number(key, text):
    try:
        value = int(text)
    except ValueError:
        value = None
    if not _valid_number(key, value):
        low, high = NUMERIC_LIMITS[key]
        raise argparse.ArgumentTypeError(f"{key.replace('_', ' ')} must be an integer from {low} to {high}")
    return value


def _settings_changes(args):
    changes = {key: getattr(args, key) for key in SETTINGS_KEYS if getattr(args, key, None) is not None}
    if args.user is not None:
        if args.user == changes.get("hilight_user"):
            raise ValueError("Choose separate USER switches for recording and GoPro HiLight")
        changes["user_mode_id"] = args.user + 39
    if isinstance(changes.get("record_mode"), str):
        changes["record_mode"] = RECORD_MODES[changes["record_mode"]]
    if not changes:
        raise ValueError("Choose at least one setting")
    return changes


def camera_key(camera):
    return f"{camera['address']}/{camera['type']}"


def camera_label(camera):
    return f"{camera['name'] or 'Unnamed camera'}  {camera_key(camera)}  {camera['rssi']} dBm"


def nearby(client):
    report = json.loads(client.request(NEARBY))
    if (not isinstance(report, dict) or type(report.get("id")) is not int or not 0 < report["id"] <= 0xffffffff
            or not isinstance(report.get("cameras"), list) or len(report["cameras"]) > 8):
        raise ValueError("Invalid scan report")
    for c in report["cameras"]:
        if (not isinstance(c, dict) or not isinstance(c.get("name"), str)
                or not isinstance(c.get("address"), str) or not re.fullmatch(r"(?:[0-9A-F]{2}:){5}[0-9A-F]{2}", c["address"])
                or type(c.get("type")) is not int or c["type"] not in (0, 1) or type(c.get("rssi")) is not int):
            raise ValueError("Invalid camera in scan report")
    return report


def supports_direction(info):
    diag = info.get("diagnostics") or {}
    return all(type(diag.get(key)) is int and diag[key] in range(len(UART_DIRECTIONS))
               for key in ("uart_direction", "saved_uart_direction"))


def set_uart_direction(client, current, direction):
    if not supports_direction(current) or direction not in UART_DIRECTIONS:
        raise ValueError("UART direction unavailable or invalid")
    mode = UART_DIRECTIONS.index(direction)
    client.request(SET_UART_DIRECTION, bytes([mode]))
    saved = client.info()
    if (not supports_direction(saved) or saved["diagnostics"]["saved_uart_direction"] != mode
            or saved["diagnostics"]["uart_direction"] != current["diagnostics"]["uart_direction"]):
        raise ValueError("Could not verify UART direction. Refresh status before restarting.")
    return saved


def set_dji_wake(client, current, peer, enabled):
    if (current.get("camera") != CAMERAS["dji-rsdk"] or current.get("dji_wake") not in (0, 1)
            or not isinstance(enabled, bool) or not isinstance(peer, str)
            or not re.fullmatch(r"[0-9A-F]{12}0[01]", peer) or peer[:12] in ("0"*12, "F"*12)
            or current.get("wake_peer") != peer or current.get("profile_save_error")):
        raise ValueError("Read status and check the saved DJI R SDK peer before changing auto wake")
    client.request(DJI_WAKE, bytes([int(enabled)]) + bytes.fromhex(peer))
    saved = client.info()
    if (saved.get("camera") != CAMERAS["dji-rsdk"] or saved.get("wake_peer") != peer
            or saved.get("dji_wake") != int(enabled)):
        raise ValueError("Could not verify DJI auto wake. Check the saved peer.")
    return saved


def select_camera(client, args, log):
    address = (getattr(args, "address", None) or "").upper()
    if args.action == "pair" and not address:
        raise ValueError("Scan nearby first and select a camera (CLI: pair --address AA:BB:CC:DD:EE:FF/0)")
    client.request(SCAN)
    selected = False
    try:
        deadline = time.monotonic() + 45
        while time.monotonic() < deadline:
            report = nearby(client)
            if report.get("state") == "ready":
                break
            if report.get("state") not in ("waiting", "scanning"):
                raise ValueError("Scan ended. Try again.")
            time.sleep(.5)
        else:
            raise TimeoutError("Camera scan timed out")
        cameras = report["cameras"]
        if args.action == "scan":
            if hasattr(args, "on_scan"):
                args.on_scan(cameras)
            for c in cameras:
                log("  " + camera_label(c))
            if not cameras:
                log("No matching cameras. Wake your camera and enable pairing.")
            return
        slots = [i for i, c in enumerate(cameras) if address in (c["address"], camera_key(c))]
        if len(slots) != 1:
            raise ValueError("Camera missing or ambiguous. Scan again and select the full address including /0 or /1.")
        client.request(CHOOSE, struct.pack("<IB", report["id"], slots[0]))
        selected = True
    finally:
        # After a lost reply the device must expire the scan itself.
        if not selected and getattr(client, "uncertain", False) is not True:
            client.request(CANCEL_SCAN)
    log(f"Pairing with {address}. Check the camera for an approval prompt.")
    deadline = time.monotonic() + 140
    while time.monotonic() < deadline:
        time.sleep(1)
        status = nearby(client)
        if status["id"] != report["id"]:
            break
        state = status.get("state")
        if state == "saved":
            log(f"Verified and saved {address}.")
            return client.info()
        if state == "failed":
            raise ValueError("Selected camera not verified. Previous pairing retained.")
        if state == "save_error":
            raise ValueError("Profile save failed. Verify the camera after restart.")
        if state not in ("queued", "pairing"):
            break
        log(json.dumps(client.info()))
    raise TimeoutError("Pairing unconfirmed. Check device status before trying again.")


def run_device(args, log=print, entered=lambda: None, cancelled=lambda: False):
    import serial
    # A bad local file or empty edit must not put the FC into passthrough.
    if args.action == "update":
        package = load_package(args.file)
    elif args.action == "settings":
        changes = _settings_changes(args)
    elif args.action == "osd":
        rows = args.rows if hasattr(args, "rows") else json.loads(Path(args.file).read_text(encoding="utf-8"))
        encode_layout(rows)
    elif args.action == "reset" and not args.confirm:
        raise ValueError("Reset deletes pairing data; pass --confirm to proceed")
    port = serial.Serial(port=None, baudrate=115200, timeout=.1, write_timeout=3)
    port.dtr = False
    port.rts = False
    port.port = args.port
    port.open()
    client = Client(port)
    connected = False
    try:
        if not args.direct:
            enter_passthrough(port, args.uart, log)
        entered()
        value = client.info(hello=True)
        connected = True
        if args.action != "info":
            log(json.dumps(value, indent=2))
        if args.action == "camera":
            choice = CAMERAS[args.camera]
            if choice == CAMERAS["nano"] and value.get("nano_capable") != 1:
                raise ValueError("Update RotorREC firmware to select DJI Osmo Nano")
            client.request(SET_CAMERA, bytes([choice]))
            value = client.reboot(camera=choice)
        elif args.action in ("scan", "pair") and (value.get("telemetry", {}).get("picker_version") == 1
                                                or args.action == "scan" or getattr(args, "address", None) is not None):
            if value.get("telemetry", {}).get("picker_version") != 1:
                raise ValueError("Update RotorREC firmware to select a specific camera")
            if hasattr(args, "camera") and value.get("camera") != CAMERAS[args.camera]:
                raise ValueError("Save the selected camera and restart before pairing")
            value = select_camera(client, args, log) or value
        elif args.action == "pair":
            if hasattr(args, "camera") and value.get("camera") != CAMERAS[args.camera]:
                raise ValueError("Save the selected camera and restart before pairing")
            if value.get("camera") == CAMERAS["gopro"] and not getattr(args, "confirm", False):
                raise ValueError("A new GoPro search clears the saved pairing and Bluetooth bond. Use pair --confirm to proceed.")
            client.request(PAIR)
            # DJI may spend 30s scanning, 30s discovering GATT and 30s awaiting approval.
            deadline = time.monotonic() + 120
            while time.monotonic() < deadline:
                time.sleep(1)
                value = client.info()
                if value.get("profile_save_error") and not value["command_pending"] and value["phase"] in (7, 11):
                    raise ValueError("Camera profile not saved. Check storage and verify the camera after restart.")
                if value["phase"] == 7 and not value["command_pending"]:  # CAMERA_PHASE_READY
                    break
                log(json.dumps(value))
            else:
                raise TimeoutError("Pairing not confirmed; check the camera approval screen and device status")
        elif args.action == "uart-direction":
            value = set_uart_direction(client, value, args.direction)
            log("UART direction saved. Power-cycle to apply. Use module Wi-Fi to restore Auto if passthrough fails.")
        elif args.action == "dji-wake":
            value = set_dji_wake(client, value, args.peer.upper(), args.wake == "on")
        elif args.action == "settings":
            value = client.set_settings(**changes)
        elif args.action == "link-pause":
            value = client.set_settings(link_paused=args.pause == "on")
        elif args.action == "osd":
            value = client.set_layout(rows)
        elif args.action == "reset":
            value = client.reset_device(1 if args.scope == "pairings" else 2)
        elif args.action == "update":
            value = client.update(*package, progress=log, cancelled=cancelled)
        if args.action != "scan":
            log(json.dumps(value, indent=2))
        log("Completed. Power-cycle the flight controller to leave passthrough and restore normal control.")
    finally:
        if connected and getattr(client, "uncertain", False) is not True:
            try:
                client.request(EXIT, timeout=.3, retries=1)
            except (OSError, DeviceError, ValueError):
                pass
        port.close()


def gui():
    import queue
    import threading
    import tkinter as tk
    from tkinter import filedialog, messagebox, simpledialog, ttk
    from serial.tools import list_ports
    root = tk.Tk()
    root.title("RotorREC — camera & firmware")
    root.geometry("960x760")
    frame = ttk.Frame(root, padding=12)
    frame.pack(fill="both", expand=True)
    ttk.Label(frame, text="Close Betaflight Configurator. Power the camera controller. Use only on the bench.").pack(anchor="w")
    row = ttk.Frame(frame); row.pack(fill="x", pady=8)
    ttk.Label(row, text="FC port").pack(side="left")
    port_name = tk.StringVar()
    uart_number = tk.StringVar()
    port = ttk.Combobox(row, textvariable=port_name, width=14,
                        postcommand=lambda: port.configure(values=[p.device for p in list_ports.comports()]))
    port.pack(side="left", padx=6)
    ttk.Label(row, text="UART (blank = detect)").pack(side="left")
    uart = ttk.Entry(row, textvariable=uart_number, width=4); uart.pack(side="left", padx=6)
    direct = tk.BooleanVar()
    direct_toggle = ttk.Checkbutton(frame, text="FC is already in passthrough (reconnect without power cycling)", variable=direct)
    direct_toggle.pack(anchor="w")
    camera = ttk.Combobox(frame, values=list(CAMERAS), state="readonly")
    camera.set("action2"); camera.pack(anchor="w", pady=8)
    ttk.Label(frame, text="GoPro hardware validation is pending. Camera changes restart the ESP.").pack(anchor="w")
    ttk.Label(frame, text=f"nano = {NANO_LABEL}. {NANO_HINT}").pack(anchor="w")
    fields = {}

    def add_fields(width, definitions):
        group = ttk.Frame(frame)
        group.pack(fill="x", pady=6)
        for label, key, choices, initial in definitions:
            ttk.Label(group, text=label).pack(side="left", padx=3)
            field = ttk.Combobox(group, values=choices, width=width)
            field.set(initial)
            field.pack(side="left", padx=3)
            fields[key] = field

    add_fields(4, [
        ("USER", "user", (1, 2, 3, 4), 1),
        ("OSD lines", "osd_lines", (2, 4), 2),
        ("LED %", "led_percent", (5, 25, 100), 5),
        ("Low battery % (0=off)", "low_battery_percent", (0, 10, 20, 30), 0),
    ])
    add_fields(8, [
        ("HiLight USER (0=off)", "hilight_user", (0, 1, 2, 3, 4), 0),
        ("Recording", "record_mode", tuple(RECORD_MODES), "USER"),
        ("Stop delay (s)", "stop_delay_seconds", (0, 3, 5, 10, 30), 5),
        ("Low remaining (s)", "low_remaining_seconds", (0, 30, 60, 120), 0),
    ])
    add_fields(5, [
        ("Record on ARM", "auto_record", ("On", "Off"), "On"),
        ("Stop on disarm", "auto_stop", ("On", "Off"), "On"),
        ("Heads-up warnings", "heads_up_warnings", ("On", "Off"), "On"),
        ("GoPro auto wake", "gopro_auto_wake", ("On", "Off"), "On"),
    ])
    add_fields(5, [("Action 2 auto video", "action2_auto_video", ("On", "Off"), "Off")])
    ttk.Label(fields["action2_auto_video"].master, text=ACTION2_HINT, wraplength=600).pack(side="left", padx=3)
    last_info = {}
    ttk.Label(frame, text="Read status before saving. Link Pause lets your phone connect to the camera after restart. Pairing is kept.").pack(anchor="w")
    nearby_row = ttk.Frame(frame); nearby_row.pack(fill="x")
    scan_button = ttk.Button(nearby_row, text="Scan nearby", command=lambda: start("scan"))
    scan_button.pack(side="left", padx=3)
    peers = ttk.Combobox(nearby_row, state="readonly", width=58)
    peers.pack(side="left", padx=4)
    candidates = []

    def clear_peers(*_):
        candidates.clear()
        peers.set("")
        peers.configure(values=())

    camera.bind("<<ComboboxSelected>>", clear_peers)
    buttons = ttk.Frame(frame); buttons.pack(fill="x", pady=8)
    output = tk.Text(frame, wrap="word"); output.pack(fill="both", expand=True)
    events = queue.Queue()
    cancel = threading.Event()
    active_action = None

    def show(message):
        output.insert("end", message + "\n")
        output.see("end")

    def unavailable(key):
        return ((key in CONTROL_KEYS and "control_raw" not in last_info) or
                (key in GOPRO_KEYS and last_info.get("gopro_controls") != 1) or
                (key == "action2_auto_video" and not _can_set_action2_video(last_info)) or
                (key == "gopro_auto_wake" and last_info.get("camera") == CAMERAS["nano"]))

    def refresh_controls():
        # A reply belongs to the connection that started the worker. Keep that
        # connection immutable until all its queued replies have been consumed.
        busy = active_action is not None
        for widget in (port, uart, direct_toggle):
            widget.configure(state="disabled" if busy else "normal")
        camera.configure(state="disabled" if busy else "readonly")
        scan_button.configure(state="disabled" if busy else "normal")
        peers.configure(state="disabled" if busy or not candidates else "readonly")
        for key, field in fields.items():
            state = "normal" if key in NUMERIC_LIMITS else "readonly"
            field.configure(state="disabled" if busy or unavailable(key) else state)
        for group in (buttons, settings_buttons, reset_buttons):
            for button in group.winfo_children():
                button.configure(state="disabled" if busy else "normal")
        direction_button.configure(state="disabled" if busy or not supports_direction(last_info) or
                                   last_info.get("camera_busy") or last_info.get("storage_error") or
                                   last_info.get("reset_pending") else "normal")
        wake_button.configure(state="disabled" if busy or last_info.get("camera") != CAMERAS["dji-rsdk"] or
                              last_info.get("dji_wake") not in (0, 1) or not last_info.get("wake_peer") or
                              last_info.get("camera_busy") or last_info.get("profile_save_error") or
                              (not last_info.get("dji_wake") and last_info.get("link_paused")) else "normal",
                              text="Disable DJI wake" if last_info.get("dji_wake") else "Enable DJI wake")
        cancel_button.configure(state="normal" if active_action == "update" else "disabled")

    def forget_settings(*_):
        nonlocal last_info
        clear_peers()
        last_info = {}
        direct.set(False)
        refresh_controls()

    # Track edits including mouse paste, without clearing on Tab or arrow keys.
    port_name.trace_add("write", forget_settings)
    uart_number.trace_add("write", forget_settings)

    def start(action, layout_rows=None):
        nonlocal active_action
        if active_action:
            return
        try:
            uart_text = uart.get().strip()
            if uart_text and (not uart_text.isdecimal() or not 1 <= int(uart_text) <= 20):
                raise ValueError("UART must be between 1 and 20")
            if not port.get().strip():
                raise ValueError("Choose the flight-controller port")
            if action in ("settings", "pause", "resume") and "settings_raw" not in last_info:
                raise ValueError("Read status on this connection before changing settings")
            file = filedialog.askopenfilename(filetypes=[("RotorREC update", "*.zip")]) if action == "update" else None
            if action == "update" and not file:
                return
            args = argparse.Namespace(action=action, port=port.get().strip(), uart=int(uart_text) if uart_text else None,
                                      direct=direct.get(), camera=camera.get(), file=file)
            if action == "uart-direction":
                choice = simpledialog.askstring("Module UART direction",
                    "Enter auto, standard or reversed for next startup.\n"
                    "Check wiring first. Use module Wi-Fi to restore auto if passthrough fails.",
                    initialvalue=UART_DIRECTIONS[last_info["diagnostics"]["saved_uart_direction"]], parent=root)
                if choice is None:
                    return
                args.direction = choice.strip().lower()
                if args.direction not in UART_DIRECTIONS:
                    raise ValueError("Enter auto, standard or reversed")
            if action == "dji-wake":
                if camera.get() != "dji-rsdk" or not last_info.get("wake_peer"):
                    raise ValueError("Read status and select the saved DJI R SDK camera first")
                args.peer = last_info["wake_peer"]
                args.wake = "off" if last_info["dji_wake"] else "on"
                if args.wake == "on" and not messagebox.askyesno("DJI auto wake",
                        f"Try to wake saved camera {args.peer[:12]} on normal startup?\n"
                        "Experimental. Requires a recent connection and less than 30 minutes of sleep.", parent=root):
                    return
            if action == "pair" and last_info.get("telemetry", {}).get("picker_version") == 1:
                if peers.current() < 0:
                    raise ValueError("Scan nearby and select a camera before pairing")
                args.address = camera_key(candidates[peers.current()])
            elif action == "pair" and camera.get() == "gopro":
                if not messagebox.askyesno("Pair GoPro", "Clear the saved GoPro pairing and Bluetooth bond and start a new search?", parent=root):
                    return
                args.confirm = True
            if action in ("reset-pairings", "reset-factory"):
                if last_info.get("reset_capable") != 1:
                    raise ValueError("Read status from firmware supporting reset first")
                factory = action == "reset-factory"
                message = "Delete all camera pairings" + (", settings, OSD layout and Wi-Fi credentials?" if factory else " and enable Link Pause? Other settings stay saved.")
                if not messagebox.askyesno("Confirm reset", message + "\nConfirm the camera has stopped recording.", parent=root):
                    return
                args.action = "reset"; args.scope = "factory" if factory else "pairings"; args.confirm = True
            if action == "osd":
                if last_info.get("osd_layout_version") != 1:
                    raise ValueError("Read status from firmware supporting OSD layouts first")
                args.rows = layout_rows
            if action == "settings":
                for key, field in fields.items():
                    if unavailable(key):
                        continue
                    selected = field.get()
                    if key in NUMERIC_LIMITS:
                        selected = _setting_number(key, selected)
                    elif key == "record_mode":
                        selected = RECORD_MODES[selected]
                    elif selected in ("On", "Off"):
                        selected = selected == "On"
                    else:
                        selected = int(selected)
                    setattr(args, key, selected)
            elif action in ("pause", "resume"):
                args.action = "link-pause"
                args.pause = "on" if action == "pause" else "off"
        except (ValueError, argparse.ArgumentTypeError) as exc:
            show(str(exc))
            return
        active_action = action
        refresh_controls()
        cancel.clear()

        if action == "scan":
            args.on_scan = lambda cameras: events.put(("cameras", cameras))
        if action != "info":
            clear_peers()

        def worker():
            try:
                run_device(args, events.put, lambda: events.put(("passthrough",)), cancel.is_set)
            except Exception as exc:
                events.put(("failed", str(exc)))
            finally:
                events.put(None)
        threading.Thread(target=worker, daemon=True).start()

    for label, action in [("Read status", "info"), ("Save camera & restart", "camera"),
                          ("Pair camera", "pair"), ("Update firmware", "update")]:
        ttk.Button(buttons, text=label, command=lambda a=action: start(a)).pack(side="left", padx=3)
    wake_button = ttk.Button(buttons, text="Enable DJI wake", command=lambda: start("dji-wake"))
    wake_button.pack(side="left", padx=3)
    cancel_button = ttk.Button(buttons, text="Cancel update", command=cancel.set)
    cancel_button.pack(side="left", padx=3)
    settings_buttons = ttk.Frame(frame); settings_buttons.pack(fill="x", pady=6, before=output)
    direction_button = ttk.Button(settings_buttons, text="UART direction", command=lambda: start("uart-direction"))
    direction_button.pack(side="left", padx=3)
    for label, action in [("Save settings & restart", "settings"), ("Pause camera link", "pause"),
                          ("Resume camera link", "resume")]:
        ttk.Button(settings_buttons, text=label, command=lambda a=action: start(a)).pack(side="left", padx=3)

    def edit_layout():
        if last_info.get("osd_layout_version") != 1:
            show("Read status from firmware supporting OSD layouts first.")
            return
        popup = tk.Toplevel(root); popup.title("OSD layout — 16 visible cells per row")
        popup.transient(root)
        popup.grab_set()
        action2_tokens = last_info.get("action2_controls") == 1
        tokens = OSD_TOKENS + ("\n" + ACTION2_TOKENS if action2_tokens else "")
        ttk.Label(popup, text=tokens + "\nASCII text. Blank keeps the default. Errors occupy row 1.").pack(padx=12, pady=8)
        entries = []
        for i, value in enumerate(last_info["saved_osd_layout"]):
            row = ttk.Frame(popup); row.pack(fill="x", padx=12, pady=3)
            ttk.Label(row, text=f"Row {i + 1}").pack(side="left")
            field = ttk.Entry(row, width=55); field.insert(0, value); field.pack(side="left"); entries.append(field)
        def save():
            rows = [field.get() for field in entries]
            try:
                encode_layout(rows, action2_tokens=action2_tokens)
            except ValueError as exc:
                messagebox.showerror("Invalid OSD layout", str(exc), parent=popup)
                return
            popup.destroy(); start("osd", rows)
        ttk.Button(popup, text="Save, restart and verify", command=save).pack(pady=8)

    def export_diagnostics():
        if not last_info:
            show("Read status before exporting diagnostics.")
            return
        filename = filedialog.asksaveasfilename(defaultextension=".json", initialfile="rotorrec-diagnostics.json")
        if filename:
            report = {"device": last_info, "log": output.get("1.0", "end"), "hardware_verified": False}
            try:
                Path(filename).write_text(json.dumps(report, indent=2), encoding="utf-8")
            except OSError as exc:
                show(f"Could not export diagnostics: {exc}")
            else:
                show(f"Diagnostics saved to {filename}")

    ttk.Button(settings_buttons, text="Edit OSD", command=edit_layout).pack(side="left", padx=3)
    ttk.Button(settings_buttons, text="Export diagnostics", command=export_diagnostics).pack(side="left", padx=3)
    reset_buttons = ttk.Frame(frame); reset_buttons.pack(fill="x", before=output, pady=4)
    ttk.Button(reset_buttons, text="Remove all camera pairings", command=lambda: start("reset-pairings")).pack(side="left", padx=3)
    ttk.Button(reset_buttons, text="Factory reset", command=lambda: start("reset-factory")).pack(side="left", padx=3)

    def display_status(value):
        nonlocal last_info
        if value.get("camera") != last_info.get("camera") or value.get("telemetry", {}).get("picker_version") != 1:
            clear_peers()
        text = describe_status(value)
        saved = _saved_settings(value) if "settings_raw" in value else {}
        last_info = value
        for name, ident in CAMERAS.items():
            if ident == value.get("camera"):
                camera.set(name)
        if saved:
            saved["user"] = saved["user_mode_id"] - 39
            for key, field in fields.items():
                if unavailable(key):
                    continue
                selected = saved[key]
                if key == "record_mode":
                    selected = MODE_NAMES[selected]
                elif type(selected) is bool:
                    selected = "On" if selected else "Off"
                field.set(selected)
        show(text)

    def poll():
        nonlocal active_action, last_info
        while not events.empty():
            item = events.get_nowait()
            if item == ("passthrough",):
                direct.set(True)
            elif item is None:
                active_action = None
                refresh_controls()
            elif isinstance(item, tuple) and item[0] == "cameras":
                candidates[:] = item[1]
                peers.configure(values=[camera_label(c) for c in candidates])
            elif isinstance(item, tuple):
                clear_peers()
                # A failed reboot can leave a different firmware running.
                last_info = {}
                show(f"FAILED: {item[1]}\nRead status again before saving changes.")
            elif item.startswith("{"):
                try:
                    display_status(json.loads(item))
                except (ValueError, TypeError, KeyError) as exc:
                    last_info = {}
                    show(f"Invalid device status: {exc}")
            else:
                show(item)
        root.after(100, poll)
    # Do not terminate a Flash transfer by accidentally closing the window.
    root.protocol("WM_DELETE_WINDOW", lambda: None if active_action else root.destroy())
    refresh_controls()
    poll(); root.mainloop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port")
    parser.add_argument("--uart", type=int, choices=range(1, 21))
    parser.add_argument("--direct", action="store_true", help="FC is already in passthrough")
    commands = parser.add_subparsers(dest="action", required=True)
    commands.add_parser("gui")
    commands.add_parser("info")
    direction = commands.add_parser("uart-direction", help="Set module TX/RX routing for next startup")
    direction.add_argument("direction", choices=UART_DIRECTIONS)
    commands.add_parser("scan", help="List nearby cameras matching the active protocol")
    wake = commands.add_parser("dji-wake", help="Set experimental startup wake for a saved R SDK camera")
    wake.add_argument("wake", choices=("on", "off"))
    wake.add_argument("--peer", required=True, help="14 hexadecimal characters from info wake_peer")
    pair = commands.add_parser("pair")
    pair.add_argument("--address", help="Camera from scan, including /0 (public) or /1 (random)")
    pair.add_argument("--confirm", action="store_true", help="Allow legacy firmware to clear the saved GoPro pairing and bond")
    reset_command = commands.add_parser("reset", help="Remove all camera pairings or restore factory settings")
    reset_command.add_argument("scope", choices=("pairings", "factory"))
    reset_command.add_argument("--confirm", action="store_true", required=True)
    layout = commands.add_parser("osd", help="Save a JSON array of four OSD templates, restart and verify")
    layout.add_argument("file")
    settings = commands.add_parser("settings", help="Save selected settings and restart; unspecified values are retained")
    settings.add_argument("--user", type=int, choices=range(1, 5))
    settings.add_argument("--osd-lines", type=int, choices=(2, 4))
    for key, (low, high) in NUMERIC_LIMITS.items():
        settings.add_argument("--" + key.replace("_", "-"), metavar=f"{low}..{high}",
                              type=lambda text, k=key: _setting_number(k, text))
    settings.add_argument("--hilight-user", type=int, choices=range(5), help="GoPro HiLight USER (0 disables)")
    settings.add_argument("--record-mode", choices=RECORD_MODES)
    settings.add_argument("--action2-auto-video", action=argparse.BooleanOptionalAction, help=ACTION2_HINT)
    for option in ("auto-record", "auto-stop", "heads-up-warnings", "gopro-auto-wake"):
        settings.add_argument("--" + option, action=argparse.BooleanOptionalAction, default=None)
    pause = commands.add_parser("link-pause", help="Save Link Pause on/off and restart; retains pairing")
    pause.add_argument("pause", choices=("on", "off"))
    camera = commands.add_parser("camera", description=f"nano = {NANO_LABEL}. {NANO_HINT}")
    camera.add_argument("camera", choices=CAMERAS)
    update = commands.add_parser("update"); update.add_argument("file")
    pack = commands.add_parser("pack"); pack.add_argument("binary"); pack.add_argument("output")
    args = parser.parse_args()
    if args.action == "gui":
        gui()
    elif args.action == "pack":
        print(json.dumps(make_package(args.binary, args.output), indent=2))
    else:
        if not args.port:
            parser.error("--port is required")
        run_device(args)


if __name__ == "__main__":
    try:
        main()
    except ModuleNotFoundError as error:
        raise SystemExit("Install pyserial (python -m pip install pyserial==3.5) and use Python with tkinter for the GUI.") from error
    except (OSError, ValueError, RuntimeError, zipfile.BadZipFile) as error:
        raise SystemExit(str(error))
