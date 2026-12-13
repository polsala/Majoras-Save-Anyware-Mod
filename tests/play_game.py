#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Exercise a Linux package against the installed game under a private X server."""

import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import struct
import subprocess
import sys
import tempfile
import time
import zipfile
import zlib


GAME_ID = "polsala_save_anywhere"
PROBE_ID = "polsala_save_anywhere_game_probe"
OBSERVER_ID = "polsala_save_anywhere_native_observer"
ROM = "mm.n64.us.1.0.z64"
FLASH = "mm.n64.us.1.0.bin"


def digest(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def interrupt(signum, _frame):
    raise SystemExit(128 + signum)


def damaged_checkpoint(blob, fault):
    record = bytearray(blob)
    if record[:8] != b"MMSAVE\r\n" or struct.unpack_from(">H", record, 10)[0] != 208:
        raise ValueError("Unexpected checkpoint header")
    offset = 208
    while offset + 8 <= len(record):
        section, revision, size = struct.unpack_from(">HHI", record, offset)
        end = offset + 8 + size
        if (revision != 1 and (section, revision) != (7, 2)) or end > len(record):
            raise ValueError("Unexpected checkpoint section")
        if fault == "collision" and section == 4:
            struct.pack_into(">fff", record, end - 12, 30000.0, 30000.0, 30000.0)
            break
        if fault == "actor" and section == 7 and size > 3:
            position = offset + 8 + 3 + 6
            x = struct.unpack_from(">h", record, position)[0]
            struct.pack_into(">h", record, position, x - 1 if x else 1)
            break
        if fault == "actor-unexpected" and section == 7 and size > 3:
            count = struct.unpack_from(">H", record, offset + 8)[0]
            assert size == 3 + count * 32 and revision == 2
            for index in range(count):
                entry = offset + 11 + index * 32
                if record[entry + 18] in (1, 2, 3, 4, 5, 6, 7, 8, 10, 12, 13):
                    del record[entry:entry + 32]
                    struct.pack_into(">IH", record, offset + 4, size - 32, count - 1)
                    struct.pack_into(">I", record, 76, len(record) - 208)
                    break
            else:
                raise ValueError("No matching live actor to remove from the checkpoint")
            break
        offset = end
    else:
        raise ValueError(f"No suitable checkpoint section for {fault}")
    struct.pack_into(">I", record, 20, 0)
    struct.pack_into(">I", record, 20, zlib.crc32(record))
    return record


def symbol_sections(blob):
    offset = 208
    while offset + 8 <= len(blob):
        section, revision, size = struct.unpack_from(">HHI", blob, offset)
        end = offset + 8 + size
        if (revision != 1 and (section, revision) != (7, 2)) or end > len(blob):
            raise ValueError("Unexpected checkpoint section")
        yield section, blob[offset + 8:end]
        offset = end


def install_package(profile, archive, settings=None, *, write_config=True):
    with zipfile.ZipFile(archive) as package:
        for name in ("save_anywhere.nrm", "save_anywhere_storage.so"):
            (profile / "mods" / name).write_bytes(package.read(name))
    with zipfile.ZipFile(profile / "mods" / "save_anywhere.nrm") as nrm:
        version = json.loads(nrm.read("mod.json"))["version"]
    if write_config:
        (profile / "mod_config" / f"{GAME_ID}.json").write_text(json.dumps({
            "mod_id": GAME_ID, "mod_version": version, "recomp_version": "1.2.2",
            "storage": {"diagnostics": "On", **(settings or {})},
        }))
    return version


class ObstructedCapture(RuntimeError):
    pass


def committed_capture(game, capture, after=0, move_direction=None, controller_state=None):
    committed = r"storage command=2 slot=4 snapshot=[0-9a-f]{16}"
    if move_direction:
        game.input("windowfocus", game.window, "keydown", move_direction, "sleep", "0.52",
                   "keydown", "e", "q", "l", "sleep", "0.22", "keyup", "l", "q", "e", move_direction)
        try:
            game.wait_for(committed, after, timeout=4)
        except RuntimeError as err:
            game.check_health()
            raise ObstructedCapture(f"Could not capture motion in direction {move_direction}") from err
    elif controller_state:
        game.pad(controller_state, duration=0.25)
        game.wait_for(committed, after, timeout=6)
    else:
        game.request("l", committed, after)
    slots = list((game.profile / "saves").rglob("4.mmsave"))
    assert len(slots) == 1
    blob = slots[0].read_bytes()
    value = 2166136261
    for byte in blob[208:]:
        value = ((value ^ byte) * 16777619) & 0xFFFFFFFF
    captures = list(re.compile(capture).finditer(game.log.read_text(errors="replace"), after))
    records = [match for match in captures if match[6] == f"{value:08x}"]
    assert records, "Committed slot differs from all observed captures"
    return records[-1], blob


def capture_grounded_movement(game, capture):
    offset = len(game.log.read_text(errors="replace"))
    match, blob = committed_capture(game, capture, offset, move_direction="d")
    assert dict(symbol_sections(blob))[6][0] == 2, "The shortcut did not capture held grounded movement"
    game.key("a", duration="0.60")
    time.sleep(0.65)
    return match, blob


def verify_continuation(game, capture, position, original, original_position, clock_moves):
    offset = len(game.log.read_text(errors="replace"))
    game.key("w" if original[1] == "111" else "d", duration="0.55")
    time.sleep(0.7)
    continued, _ = committed_capture(game, capture, offset)
    assert continued.groups()[:3] == original.groups()[:3], "Normal gameplay left the checkpoint scene or room"
    assert game.wait_for(position, offset).groups()[:3] != original_position, "Gameplay did not move after restoration"
    assert (continued[4] != original[4]) == clock_moves, "The clock disagreed with the saved scene time rate"
    return continued


class Game:
    def __init__(self, path, profile, evidence):
        self.path = path
        self.profile = profile
        self.evidence = evidence
        self.process = None
        self.controller_fixture = None
        self.storage_delay_fixture = None
        self.present_log = None
        self.modifier_keys = ("e", "q")
        self.shortcut_count = 0

    def start(self, name):
        self.log = self.evidence / (name + ".log")
        self.env = dict(os.environ, APP_FOLDER_PATH=str(self.profile), SDL_AUDIODRIVER="dummy", LP_NUM_THREADS="4")
        # Exclude host controllers. SDL's virtual test controller has a zero VID/PID.
        self.env["SDL_GAMECONTROLLER_IGNORE_DEVICES_EXCEPT"] = "0x0000/0x0000" if self.controller_fixture else "0xffff/0xffff"
        if self.controller_fixture:
            path = self.profile / "pad-state"
            path.write_text("neutral")
            self.env["SA_TEST_PAD_STATE"] = str(path)
            self.env["LD_PRELOAD"] = str(self.controller_fixture.resolve())
        if self.storage_delay_fixture:
            self.env["SA_TEST_STORAGE_GATE"] = str(self.profile / "storage-gate")
            self.env["LD_PRELOAD"] = " ".join(filter(None, (self.env.get("LD_PRELOAD"),
                                                           str(self.storage_delay_fixture.resolve()))))
        software_vulkan = Path("/usr/share/vulkan/icd.d/lvp_icd.json")
        if software_vulkan.is_file():
            self.env.setdefault("VK_DRIVER_FILES", str(software_vulkan))
        if self.present_log:
            self.env["VK_INSTANCE_LAYERS"] = "VK_LAYER_MESA_overlay"
            self.env["VK_LAYER_MESA_OVERLAY_CONFIG"] = (
                f"no_display=1,fps=0,frame_timing=1,fps_sampling_period=0,output_file={self.present_log}"
            )
        with self.log.open("wb") as stream:
            self.process = subprocess.Popen(
                ["stdbuf", "-oL", "-eL", str(self.path)],
                cwd=self.path.parent, env=self.env, stdout=stream, stderr=subprocess.STDOUT,
            )
        try:
            deadline = time.monotonic() + 20
            while time.monotonic() < deadline:
                self.check_health()
                windows = subprocess.run(
                    ["xdotool", "search", "--onlyvisible", "--pid", str(self.process.pid)],
                    capture_output=True, text=True, timeout=3,
                ).stdout.splitlines()
                if windows:
                    self.window = windows[-1]
                    break
                time.sleep(0.1)
            else:
                raise RuntimeError(f"No game window. See {self.log}")
            self.input("windowmove", self.window, "0", "0", "windowsize", self.window, "1280", "900",
                       "windowfocus", self.window)
        except BaseException:
            self.close()
            raise

    def check_health(self):
        result = self.process.poll()
        if result is not None:
            raise RuntimeError(f"Zelda64Recomp exited with {result}. See {self.log}")

    def wait_for(self, pattern, after=0, timeout=15):
        compiled = re.compile(pattern)
        deadline = time.monotonic() + timeout
        while time.monotonic() < deadline:
            self.check_health()
            log = self.log.read_text(errors="replace")
            match = compiled.search(log, after)
            if match:
                return match
            time.sleep(0.1)
        subprocess.run(["import", "-window", self.window, str(self.log.with_suffix(".png"))], timeout=10)
        raise RuntimeError(f"Timed out waiting for {pattern!r}. See {self.log}")

    def input(self, *args):
        self.check_health()
        subprocess.run(["xdotool", *args], check=True, timeout=15)

    def key(self, key, duration="0.20"):
        self.input("keydown", key, "sleep", duration, "keyup", key)

    def click(self, x, y):
        self.input("mousemove", "--window", self.window, str(x), str(y), "sleep", "0.25",
                   "mousedown", "1", "sleep", "0.25", "mouseup", "1")

    def screenshot(self, name):
        subprocess.run(["import", "-window", self.window, str(self.evidence / f"{name}.png")],
                       check=True, timeout=10)

    def chord(self, key):
        order = self.modifier_keys if self.shortcut_count % 2 == 0 else self.modifier_keys[::-1]
        self.shortcut_count += 1
        with (self.evidence / "shortcuts.jsonl").open("a") as log:
            log.write(json.dumps({"run": self.log.stem, "key": key, "controller": bool(self.controller_fixture),
                                  "modifier_order": order if not self.controller_fixture else None,
                                  "log_offset": len(self.log.read_text(errors="replace"))}) + "\n")
        if self.controller_fixture and key in ("i", "j", "k", "l"):
            self.pad({"i": "manager", "j": "cancel", "k": "load", "l": "save"}[key])
            return
        self.input("windowfocus", self.window, "keydown", *order, key,
                   "sleep", "0.35", "keyup", key, *order[::-1])

    def request(self, key, pattern, after=0):
        self.chord(key)
        return self.wait_for(pattern, after)

    def pad(self, state, duration=0.5):
        current = self.profile / "pad-state"
        pending = current.with_suffix(".next")
        pending.write_text(state)
        pending.replace(current)
        time.sleep(duration)
        pending.write_text("neutral")
        pending.replace(current)

    def load_original(self, modded=True, observation=None):
        time.sleep(1.0)
        self.input("mousemove", "1225", "632", "click", "1")
        ready = observation or (r"gameplay initialized scene=" if modded else r"Loaded entrance: -?\d+ in scene: \d+")
        for _ in range(36):
            self.input("windowfocus", self.window, "keydown", "Return", "sleep", "0.35", "keyup", "Return",
                       "sleep", "0.60")
            if re.search(ready, self.log.read_text(errors="replace")):
                return
            self.input("keydown", "space", "sleep", "0.30", "keyup", "space", "sleep", "0.55")
            log = self.log.read_text(errors="replace")
            if re.search(ready, log):
                return
            if observation and "native observer] opened file=" in log:
                # The stock entry cinematic can run well after the file selector closes.
                self.wait_for(ready, timeout=240)
                return
        self.wait_for(ready, timeout=1)

    def file_selector(self):
        state = re.compile(r"native observer\] selector menu=(\d+) config=(\d+) select=(\d+) button=(\d+) occupied=(\d+)")
        time.sleep(1.0)
        self.input("mousemove", "1225", "632", "click", "1")
        for _ in range(32):
            latest = list(state.finditer(self.log.read_text(errors="replace")))
            if not latest:
                self.key("Return", duration="0.22")
            elif latest[-1].groups()[:2] == ("1", "2"):
                return latest[-1].groups()[3:]
            elif latest[-1].groups()[:3] == ("2", "2", "3"):
                self.key("Shift_L")
            time.sleep(0.65)
        raise AssertionError("The stock file menu did not settle")

    def select_file_button(self, config, button, permitted):
        state = re.compile(r"native observer\] selector menu=1 config=(\d+) select=\d+ button=(\d+) occupied=(\d+)")
        for _ in range(16):
            log = self.log.read_text(errors="replace")
            last = list(state.finditer(log))[-1]
            assert int(last[1]) == config
            current = int(last[2])
            if current == button:
                return
            direction = "s" if permitted.index(button) > permitted.index(current) else "w"
            self.key(direction, duration="0.12")
            time.sleep(0.35)
        raise AssertionError(f"Could not select button {button} in stock file menu {config}")

    def file_mode(self, config, key="space"):
        previous = len(self.log.read_text(errors="replace"))
        self.key(key)
        return self.wait_for(rf"native observer\] selector menu=1 config={config} select=\d+ button=(\d+) occupied=(\d+)",
                             previous, timeout=20)

    def open_file(self, file, playable=True):
        self.select_file_button(2, file, (0, 1, 3, 4, 5))
        previous = len(self.log.read_text(errors="replace"))
        self.key("space")
        ready = self.wait_for(r"native observer\] selector menu=2 config=2 select=3 ", previous)
        self.key("space")
        identity = self.wait_for(rf"native observer\] identity file={file} code=([0-9a-f]+)", ready.end())
        if playable:
            self.wait_for(r"native observer\] playable scene=", identity.end(), timeout=45)
        return identity[1]

    def native_save(self):
        offset = len(self.log.read_text(errors="replace"))
        self.trigger_probe_right()
        self.wait_for(r"completed native autosave scene=", offset)

    def trigger_probe_right(self):
        self.input("windowfocus", self.window, "keydown", "e", "keydown", "r", "sleep", "0.25",
                   "keydown", "Right", "sleep", "0.35", "keyup", "Right", "keyup", "r", "keyup", "e")

    def verify_manager_timers(self, check_layout=False):
        message = r"timer sample clock=(\d+) remaining=(\d+) os=(\d+)"
        self.wait_for(message, timeout=30)
        self.chord("i")
        start = self.wait_for(message, len(self.log.read_text(errors="replace")))
        time.sleep(5.5)
        end = list(re.finditer(message, self.log.read_text(errors="replace")))[-1]
        assert int(end[3]) >= int(start[3]) + 2, "The process stopped producing samples in the manager"
        assert end.groups()[:2] == start.groups()[:2], "Game clock or stock countdown advanced while manager was open"
        subprocess.run(["import", "-window", self.window, str(self.evidence / "manager.png")], check=True, timeout=10)
        if check_layout:
            for width, height in ((640, 480), (1280, 720), (1280, 800), (1920, 1080), (1920, 800)):
                self.input("windowsize", self.window, str(width), str(height))
                time.sleep(0.65)
                self.key("Tab")
                if self.controller_fixture:
                    self.pad("down", duration=0.18)
                subprocess.run(["import", "-window", self.window, str(self.evidence / f"manager-{width}x{height}.png")],
                               check=True, timeout=10)
            self.input("windowsize", self.window, "1280", "900")
            time.sleep(0.65)
        self.input("mousemove", "--window", self.window, "1067", "158", "sleep", "0.4",
                   "mousedown", "1", "sleep", "0.3", "mouseup", "1")
        paused_tick, paused_remaining, _ = map(int, end.groups())
        resume_deadline = time.monotonic() + 18
        while time.monotonic() < resume_deadline:
            sample = self.wait_for(message, end.end(), timeout=max(1, resume_deadline - time.monotonic()))
            if int(sample[1]) > paused_tick and int(sample[2]) < paused_remaining:
                return
            end = sample
        raise AssertionError("Countdown and game clock did not resume after closing the manager")

    def verify_manager_actions(self):
        def commands():
            return len(self.log.read_text(errors="replace"))

        def open_manager():
            self.chord("i")
            time.sleep(2.0)

        open_manager()
        self.screenshot("manager-empty")
        self.click(654, 334)
        self.wait_for(r"storage command=2 slot=0 snapshot=", timeout=25)
        primary, = (self.profile / "saves").rglob("0.mmsave")
        original = primary.read_bytes()
        open_manager()
        self.screenshot("manager-filled")
        offset = commands()
        self.click(654, 424)
        time.sleep(0.9)
        self.screenshot("overwrite-open")
        self.click(350, 273)
        time.sleep(0.9)
        self.screenshot("overwrite-after-click")
        self.click(361, 810)
        time.sleep(1.0)
        assert not re.search(r"storage command=2 slot=", self.log.read_text(errors="replace")[offset:])
        assert primary.read_bytes() == original
        self.click(654, 434)
        time.sleep(0.65)
        self.click(342, 273)
        self.click(218, 797)
        self.wait_for(r"storage command=2 slot=0 snapshot=", offset, timeout=25)
        assert primary.read_bytes() != original
        assert not list((self.profile / "saves").rglob("1.mmsave"))
        open_manager()
        self.click(654, 601)
        time.sleep(1.7)
        self.screenshot("manage-form")
        self.click(590, 643)
        time.sleep(0.5)
        self.input("type", "--clearmodifiers", "--delay", "60", "Clocktown")
        time.sleep(0.6)
        self.screenshot("manager-name")
        self.key("Tab")
        time.sleep(0.5)
        self.input("type", "--clearmodifiers", "--delay", "60", "Disposable checkpoint")
        time.sleep(0.6)
        self.screenshot("manager-description")
        offset = commands()
        self.click(622, 757)
        self.wait_for(r"storage command=4 slot=0 snapshot=", offset)
        edited = primary.read_bytes()
        assert edited[92:125].split(b"\0", 1)[0] == b"Clocktown"
        assert edited[125:206].split(b"\0", 1)[0] == b"Disposable checkpoint"
        time.sleep(1.0)
        offset = commands()
        self.click(747, 757)
        self.wait_for(r"storage command=4 slot=0 snapshot=", offset)
        protected = primary.read_bytes()
        assert protected[58] & 1
        time.sleep(0.7)
        self.screenshot("manager-protected")
        offset = commands()
        self.click(870, 757)
        time.sleep(0.8)
        self.input("mousemove", "--window", self.window, "1050", "720", "click", "--repeat", "6", "5")
        time.sleep(0.7)
        self.screenshot("manager-delete-protected")
        self.click(218, 807)
        self.wait_for(r"storage command=5 slot=0 result=6\b", offset)
        assert primary.read_bytes() == protected
        time.sleep(0.7)
        offset = commands()
        self.click(747, 757)
        self.wait_for(r"storage command=4 slot=0 snapshot=", offset)
        assert not primary.read_bytes()[58] & 1
        time.sleep(0.7)
        offset = commands()
        self.click(870, 757)
        time.sleep(0.8)
        self.input("mousemove", "--window", self.window, "1050", "720", "click", "--repeat", "6", "5")
        time.sleep(0.7)
        self.click(218, 807)
        self.wait_for(r"storage command=5 slot=0 snapshot=", offset)
        deleted = primary.read_bytes()
        assert deleted[58] & 2
        time.sleep(0.7)
        self.click(1066, 155)
        offset = commands()
        self.request("l", r"storage command=2 slot=4 snapshot=", offset)
        quick, = (self.profile / "saves").rglob("4.mmsave")
        open_manager()
        self.click(855, 480)
        time.sleep(0.75)
        self.click(344, 258)
        time.sleep(0.75)
        self.screenshot("manager-sorted")
        offset = commands()
        self.click(745, 748)
        self.wait_for(r"storage command=4 slot=4 snapshot=", offset)
        assert quick.read_bytes()[58] & 1 and primary.read_bytes() == deleted

    def process_stats(self):
        self.check_health()
        directory = Path("/proc") / str(self.process.pid)
        fields = (directory / "stat").read_text().rsplit(")", 1)[1].split()
        cpu_seconds = (int(fields[11]) + int(fields[12])) / os.sysconf("SC_CLK_TCK")
        memory = dict(re.findall(r"^(VmRSS|VmHWM):\s+(\d+) kB", (directory / "status").read_text(), re.M))
        return cpu_seconds, int(memory["VmRSS"]), int(memory["VmHWM"])

    def thread_cpu_times(self):
        totals = {}
        for thread in (Path("/proc") / str(self.process.pid) / "task").iterdir():
            try:
                process, fields = (thread / "stat").read_text().rsplit(")", 1)
            except FileNotFoundError:
                continue
            name = process.split("(", 1)[1]
            cpu = fields.split()
            totals[thread.name] = (name, int(cpu[11]) + int(cpu[12]))
        return totals

    def idle_sample(self, seconds):
        start = time.monotonic()
        offset = len(self.log.read_text(errors="replace"))
        present_offset = self.present_log.stat().st_size if self.present_log else None
        throttle = Path("/sys/devices/system/cpu/cpu0/thermal_throttle/package_throttle_count")
        throttle_before = int(throttle.read_text()) if throttle.is_file() else None
        threads_before = self.thread_cpu_times() if self.present_log else None
        before, _, _ = self.process_stats()
        time.sleep(seconds)
        after, rss, peak = self.process_stats()
        timing = re.findall(r"frame interval_us=(\d+) update_us=(\d+)",
                            self.log.read_text(errors="replace")[offset:])
        assert len(timing) >= seconds * 5, "Too few guest frames were measured"
        sample = {"elapsed_seconds": time.monotonic() - start, "cpu_seconds": after - before,
                  "rss_kib": rss, "peak_rss_kib": peak,
                  "guest_frame_timings_us": [[int(interval), int(update)] for interval, update in timing]}
        if throttle_before is not None:
            sample["host_package_throttle_events"] = int(throttle.read_text()) - throttle_before
        if present_offset is not None:
            with self.present_log.open("rb") as stream:
                columns = [column.strip() for column in stream.readline().split(b",")]
                assert b"frame_timing(us)" in columns, f"Unexpected Mesa overlay timing columns: {columns!r}"
                timing_column = columns.index(b"frame_timing(us)")
                stream.seek(present_offset)
                intervals = [int(line.split(b",")[timing_column]) for line in stream if line.endswith(b"\n")]
            assert len(intervals) >= seconds * 5 and all(interval > 0 for interval in intervals), "Too few valid Vulkan intervals"
            assert abs(sum(intervals) / 1_000_000 - sample["elapsed_seconds"]) < 0.5, "Vulkan log did not span the sample window"
            sample["vulkan_present_intervals_us"] = intervals
            sample["thread_cpu_seconds"] = {}
            for tid, (name, used) in self.thread_cpu_times().items():
                if tid in threads_before and threads_before[tid][0] == name:
                    delta = (used - threads_before[tid][1]) / os.sysconf("SC_CLK_TCK")
                    sample["thread_cpu_seconds"][name] = sample["thread_cpu_seconds"].get(name, 0) + delta
        return sample

    def warp(self, key):
        offset = len(self.log.read_text(errors="replace"))
        for _ in range(10):
            self.input("windowfocus", self.window, "keydown", "e", "keydown", "r", "sleep", "0.25", "keydown", key,
                       "sleep", "0.35", "keyup", key, "keyup", "r", "keyup", "e")
            if "gameplay probe] requested" in self.log.read_text(errors="replace")[offset:]:
                break
            self.key("space")
            time.sleep(0.75)
        self.wait_for(r"gameplay probe\] requested entrance=", offset)
        return self.wait_for(r"gameplay initialized scene=(\d+) room=(\d+) form=(\d+)", offset)

    def prepare_interaction(self, message, alternate=None):
        pattern = re.compile(f"(?:{message})|(?:{alternate})" if alternate else message)
        offset = len(self.log.read_text(errors="replace"))
        for _ in range(10):
            self.input("windowfocus", self.window, "keydown", "e", "keydown", "r", "sleep", "0.25",
                       "keydown", "Left", "sleep", "0.35", "keyup", "Left", "keyup", "r", "keyup", "e")
            if pattern.search(self.log.read_text(errors="replace"), offset):
                break
            time.sleep(0.65)
        self.wait_for(pattern, offset)
        return offset

    def open_chest(self):
        opened = self.interact("positioned near chest flag=", "opened chest flag=")
        for _ in range(16):
            self.key("space")
            time.sleep(0.55)
            if "chest opening animation settled" in self.log.read_text(errors="replace")[opened.end():]:
                break
        self.wait_for(r"chest opening animation settled", opened.end())
        return int(opened[1])

    def play_time_song(self, song):
        notes = {
            "time": ("Right", "space", "Down") * 2,
            "double": ("Right", "Right", "space", "space", "Down", "Down"),
            "inverted": ("Down", "space", "Right") * 2,
        }
        offset = len(self.log.read_text(errors="replace"))
        self.key("Down", duration="0.35")
        ready = self.wait_for(r"ocarina staff ready", offset)
        time.sleep(0.9)
        for note in notes[song]:
            self.key(note, duration="0.26")
            time.sleep(0.22)
        prompt = self.wait_for(f"recognized {song} song", ready.end())
        time.sleep(1.0)
        for _ in range(5):
            self.key("space")
            time.sleep(0.45)
        return prompt.end()

    def owl_save(self):
        offset = self.prepare_interaction("positioned near owl")
        for _ in range(10):
            self.key("space")
            time.sleep(0.55)
            if "owl choice index=" in self.log.read_text(errors="replace")[offset:]:
                break
        choice = self.wait_for(r"owl choice index=(\d+)", offset)
        if choice[1] != "1":
            for _ in range(6):
                self.key("s", duration="0.40")
                time.sleep(0.4)
                if "owl choice index=1" in self.log.read_text(errors="replace")[choice.end():]:
                    break
            choice = self.wait_for(r"owl choice index=1", choice.end())
        self.key("space")
        self.wait_for(r"stock owl save requested", choice.end())

    def restart_without_mods(self, name, observer=None, scene=None, day=None):
        self.close_gracefully()
        for mod in (self.profile / "mods").iterdir():
            mod.unlink()
        mods = []
        if observer:
            shutil.copyfile(observer, self.profile / "mods" / "native_observer.nrm")
            mods.append(OBSERVER_ID)
        (self.profile / "mods.json").write_text(json.dumps({"enabled_mods": mods, "mod_order": mods}))
        self.start(name)
        self.load_original(modded=False, observation=rf"playable scene={scene} day={day} clock=" if observer else None)
        if observer:
            for direction in ("d", "a", "w", "s"):
                self.key(direction, duration="0.35")
                if f"movement scene={scene}" in self.log.read_text(errors="replace"):
                    break
            self.wait_for(rf"movement scene={scene}\b", timeout=10)

    def interact(self, positioning, completed):
        offset = self.prepare_interaction(positioning)
        time.sleep(0.75)
        for _ in range(12):
            self.key("space")
            time.sleep(0.65)
            if completed in self.log.read_text(errors="replace")[offset:]:
                break
        return self.wait_for(completed + r"(\d+)", offset)

    def close(self):
        if self.process is not None and self.process.poll() is None:
            self.process.terminate()
            try:
                self.process.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.process.kill()
                self.process.wait(timeout=5)

    def close_gracefully(self):
        x11 = ctypes.CDLL("libX11.so.6")
        x11.XOpenDisplay.argtypes = [ctypes.c_char_p]
        x11.XOpenDisplay.restype = ctypes.c_void_p
        x11.XInternAtom.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_int]
        x11.XInternAtom.restype = ctypes.c_ulong
        x11.XSendEvent.argtypes = [ctypes.c_void_p, ctypes.c_ulong, ctypes.c_int, ctypes.c_long, ctypes.c_void_p]
        x11.XCloseDisplay.argtypes = [ctypes.c_void_p]

        class Message(ctypes.Structure):
            _fields_ = [("type", ctypes.c_int), ("serial", ctypes.c_ulong), ("sent", ctypes.c_int),
                        ("display", ctypes.c_void_p), ("window", ctypes.c_ulong), ("message", ctypes.c_ulong),
                        ("format", ctypes.c_int), ("data", ctypes.c_long * 5)]

        # Send the window manager's normal close event and accept the stock quit prompt.
        display = x11.XOpenDisplay(None)
        assert display
        event = Message(type=33, display=display, window=int(self.window),
                        message=x11.XInternAtom(display, b"WM_PROTOCOLS", 0), format=32)
        event.data[0] = x11.XInternAtom(display, b"WM_DELETE_WINDOW", 0)
        buffer = (ctypes.c_long * 24)()
        ctypes.memmove(buffer, ctypes.byref(event), ctypes.sizeof(event))
        try:
            assert x11.XSendEvent(display, event.window, 0, 0, ctypes.byref(buffer))
        finally:
            x11.XCloseDisplay(display)
        time.sleep(0.7)
        self.screenshot(self.log.stem + "-quit")
        self.click(562, 503)
        assert self.process.wait(timeout=15) == 0


def verify_file_lifecycle(game, capture, native_hashes):
    results = {"before": native_hashes()}
    game.file_selector()
    original_identity = game.open_file(0)
    _, checkpoint = committed_capture(game, capture)
    slot0, = (game.profile / "saves").rglob("4.mmsave")
    game.close()
    assert native_hashes() == results["before"]

    game.start("copy")
    assert game.file_selector()[1] == "1", "The copy scenario requires an empty second file"
    game.select_file_button(2, 3, (0, 1, 3, 4, 5))
    game.file_mode(4)
    game.select_file_button(4, 0, (0, 1, 3))
    game.file_mode(7)
    game.select_file_button(7, 1, (0, 1, 3))
    game.file_mode(12)
    game.select_file_button(12, 0, (0, 1))
    assert game.file_mode(2)[2] == "3"
    results["copied"] = native_hashes()
    assert results["copied"] != results["before"]
    assert game.open_file(1) == original_identity
    before_quickload = len(game.log.read_text(errors="replace"))
    game.request("k", r"storage command=3 slot=4 result=3\b", before_quickload)
    time.sleep(1.0)
    assert "prepared from scene=" not in game.log.read_text(errors="replace")[before_quickload:]
    offset = len(game.log.read_text(errors="replace"))
    game.request("l", r"storage command=2 slot=4 snapshot=[0-9a-f]{16}", offset)
    slot1, = (entry for entry in (game.profile / "saves").rglob("4.mmsave") if entry != slot0)
    assert slot0.read_bytes() == checkpoint and slot1.read_bytes()[28] == 1
    game.close()
    assert native_hashes() == results["copied"]

    game.start("erase-recreate")
    assert game.file_selector()[1] == "3"
    game.select_file_button(2, 4, (0, 1, 3, 4, 5))
    game.file_mode(22)
    game.select_file_button(22, 1, (0, 1, 3))
    game.file_mode(25)
    game.select_file_button(25, 0, (0, 1))
    assert game.file_mode(2)[2] == "1"
    results["erased"] = native_hashes()
    assert results["erased"] != results["copied"]
    game.select_file_button(2, 1, (0, 1, 3, 4, 5))
    game.file_mode(36)
    game.key("space")
    game.key("Return")
    assert game.file_mode(2)[2] == "3"
    results["recreated"] = native_hashes()
    assert game.open_file(1, playable=False) != original_identity
    assert slot0.read_bytes() == checkpoint and slot1.is_file()
    (game.evidence / "file-lifecycle.json").write_text(json.dumps(results, indent=2))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for name in ("game", "rom", "flash", "package"):
        parser.add_argument("--" + name, type=Path, required=True)
    parser.add_argument("--evidence", type=Path, required=True, help="New directory for logs and hashes")
    parser.add_argument("--probe", type=Path, help="Optional test-only NRM for target entrance setup")
    parser.add_argument("--native-observer", type=Path, default=Path("build/save_anywhere_native_observer.nrm"),
                        help="Standalone read-only NRM for native save replays with Save Anywhere removed")
    parser.add_argument("--virtual-controller", type=Path, help="Optional compiled SDL2 virtual controller fixture")
    parser.add_argument("--entrance", type=lambda value: int(value, 0), help="Encoded vanilla entrance")
    parser.add_argument("--form", type=int, choices=range(1, 5), default=4)
    parser.add_argument("--day", type=int, choices=range(1, 4), default=1)
    parser.add_argument("--clock", type=int, default=32768)
    parser.add_argument("--slow", action="store_true")
    parser.add_argument("--scene", type=int, help="Expected scene ID after warping")
    parser.add_argument("--fault", choices=("collision", "actor", "actor-unexpected"),
                        help="Recompute CRC after injecting a logical restore error")
    parser.add_argument("--actor-duplicate", action="store_true", help="Duplicate an ordinary chest during stabilization")
    parser.add_argument("--chest", action="store_true", help="Open a fixed chest with gameplay input before capture")
    parser.add_argument("--fixed-pickup", action="store_true", help="Load a present collectible and collect it before taking a second checkpoint")
    parser.add_argument("--fixed-key", action="store_true", help="Exercise a stock small key in a disposable Woodfall placement")
    parser.add_argument("--unopened-chest", type=int, choices=range(32),
                        help="Clear one treasure flag in the disposable target fixture before warping")
    parser.add_argument("--floor-switch", action="store_true", help="Press a real dungeon floor switch and restore it")
    parser.add_argument("--floor-switch-type", type=int, choices=(0, 5), help="Select a normal or large stock floor switch")
    parser.add_argument("--floor-switch-resettable", action="store_true", help="Select a switch with the stock reset subtype")
    parser.add_argument("--door", action="store_true", help="Open a stock shutter and checkpoint the next room")
    parser.add_argument("--exclude-shutter-room", type=int, choices=range(64), help="Skip shutters leading to this room")
    parser.add_argument("--key-door", action="store_true", help="Also spend a disposable key on a locked shutter")
    parser.add_argument("--knob-door", action="store_true", help="Restore a closed knob door and open it with stock input")
    parser.add_argument("--time-song", choices=("time", "double", "inverted"),
                        help="Play and verify a stock ocarina time song after loading")
    parser.add_argument("--quick-smoke", action="store_true", help="Verify one same-scene restore and continuous gameplay")
    parser.add_argument("--confirm-quick-load", action="store_true", help="Require and confirm the Quick Load dialog in a smoke test")
    parser.add_argument("--auto-checkpoint", action="store_true", help="Verify an automatic checkpoint and preserve it during Quick Save")
    parser.add_argument("--backup-recovery", action="store_true", help="Review and load a backup after damaging the disposable primary")
    parser.add_argument("--native-save", action="store_true", help="Verify a native autosave after restoration and capture the uninstalled replay")
    parser.add_argument("--owl-save", action="store_true", help="Use the original Clock Town owl after restoring")
    parser.add_argument("--native-during-restore", action="store_true", help="Attempt stock autosave during a restore and verify rollback")
    parser.add_argument("--flash-boundary", choices=("Before admission", "First update", "Recovery"), default="Off",
                        help="Submit a stock async flash write at the selected point in the restore")
    parser.add_argument("--participant-update", choices=("Stable", "Advance", "Reset"), default="Stable",
                        help="Exercise participant verification during the first gameplay update")
    parser.add_argument("--mechanic", choices=("Crystal", "Block", "Combat", "Lift", "Eye"), default="None",
                        help="Set up a stock actor encounter in a disposable dungeon room")
    parser.add_argument("--hot-water", action="store_true", help="Verify a checkpoint with an active hot spring water timer")
    parser.add_argument("--moving", action="store_true", help="Capture normal grounded movement with a held movement input")
    parser.add_argument("--turning", action="store_true", help="Capture a grounded turn with a low analog stick input")
    parser.add_argument("--manager-timer", action="store_true", help="Verify the manager pauses a stock countdown and the game clock")
    parser.add_argument("--manager-layout", action="store_true", help="Capture the manager at desktop and handheld window sizes")
    parser.add_argument("--manager-actions", action="store_true", help="Exercise manual slots and confirmation with the mouse")
    parser.add_argument("--initial-motion", choices=("w", "a", "s", "d", "none"), default="none",
                        help="Movement input between the capture and the first load")
    parser.add_argument("--walk-exit", type=int, help="Walk through the stock entrance into the specified scene after loading")
    parser.add_argument("--idle-seconds", type=int, help="Record three idle CPU and RSS samples in place of a restore test")
    parser.add_argument("--mesa-frame-timing", action="store_true", help="Also record Vulkan presentation intervals using Mesa's overlay layer")
    parser.add_argument("--without-save-anywhere", action="store_true", help="Disable the production mod for a paired idle measurement")
    parser.add_argument("--repeat-loads", type=int, default=0, help="Repeat the same checkpoint load and record RSS")
    parser.add_argument("--repeat-faults", type=int, default=1, help="Repeat the requested load failure and verified rollback")
    parser.add_argument("--file-lifecycle", action="store_true", help="Copy, erase and recreate the second disposable stock file")
    parser.add_argument("--recovery-title", action="store_true", help="Reach recovery-required mode and exercise its title dispatch")
    parser.add_argument("--recovery-retry", action="store_true", help="Verify a single retry from recovery-required mode")
    parser.add_argument("--samples", type=int, default=0, help="Additional capture timing samples after a verified restore")
    parser.add_argument("--fixture-output", type=Path, help="Save a new disposable flash at the chosen entrance")
    parser.add_argument("--legacy-package", type=Path, help="Create a slot with an older Linux build, then load it with the supplied package")
    parser.add_argument("--extra-mod", type=Path, action="append", default=[], help="Enable an additional standalone NRM in the isolated profile")
    parser.add_argument("--display-start", type=int, default=90, help="First X display number to allocate")
    args = parser.parse_args()
    if (args.probe is None) != (args.entrance is None):
        parser.error("--probe and --entrance must be supplied together")
    if (args.chest or args.fixed_pickup or args.fixed_key or args.floor_switch or args.door or args.hot_water or args.manager_timer or
            args.recovery_title or args.recovery_retry or
            args.native_during_restore or args.fixture_output or args.time_song or args.owl_save or
            args.participant_update != "Stable" or args.mechanic != "None" or args.flash_boundary != "Off" or
            args.actor_duplicate) and not args.probe:
        parser.error("The requested in-game fixture requires the scenario probe")
    if args.chest and (args.door or args.floor_switch):
        parser.error("Use a separate scenario for a chest")
    if (args.floor_switch_type is not None or args.floor_switch_resettable) and not args.floor_switch:
        parser.error("Switch selection requires --floor-switch")
    if args.fixed_pickup and (args.scene != 45 or args.chest or args.door or args.mechanic != "None"):
        parser.error("--fixed-pickup requires its own Termina Field scenario")
    if args.fixed_key and (args.scene != 27 or args.chest or args.door or args.mechanic != "None" or args.fixed_pickup):
        parser.error("--fixed-key requires its own Woodfall Temple scenario")
    if args.unopened_chest is not None and not args.chest:
        parser.error("--unopened-chest requires --chest")
    if args.key_door and (not args.door or args.floor_switch):
        parser.error("--key-door requires --door and its own scenario")
    if args.knob_door and (not args.probe or args.door or args.chest or args.mechanic != "None"):
        parser.error("--knob-door requires the probe and its own scenario")
    if args.exclude_shutter_room is not None and not args.door:
        parser.error("--exclude-shutter-room requires --door")
    if args.manager_layout and not args.manager_timer:
        parser.error("--manager-layout requires --manager-timer")
    if args.turning and (not args.virtual_controller or args.moving):
        parser.error("--turning requires a virtual controller and its own scenario")
    if args.flash_boundary == "Recovery" and not args.recovery_title:
        parser.error("--flash-boundary Recovery requires --recovery-title")
    if args.recovery_title and args.recovery_retry:
        parser.error("Test the two recovery actions in separate scenarios")
    if (args.confirm_quick_load or args.auto_checkpoint) and (not args.quick_smoke or args.legacy_package):
        parser.error("Automatic checkpoints and Quick Load confirmation use a dedicated --quick-smoke scenario")
    if args.backup_recovery and (args.probe or args.legacy_package or args.confirm_quick_load):
        parser.error("Backup recovery uses an unmodified starting scene with the Quick Load shortcut")
    if args.walk_exit is not None and (not args.probe or not args.quick_smoke or args.walk_exit == args.scene):
        parser.error("--walk-exit requires a scenario probe, a different destination, and --quick-smoke")
    if args.time_song and (args.native_save or args.fault or not args.quick_smoke):
        parser.error("--time-song uses a dedicated --quick-smoke scenario")
    if args.owl_save and (args.scene != 111 or args.time_song or args.native_save or not args.quick_smoke):
        parser.error("--owl-save uses a dedicated Clock Town --quick-smoke scenario")
    if args.native_save and (not args.probe or args.quick_smoke):
        parser.error("--native-save requires the full scenario with a probe")
    if args.idle_seconds is not None and not 1 <= args.idle_seconds <= 60:
        parser.error("--idle-seconds must be between 1 and 60")
    if args.mesa_frame_timing and args.idle_seconds is None:
        parser.error("--mesa-frame-timing requires --idle-seconds")
    if not 0 <= args.repeat_loads <= 500:
        parser.error("--repeat-loads must be between 0 and 500")
    if not 1 <= args.repeat_faults <= 50 or (args.repeat_faults != 1 and not args.fault):
        parser.error("--repeat-faults requires --fault and accepts counts from 1 to 50")
    if args.legacy_package and args.probe:
        parser.error("Legacy loading uses the unmodified gameplay setup")
    if args.without_save_anywhere and (not args.idle_seconds or args.probe):
        parser.error("--without-save-anywhere requires an idle scenario with no gameplay probe")
    use_observer = args.time_song == "time" or args.owl_save or args.file_lifecycle or args.idle_seconds
    if use_observer and not args.native_observer.is_file():
        parser.error("Build the standalone native observer with make game-probe")
    if not os.environ.get("SA_GAME_TEST_XVFB"):
        screen = "1920x1080x24" if args.manager_layout else "1280x900x24"
        command = ["xvfb-run", "-a", "-n", str(args.display_start), "-s", f"-screen 0 {screen}", "env", "SA_GAME_TEST_XVFB=1",
                   sys.executable, str(Path(__file__).resolve())]
        command.extend(sys.argv[1:])
        os.execvp(command[0], command)
    evidence = args.evidence.resolve()
    evidence.mkdir()
    signal.signal(signal.SIGTERM, interrupt)
    with tempfile.TemporaryDirectory(prefix="save-anywhere-game-") as directory:
        profile = Path(directory)
        (profile / "saves").mkdir()
        (profile / "mods").mkdir()
        (profile / "mod_config").mkdir()
        (profile / ROM).symlink_to(args.rom.resolve())
        flash = profile / "saves" / FLASH
        shutil.copyfile(args.flash, flash)
        backup = flash.with_suffix(".bin.bak")
        shutil.copyfile(flash, backup)
        def native_hashes():
            return {path.name: digest(path) for path in (flash, backup)}

        before = native_hashes()
        runs = {}
        # 1.2.2 consumes owl saves when native autosaving is off. Keep the fixture
        # available across the cold restart, and treat any write during a run as a failure.
        (profile / "general.json").write_text(json.dumps({"autosave_mode": "On"}))
        # Render the original internal resolution while keeping window coordinates stable.
        (profile / "graphics.json").write_text(json.dumps({"res_option": "Original", "ds_option": 1,
                                                          "rr_option": "Manual", "rr_manual_value": 30}))
        mods = [] if args.without_save_anywhere else [GAME_ID]
        if args.file_lifecycle or args.idle_seconds:
            shutil.copyfile(args.native_observer, profile / "mods" / "save_anywhere_native_observer.nrm")
            observer = "polsala_save_anywhere_native_observer"
            mods.append(observer)
            if args.idle_seconds:
                (profile / "mod_config" / f"{observer}.json").write_text(json.dumps({
                    "mod_id": observer, "mod_version": "1.0.0", "recomp_version": "1.2.2",
                    "storage": {"frame_timings": "On"},
                }))
        if args.probe:
            mods.append(PROBE_ID)
            shutil.copyfile(args.probe, profile / "mods" / "save_anywhere_game_probe.nrm")
            (profile / "mod_config" / f"{PROBE_ID}.json").write_text(json.dumps({
                "mod_id": PROBE_ID, "mod_version": "1.0.0", "recomp_version": "1.2.2",
                "storage": {"entrance": args.entrance, "form": args.form, "day": args.day,
                            "clock": args.clock, "slow": "On" if args.slow else "Off",
                            "hot_water": "On" if args.hot_water else "Off",
                            "attempt_flash": "On" if args.native_during_restore else "Off",
                            "flash_boundary": args.flash_boundary,
                            "duplicate_actor": "On" if args.actor_duplicate else "Off",
                            "participant_update": args.participant_update,
                            "mechanic": args.mechanic,
                            "chest_fixture": args.unopened_chest + 1 if args.unopened_chest is not None else 0,
                            "fixed_pickup": "Small key" if args.fixed_key else "Rupee" if args.fixed_pickup else "Off",
                            "floor_switch": "On" if args.floor_switch else "Off",
                            "floor_switch_type": args.floor_switch_type + 1 if args.floor_switch_type is not None else 0,
                            "floor_switch_resettable": "On" if args.floor_switch_resettable else "Off",
                            "countdown": "On" if args.manager_timer else "Off",
                            "shutter": "On" if args.door else "Off",
                            "exclude_shutter_room": args.exclude_shutter_room + 1 if args.exclude_shutter_room is not None else 0,
                            "key_door": "On" if args.key_door else "Off",
                            "knob_door": "On" if args.knob_door else "Off",
                            "time_song": "On" if args.time_song else "Off",
                            "owl_save": "On" if args.owl_save else "Off",
                            "fail_restore": "Twice" if args.recovery_retry else "On" if args.recovery_title else "Off"},
            }))
        extra_mods = {}
        for path in args.extra_mod:
            with zipfile.ZipFile(path) as archive:
                manifest = json.loads(archive.read("mod.json"))
            assert manifest["id"] not in mods and not manifest.get("native_libraries")
            destination = profile / "mods" / f"extra-{len(extra_mods)}.nrm"
            shutil.copyfile(path, destination)
            mods.append(manifest["id"])
            extra_mods[manifest["id"]] = {"version": manifest["version"], "sha256": digest(destination)}
        (profile / "mods.json").write_text(json.dumps({"enabled_mods": mods, "mod_order": mods}))
        settings = {}
        if args.confirm_quick_load:
            settings["confirm_load"] = "On"
        if args.auto_checkpoint:
            settings.update(autosaves="One slot", auto_interval=60)
        install_package(profile, args.package, settings)
        root = Path(__file__).resolve().parent.parent
        revision = subprocess.run(["git", "rev-parse", "HEAD"], cwd=root, capture_output=True, text=True)
        delta = subprocess.run(["git", "diff", "--binary", "HEAD", "--", "src", "native", "include", "mod.toml", "Makefile",
                                "mod.ld", "scripts"], cwd=root, capture_output=True)
        (evidence / "inputs.json").write_text(json.dumps({
            "runtime_version": "1.2.2",
            "source_base_revision": revision.stdout.strip() if revision.returncode == 0 else None,
            "production_worktree_sha256": hashlib.sha256(delta.stdout).hexdigest() if delta.returncode == 0 else None,
            "package_sha256": digest(args.package), "runtime_sha256": digest(args.game), "native_before": before,
            "setup_probe_sha256": digest(args.probe) if args.probe else None,
            "native_observer_sha256": digest(args.native_observer) if use_observer else None,
            "virtual_controller_sha256": digest(args.virtual_controller) if args.virtual_controller else None,
            "legacy_package_sha256": digest(args.legacy_package) if args.legacy_package else None,
            "scenario": {key: value for key, value in vars(args).items() if isinstance(value, (str, int))},
            "extra_mods": extra_mods,
            "recomp_members_sha256": {name: digest(profile / "mods" / name)
                                      for name in ("save_anywhere.nrm", "save_anywhere_storage.so")},
        }, indent=2))
        game = Game(args.game.resolve(), profile, evidence)
        game.controller_fixture = args.virtual_controller
        if args.mesa_frame_timing:
            game.present_log = profile / "vulkan-present.csv"
        capture = r"capture scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) size=(\d+) digest=([0-9a-f]{8})"
        position = r"captured position millimeters=(-?\d+),(-?\d+),(-?\d+) actors=(\d+)"
        verified = r"first simulated update op=\d+ frame=1 tick_before=(\d+) tick_after=\d+ movement=[01]"
        try:
            if args.legacy_package:
                legacy_version = install_package(profile, args.legacy_package)
                game.start("legacy")
                game.load_original(modded=False)
                time.sleep(4.0)
                runs["legacy"] = {"before": native_hashes()}
                old, record = committed_capture(game, capture)
                assert (6 in dict(symbol_sections(record))) == (legacy_version == "1.0.0"), \
                    "The checkpoint action section did not match the published format"
                game.close_gracefully()
                runs["legacy"]["after"] = native_hashes()
                install_package(profile, args.package)
                game.start("upgraded")
                game.load_original()
                time.sleep(6)
                runs["upgraded"] = {"before": native_hashes()}
                assert game.request("k", verified)[1] == old[4]
                game.wait_for(r"restore completed .*rollback=0")
                assert list((profile / "saves").rglob("4.mmsave"))[0].read_bytes() == record
                print(f"Legacy checkpoint restored without rewriting the slot. Evidence in {evidence}")
                return
            game.start("in-session")
            if args.file_lifecycle:
                verify_file_lifecycle(game, capture, native_hashes)
                print(f"Stock file copy, isolation, erase and recreate verified. Evidence in {evidence}")
                return
            game.load_original(observation=r"native observer\] playable scene=" if args.idle_seconds else None)
            for identity in extra_mods:
                game.wait_for(r"Loading mod " + re.escape(identity) + r"\s")
            time.sleep(3.0)
            if args.probe:
                target = game.warp("Up")
                if args.scene is not None:
                    assert int(target[1]) == args.scene, f"Unexpected target scene {target[1]}"
                assert int(target[3]) == args.form, f"Unexpected player form {target[3]}"
                time.sleep(2.5)
            if args.fixture_output:
                game.native_save()
                assert native_hashes() != before, "The copied original flash did not change"
                with args.fixture_output.open("xb") as output:
                    output.write(flash.read_bytes())
                print(f"Disposable flash fixture created in {args.fixture_output}")
                return
            runs["in-session"] = {"before": native_hashes()}
            if args.manager_timer:
                game.verify_manager_timers(args.manager_layout)
                print(f"Stock countdown suspension and resume verified in {evidence}")
                return
            if args.manager_actions:
                game.verify_manager_actions()
                return
            if args.idle_seconds:
                samples = [game.idle_sample(args.idle_seconds) for _ in range(3)]
                (evidence / "idle-performance.json").write_text(json.dumps(samples, indent=2))
                print(f"Idle measurements recorded in {evidence}")
                return
            if args.auto_checkpoint:
                game.wait_for(r"storage command=2 slot=5 snapshot=", timeout=78)
                automatic, = (profile / "saves").rglob("5.mmsave")
                automatic_snapshot = automatic.read_bytes()
            if args.backup_recovery:
                original, record = committed_capture(game, capture)
                original_position = game.wait_for(position, original.end()).groups()[:3]
                offset = len(game.log.read_text(errors="replace"))
                newer, _ = committed_capture(game, capture, offset)
                assert newer[4] != original[4]
                primary, = (profile / "saves").rglob("4.mmsave")
                checkpoint_backup = primary.with_suffix(".mmsave.bak")
                assert checkpoint_backup.read_bytes() == record
                damaged = bytearray(primary.read_bytes())
                damaged[20] ^= 0x80
                primary.write_bytes(damaged)
                offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, offset)[1] == original[4]
                assert "save manager opened" not in game.log.read_text(errors="replace")[offset:]
                game.wait_for("Loading the previous valid Quick Save", offset)
                assert primary.read_bytes() == damaged and checkpoint_backup.read_bytes() == record
                verify_continuation(game, capture, position, original, original_position, True)
                print(f"Fallback to the previous valid Quick Save verified. Evidence in {evidence}")
                return
            if args.knob_door:
                near = r"positioned near knob placement=(\d+)"
                offset = game.prepare_interaction(near)
                ordinal = int(game.wait_for(near, offset)[1])
                original, record = committed_capture(game, capture)
                assert original.groups()[:2] == target.groups()[:2], "The fixture did not stay on the original side of the door"
                actors = dict(symbol_sections(record))[7]
                assert any(actors[entry] == 1 and actors[entry + 1] == ordinal and
                           struct.unpack_from(">h", actors, entry + 2)[0] == 5 and actors[entry + 18] == 3
                           for entry in range(3, len(actors), 32)), "Closed knob door was not serialized"
                offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, offset)[1] == original[4]
                offset = len(game.log.read_text(errors="replace"))
                game.key("space")
                game.wait_for(rf"stock knob opened placement={ordinal}", offset)
                time.sleep(2.5)
                game.check_health()
                print(f"Stock knob door interaction after restore verified. Evidence in {evidence}")
                return
            if args.chest:
                chest_flag = game.open_chest()
                game.prepare_interaction("positioned on safe ground after opening chest")
            if args.fixed_pickup or args.fixed_key:
                pickup_flag, pickup_params = (24, 0x1811) if args.fixed_key else (2, 0x0202)
                available, pickup_snapshot = committed_capture(game, capture)
                actors_before = dict(symbol_sections(pickup_snapshot))[7]
                assert any(struct.unpack_from(">hH", actors_before, entry + 2) == (0x0e, pickup_params) and
                           actors_before[entry + 18] == 10 for entry in range(3, len(actors_before), 32))
                offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, offset)[1] == available[4]
                positioned = f"positioned at fixed pickup flag={pickup_flag}"
                offset = game.prepare_interaction(positioned)
                before_pickup = game.wait_for(positioned + r" value=(-?\d+)", offset)
                if args.fixed_key:
                    for _ in range(8):
                        game.key("space")
                        time.sleep(0.55)
                after_pickup = game.wait_for(r"stock fixed pickup taken value=(\d+)", before_pickup.end())
                assert int(after_pickup[1]) > int(before_pickup[1]), "Stock collection did not grant the dungeon key or rupees"
                time.sleep(2.0)
                game.prepare_interaction("returned to open ground after fixed pickup")
            if args.hot_water:
                game.wait_for(r"gameplay probe\] started hot spring water timer")
            target_room = target[2] if args.probe else None
            if args.door:
                target_room = game.interact("positioned near shutter from=", "completed shutter transition room=")[1]
                assert target_room != target[2], "Opening the shutter did not change rooms"
                if args.key_door or args.floor_switch:
                    for _ in range(6):
                        game.key("space")
                        time.sleep(0.35)
                if args.key_door:
                    prior_room = target_room
                    offset = len(game.log.read_text(errors="replace"))
                    target_room = game.interact("positioned near shutter from=", "completed shutter transition room=")[1]
                    assert target_room != prior_room, "The locked shutter did not change rooms"
                    game.wait_for(r"consumed dungeon key for switch=", offset)
            if args.floor_switch:
                offset = game.prepare_interaction("positioned on switch flag=")
                switch_flag = int(game.wait_for(r"pressed floor switch flag=(\d+)", offset)[1])
            if args.mechanic != "None":
                offset = game.prepare_interaction("positioned for mechanic")
                if args.mechanic == "Block":
                    towards = game.wait_for(r"positioned for mechanic block direction=([wasd])", offset)[1]
                    game.key(towards, duration="0.26")
                    time.sleep(0.35)
                    game.input("keydown", "space", "sleep", "0.60", "keydown", towards, "sleep", "3.0",
                               "keyup", towards, "space")
                    game.wait_for(r"block moved after player input", offset)
                    game.prepare_interaction("positioned on safe ground after block push")
                elif args.mechanic == "Crystal":
                    for _ in range(8):
                        game.key("Shift_L")
                        time.sleep(0.35)
                    game.wait_for(r"crystal activated after player input", offset)
                elif args.mechanic == "Eye":
                    pattern = r"eye activated after player input"
                    for _ in range(8):
                        game.key("Right", duration="0.85")
                        time.sleep(0.65)
                        if re.search(pattern, game.log.read_text(errors="replace")[offset:]):
                            break
                        game.prepare_interaction("positioned for mechanic eye", pattern)
                    game.wait_for(pattern, offset)
                elif args.mechanic == "Lift":
                    travel = r"lift travelled after player contact timer=\d+"
                    for _ in range(3):
                        try:
                            game.wait_for(travel, offset, timeout=5)
                            break
                        except RuntimeError:
                            game.check_health()
                            game.prepare_interaction("positioned for mechanic lift", travel)
                    game.wait_for(travel, offset)
                else:
                    pattern = r"room cleared after player combat"
                    for _ in range(27):
                        game.input("keydown", "q", "sleep", "0.55", "keydown", "Right", "sleep", "0.95",
                                   "keyup", "Right", "sleep", "0.85", "keyup", "q")
                        if re.search(pattern, game.log.read_text(errors="replace")[offset:]):
                            break
                        game.prepare_interaction("positioned for mechanic combat", pattern)
                        if re.search(pattern, game.log.read_text(errors="replace")[offset:]):
                            break
                    game.wait_for(pattern, offset)
                if args.mechanic != "Lift":
                    time.sleep(1.0)
            if args.moving:
                committed_capture(game, capture)
                original, blob = capture_grounded_movement(game, capture)
            elif args.turning:
                committed_capture(game, capture)
                offset = len(game.log.read_text(errors="replace"))
                original, blob = committed_capture(game, capture, offset, controller_state="turn-left")
                assert dict(symbol_sections(blob))[6][0] == 3, "The shortcut did not capture the grounded turn"
            else:
                original, blob = committed_capture(game, capture)
            if args.probe:
                assert original.groups()[:2] == (target[1], target_room)
            original_position = game.wait_for(position, original.end()).groups()[:3]
            sections = dict(symbol_sections(blob))
            time_offset, time_speed = struct.unpack_from(">ih", sections[1], 16)
            clock_moves = time_speed != 0 and time_speed + time_offset != 0
            world = sections[7]
            count = struct.unpack_from(">H", world)[0]
            actors = [dict(origin=world[3 + i * 32], ordinal=world[4 + i * 32],
                           type=struct.unpack_from(">h", world, 5 + i * 32)[0],
                           params=struct.unpack_from(">H", world, 7 + i * 32)[0],
                           phase=world[21 + i * 32], detail=world[22 + i * 32],
                           placement=struct.unpack_from(">hhh", world, 9 + i * 32),
                           position=struct.unpack_from(">fff", world, 23 + i * 32)) for i in range(count)]
            (evidence / "captured-state.json").write_text(json.dumps({
                "scene": int(original[1]), "room": int(original[2]),
                "form": args.form, "day": int(original[3]), "tick": int(original[4]),
                "player_action": sections[6][0],
                "actor_records": actors,
                "section_ids": list(sections),
            }, indent=2))
            if args.moving:
                assert sections[6][0] == 2, "The checkpoint did not capture free grounded movement"
                verified = verified.removesuffix("[01]") + "1"
            if args.mechanic == "Block":
                assert any(a["type"] == 0x7a and a["phase"] == 9 and a["position"][::2] != a["placement"][::2]
                           for a in actors), "The moved block was not captured"
            elif args.mechanic == "Crystal":
                assert any(a["type"] == 0x93 and a["phase"] == 13 and a["params"] & 7 in (3, 4)
                           for a in actors), "The activated crystal was not captured"
            elif args.mechanic == "Eye":
                assert any(a["type"] == 0x93 and a["phase"] == 13 and a["params"] == 0x1f02
                           for a in actors), "The activated eye was not captured"
            elif args.mechanic == "Combat":
                assert world[2] & 16, "The cleared enemy room was not captured"
            elif args.mechanic == "Lift":
                assert any(a["type"] == 0x4d and a["phase"] == 15 for a in actors), "The lift was not captured in flight"
            if args.chest:
                assert any(actor["type"] == 6 and actor["phase"] == 2 and
                           actor["params"] & 31 == chest_flag for actor in actors), "The opened chest was omitted"
            if args.fixed_pickup or args.fixed_key:
                assert any(actor["type"] == 0x0e and actor["params"] == pickup_params and actor["phase"] == 11
                           for actor in actors), "The collected pickup was omitted"
            if args.floor_switch:
                assert any(actor["type"] == 147 and actor["phase"] == 13 and
                           (actor["params"] >> 8) & 127 == switch_flag and
                           (args.floor_switch_type is None or actor["params"] & 7 == args.floor_switch_type) and
                           (not args.floor_switch_resettable or (actor["params"] >> 4) & 7 == 2 and 1 <= actor["detail"] <= 6)
                           for actor in actors), "The pressed switch was omitted"
            if args.hot_water:
                remaining = struct.unpack_from(">H", sections[8])[0]
                assert 12 <= remaining <= 6000, f"Unexpected hot water time {remaining}"
            if args.recovery_title or args.recovery_retry:
                offset = len(game.log.read_text(errors="replace"))
                game.request("k", r"recovery required at participating mod state", offset)
                if args.flash_boundary == "Recovery":
                    game.wait_for(r"async flash request during recovery-required mode", offset)
                time.sleep(0.7)
                game.screenshot("recovery")
                if args.recovery_retry:
                    game.click(640, 487)
                    rollback = game.wait_for(r"first-frame .*rollback=1", offset)
                    game.wait_for(verified, rollback.end())
                    verify_continuation(game, capture, position, original, original_position, clock_moves)
                    return
                game.click(640, 558)
                game.wait_for(r"gameplay probe\] entered title setup", offset)
                game.check_health()
                return
            if args.native_during_restore:
                offset = len(game.log.read_text(errors="replace"))
                game.request("k", r"first-frame .*rollback=1", offset)
                game.wait_for(verified, offset)
                game.wait_for(r"attempted autosave during restore, flash result=-1", offset)
                game.wait_for(r"native autosave .*restore_phase=[1-9]", offset)
                game.wait_for(r"rejected=.* rollback=0", offset)
                time.sleep(2.0)
                game.check_health()
                print(f"Stock autosave blocked and rollback verified. Evidence in {evidence}")
                return
            if args.flash_boundary != "Off":
                offset = len(game.log.read_text(errors="replace"))
                if args.flash_boundary == "Before admission":
                    rejected = game.request("k", r"restore admission delayed by outstanding original flash request", offset)
                    game.wait_for(r"admitted request completion=0", rejected.end())
                    assert not re.search(verified, game.log.read_text(errors="replace")[offset:])
                else:
                    rollback = game.request("k", r"first-frame .*rollback=1", offset)
                    game.wait_for(r"async flash request during controlled simulation status=2", offset)
                    game.wait_for(r"rejected=first simulation world, transition or clock .*rollback=0", offset)
                    game.wait_for(verified, rollback.end())
                offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, offset)[1] == original[4]
                verify_continuation(game, capture, position, original, original_position, clock_moves)
                return
            if args.participant_update == "Reset":
                offset = len(game.log.read_text(errors="replace"))
                game.request("k", r"first-frame .*rollback=1", offset)
                game.wait_for(verified, offset)
                game.wait_for(r"participant 53515041 failed first update verification", offset)
                game.wait_for(r"rejected=participating mod state after the first simulation .*rollback=0", offset)
                offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, offset)[1] == original[4]
                verify_continuation(game, capture, position, original, original_position, clock_moves)
                return
            if args.actor_duplicate:
                offset = len(game.log.read_text(errors="replace"))
                rollback = game.request("k", r"first-frame .*rollback=1", offset)
                game.wait_for(r"duplicate stock chest placement=\d+", offset)
                game.wait_for(r"actor .*duplicate placement", offset)
                game.wait_for(verified, rollback.end())
                return
            if args.initial_motion != "none":
                game.key(args.initial_motion, duration="0.45")
                time.sleep(0.8)
            source_warps = [None]
            if not args.quick_smoke:
                if args.door:
                    source_warps.append("Up")
                source_warps.append("Down" if args.probe else None)
            if args.mechanic in ("Crystal", "Combat", "Block", "Eye"):
                # The approach may leave enemies in attack range. Revisit from
                # a safe rollback position before exercising a cold start.
                source_warps = ["Down"]
            for warp_key in source_warps:
                if warp_key:
                    source = game.warp(warp_key)
                    if warp_key == "Up":
                        assert source[1] == target[1] and source[2] != target_room, "Expected a different room in the dungeon"
                    else:
                        assert source[1] != target[1], "Cross-scene scenario stayed in the target scene"
                    time.sleep(2.0)
                offset = len(game.log.read_text(errors="replace"))
                if args.confirm_quick_load:
                    game.chord("k")
                    generation = blob[68:76].hex()
                    game.wait_for(rf"Quick Load confirmation snapshot={generation}", offset)
                    during = game.log.read_text(errors="replace")[offset:]
                    assert "prepared from scene=" not in during and "save manager opened" not in during
                    game.screenshot("quick-load-confirmation")
                    game.click(490, 500)
                    assert game.wait_for(verified, offset)[1] == original[4]
                    game.wait_for(r"restore completed .*rollback=0", offset)
                else:
                    assert game.request("k", verified, offset)[1] == original[4]
                time.sleep(0.4)
            if args.walk_exit is not None:
                offset = len(game.log.read_text(errors="replace"))
                exit_pattern = rf"gameplay initialized scene={args.walk_exit} room="
                for _ in range(8):
                    game.key("s", duration="0.34")
                    time.sleep(0.65)
                    if re.search(exit_pattern, game.log.read_text(errors="replace")[offset:]):
                        break
                game.wait_for(exit_pattern, offset, timeout=30)
                time.sleep(1.0)
                game.check_health()
                print(f"Stock scene exit verified. Evidence in {evidence}")
                return
            if args.repeat_loads:
                samples = []
                for attempt in range(1, args.repeat_loads + 1):
                    offset = len(game.log.read_text(errors="replace"))
                    assert game.request("k", verified, offset)[1] == original[4]
                    _, rss, peak = game.process_stats()
                    samples.append({"load": attempt, "rss_kib": rss, "peak_rss_kib": peak})
                (evidence / "repeat-loads.json").write_text(json.dumps(samples, indent=2))
            if args.fault:
                slots = list((profile / "saves").rglob("4.mmsave"))
                assert len(slots) == 1
                valid = slots[0].read_bytes()
                slots[0].write_bytes(damaged_checkpoint(valid, args.fault))
                reason = "collision" if args.fault == "collision" else "actor identity"
                for _ in range(args.repeat_faults):
                    offset = len(game.log.read_text(errors="replace"))
                    rollback = game.request("k", r"first-frame .*rollback=1", offset)
                    game.wait_for(verified, rollback.end())
                    game.wait_for(r"rejected=[^\n]*" + reason + r"[^\n]* rollback=0", offset)
                slots[0].write_bytes(valid)
            if args.time_song:
                before_song = native_hashes()
                runs["in-session"]["after"] = before_song
                offset = game.play_time_song(args.time_song)
                if args.time_song == "time":
                    game.wait_for(r"gameplay initialized scene=111 ", offset, timeout=90)
                advanced, record = committed_capture(game, capture, offset)
                clock = int(advanced[4])
                fields = dict(symbol_sections(record))[1]
                rate = struct.unpack_from(">i", fields, 16)[0]
                if args.time_song == "time":
                    assert advanced[3] == "1" and 16384 <= clock < 19000, "The original cycle did not reset"
                elif args.time_song == "double":
                    assert 49152 <= clock < 52000, "The original clock did not jump from noon to dusk"
                else:
                    assert rate == -2, "The original game did not invert the clock"
                after_song = native_hashes()
                assert (after_song != before_song) == (args.time_song == "time"), "Unexpected native save behavior"
                (evidence / "time-song.json").write_text(json.dumps({
                    "song": args.time_song, "day": int(advanced[3]), "tick": clock, "time_speed_offset": rate,
                    "before": before_song, "after": after_song,
                }, indent=2))
                reload_offset = len(game.log.read_text(errors="replace"))
                assert game.request("k", verified, reload_offset)[1] == advanced[4]
                assert native_hashes() == after_song, "Loading after a time song changed native flash"
                if args.time_song == "time":
                    game.restart_without_mods("uninstalled-song", args.native_observer, scene=111, day=1)
                print(f"Stock time song and the resulting checkpoint verified in {evidence}")
                return
            if args.owl_save:
                before_owl = native_hashes()
                runs["in-session"]["after"] = before_owl
                game.owl_save()
                end = time.monotonic() + 15
                while native_hashes() == before_owl and time.monotonic() < end:
                    game.check_health()
                    time.sleep(0.25)
                after_owl = native_hashes()
                assert after_owl != before_owl, "The original flash did not change after saving at the owl"
                (evidence / "native-save.json").write_text(json.dumps({"before": before_owl, "after": after_owl}, indent=2))
                game.restart_without_mods("uninstalled-owl", args.native_observer, scene=args.scene, day=args.day)
                print(f"Stock owl save and uninstalled replay verified in {evidence}")
                return
            if args.quick_smoke:
                if args.auto_checkpoint:
                    assert automatic.read_bytes() == automatic_snapshot
                verify_continuation(game, capture, position, original, original_position, clock_moves)
                for _ in range(args.samples):
                    committed_capture(game, capture, len(game.log.read_text(errors="replace")))
                print(f"Same-scene restoration and gameplay continuation verified. Evidence in {evidence}")
                return
            game.close_gracefully()
            runs["in-session"]["after"] = native_hashes()
            game.start("cold-start")
            game.load_original()
            time.sleep(2.0)
            runs["cold-start"] = {"before": native_hashes()}
            assert game.request("k", verified)[1] == original[4]
            time.sleep(0.4)
            verify_continuation(game, capture, position, original, original_position, clock_moves)
            if args.native_save:
                runs["cold-start"]["after"] = native_hashes()
                before_native = native_hashes()
                game.native_save()
                after_native = native_hashes()
                assert before_native != after_native, "The original flash did not change after native autosave"
                (evidence / "native-save.json").write_text(json.dumps({
                    "before": before_native, "after": after_native,
                }, indent=2))
                game.restart_without_mods("uninstalled")
                subprocess.run(["import", "-window", game.window, str(evidence / "uninstalled.png")],
                               check=True, timeout=10)
        finally:
            game.close()
            if game.present_log and game.present_log.is_file():
                shutil.copyfile(game.present_log, evidence / game.present_log.name)
            for run in runs.values():
                run.setdefault("after", native_hashes())
            (evidence / "native-hashes.json").write_text(json.dumps(runs, indent=2))
            for name, run in runs.items():
                assert run["after"] == run["before"], f"Native flash changed during {name} checkpoint operations"
    print(f"Repeated and cold restoration verified. Evidence in {evidence}")


if __name__ == "__main__":
    main()
