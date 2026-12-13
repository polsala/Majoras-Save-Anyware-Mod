#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Run production-package acceptance with stock gameplay input on disposable files."""

import argparse
import fcntl
import json
import math
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
from typing import NamedTuple
import zlib

from native_flash import native_identity, native_progress, native_records
from play_game import FLASH, GAME_ID, OBSERVER_ID, ROM, Game, committed_capture, digest, install_package, symbol_sections


CAPTURE = r"capture scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) size=(\d+) digest=([0-9a-f]{8})"
POSITION = r"captured position millimeters=(-?\d+),(-?\d+),(-?\d+)"
EXACT = r"restore scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) form=(\d+) exact_position=1"
LOADED = r"restore completed op=\d+ scene=(\d+) room=(\d+) .*frames=3 rollback=0 saved_tick=(\d+)"
SAMPLE = re.compile(r"native observer\] sample scene=(-?\d+) room=(-?\d+) day=(\d+) clock=(\d+) frame=(\d+) "
                    r"position_mm=(-?\d+),(-?\d+),(-?\d+) health=(\d+) magic=(\d+) rupees=(\d+) form=(\d+)")


class Frame(NamedTuple):
    scene: int
    room: int
    day: int
    clock: int
    frame: int
    position: tuple
    health: int
    magic: int
    rupees: int
    form: int


def samples(game, start=0):
    result = []
    for match in SAMPLE.finditer(game.log.read_text(errors="replace"), start):
        scene, room, day, clock, frame, x, y, z, health, magic, rupees, form = map(int, match.groups())
        result.append(Frame(scene, room, day, clock, frame, (x, y, z), health, magic, rupees, form))
    return result


def sample(game, start=0):
    game.wait_for(SAMPLE, start)
    return samples(game, start)[-1]


def move(game, direction, duration="0.35"):
    before = sample(game)
    start = offset(game)
    game.key(direction, duration)
    time.sleep(0.55)
    after = sample(game, start)
    assert math.dist(before.position, after.position) > 3000, (before, after)
    return after


def set_mods(profile, mods):
    (profile / "mods.json").write_text(json.dumps({"enabled_mods": mods, "mod_order": mods}))


def install_observer(profile, args, save_anywhere):
    shutil.copyfile(args.native_observer, profile / "mods" / "native_observer.nrm")
    (profile / "mod_config" / f"{OBSERVER_ID}.json").write_text(json.dumps({
        "mod_id": OBSERVER_ID, "mod_version": "1.0.0", "recomp_version": "1.2.2",
        "storage": {"gameplay_samples": "On"},
    }))
    set_mods(profile, ([GAME_ID] if save_anywhere else []) + [OBSERVER_ID])


def start_observed(game, name):
    game.start(name)
    game.file_selector()
    game.open_file(0)
    time.sleep(1)
    return sample(game)


def opened_progress(game):
    chunks = re.findall(r"native observer\] opened bytes=([0-9a-f]{4}):([0-9a-f]+)",
                        game.log.read_text(errors="replace"))
    assert [int(at, 16) for at, _ in chunks] == list(range(0, 0x100C, 64))
    data = bytes.fromhex("".join(chunk for _, chunk in chunks))
    assert len(data) == 0x100C
    return native_identity(data), native_progress(data)


def saved_pair(records, kind, slot=0):
    primary, backup = [record for record in records if record["type"] == kind and record["slot"] == slot]
    assert primary["copy"] == 0 and backup["copy"] == 1
    for field in ("identity", "checksum", "entrance", "clock", "day", "form", "progress"):
        assert primary[field] == backup[field], field
    return primary


def assert_native_open(game, saved):
    assert game.wait_for(r"native observer\] opened file=(\d+)")[1] == str(saved["slot"])
    identity, progress = opened_progress(game)
    # Sram_OpenSave resets magicLevel for the HUD to rebuild the meter. The
    # capacity flags and saved magic amount still come from the selected file.
    assert identity == saved["identity"]
    assert progress == {**saved["progress"], "magic_level": 0}, {
        name: (saved["progress"][name], value) for name, value in progress.items()
        if name != "magic_level" and value != saved["progress"][name]
    }
    return progress


def loaded(game, offset, capture, form):
    exact = game.wait_for(EXACT, offset)
    completion = game.wait_for(LOADED, exact.end())
    assert exact.groups() == (*capture.groups()[:4], str(form))
    assert completion.groups() == (capture[1], capture[2], capture[4])
    log = game.log.read_text(errors="replace")[offset:]
    assert "save manager opened" not in log and "Quick Load confirmation snapshot=" not in log
    assert log.count("shortcut direction=0400 action=6") == 1
    assert "Checkpoint restored." in log


def check_recovery(profile, flash):
    backups = list((profile / "saves" / "save-anywhere-native-recovery").rglob("*.saflash"))
    for path in backups:
        record = bytearray(path.read_bytes())
        assert record[:8] == b"SANATIVE" and record[208:] == flash.read_bytes()
        checksum = struct.unpack_from(">I", record, 20)[0]
        record[20:24] = bytes(4)
        assert zlib.crc32(record) == checksum
    return backups


def offset(game):
    return len(game.log.read_text(errors="replace"))


def install(game, args):
    profile = game.profile
    (profile / "saves").mkdir()
    (profile / "mods").mkdir()
    (profile / "mod_config").mkdir()
    (profile / ROM).symlink_to(args.rom.resolve())
    flash = profile / "saves" / FLASH
    shutil.copyfile(args.flash, flash)
    shutil.copyfile(args.flash, flash.with_suffix(".bin.bak"))
    (profile / "graphics.json").write_text(json.dumps({"res_option": "Original", "ds_option": 1,
                                                       "rr_option": "Manual", "rr_manual_value": 30}))
    mods = [] if args.mode.startswith("vanilla") else [GAME_ID]
    set_mods(profile, mods)
    if mods:
        settings = {"shortcuts": "L + R + D-Pad"} if args.alternate else {}
        if args.mode == "notifications":
            settings["notifications"] = "Off"
        if args.mode != "upgrade":
            install_package(profile, args.package, settings, write_config=args.mode != "defaults")
    return flash


def ordinary(game, args, flash):
    game.start("in-session")
    game.load_original()
    time.sleep(6)
    before = digest(flash)
    unchanged_backup = digest(flash.with_suffix(".bin.bak"))
    if game.controller_fixture:
        start = offset(game)
        game.pad("ambiguous")
        rejected = game.wait_for("Use one D-pad direction per shortcut.", start)
        game.wait_for(r"input held=0000 .*released=", rejected.end())
        commands = game.log.read_text(errors="replace")[start:]
        assert "shortcut direction=" not in commands and "save manager opened" not in commands
    game.request("k", "No Quick Save available.", offset(game))
    assert not list((game.profile / "saves").rglob("*.saflash"))
    game.request("i", "save manager opened", offset(game))
    game.screenshot("save-manager")
    game.click(1069, 155)
    time.sleep(0.5)
    game.screenshot("continued-after-manager")
    # Cancel an intentionally deferred capture while paused.
    game.key("Return")
    time.sleep(0.55)
    game.request("l", "Save queued for a later supported frame", offset(game))
    game.request("j", "Pending checkpoint operation canceled.", offset(game))
    assert not list((game.profile / "saves").rglob("*.mmsave"))
    game.key("Return")
    time.sleep(0.8)
    game.key("w", duration="0.75")
    time.sleep(0.75)
    positions = set()
    for cycle in range(args.cycles):
        if cycle and (args.cycles < 10 or cycle % 10 == 0):
            game.key("w", duration="0.35")
            time.sleep(0.7)
        begin = offset(game)
        last, record = committed_capture(game, CAPTURE, begin)
        positions.add(game.wait_for(POSITION, begin).groups())
        assert game.log.read_text(errors="replace")[begin:].count("shortcut direction=0100 action=5") == 1
        assert "save manager opened" not in game.log.read_text(errors="replace")[begin:]
        # A controlled walk changes the live position before each load.
        walk = ("w", "a", "s", "d")[cycle % 4]
        game.key(walk, duration="0.20")
        time.sleep(0.7)
        start = offset(game)
        game.chord("k")
        loaded(game, start, last, record[86])
        time.sleep(0.4)

    assert len(positions) >= min(3, args.cycles), "Repeated cycles did not cover distinct saved positions"
    assert len(check_recovery(game.profile, flash)) == args.cycles
    assert digest(flash) == before and digest(flash.with_suffix(".bin.bak")) == unchanged_backup
    game.close_gracefully()
    game.start("cold-start")
    game.load_original()
    time.sleep(6)
    start = offset(game)
    game.chord("k")
    loaded(game, start, last, record[86])
    game.screenshot("cold-restored")
    assert len(check_recovery(game.profile, flash)) == args.cycles + 1
    primary, = (game.profile / "saves").rglob("4.mmsave")
    backup = primary.with_suffix(".mmsave.bak")
    if backup.exists():
        backup.rename(backup.with_suffix(".held"))
    primary.write_bytes(b"corrupt checkpoint")
    game.request("k", "Checkpoint integrity check failed.", offset(game))
    assert primary.read_bytes() == b"corrupt checkpoint"
    assert len(check_recovery(game.profile, flash)) == args.cycles + 1
    assert digest(flash) == before and digest(flash.with_suffix(".bin.bak")) == unchanged_backup
    game.close_gracefully()
    return {"cycles": args.cycles, "distinct_positions": len(positions), "flash_before": before,
            "flash_after": digest(flash), "native_records": native_records(flash)}


def native_autosave(game, args, flash):
    game.start("native-start")
    game.load_original(modded=not args.mode.startswith("vanilla"), observation=r"Loaded entrance: -?\d+ in scene: \d+")
    time.sleep(6)
    original = native_records(flash)
    before = digest(flash)
    game.screenshot("native-initial-spawn")
    if args.mode.endswith("replay"):
        game.close_gracefully()
        assert digest(flash) == before
        return {"mode": args.mode, "flash_before": before, "flash_after": digest(flash),
                "records": original}
    if args.mode == "after-checkpoint":
        last, record = committed_capture(game, CAPTURE, offset(game))
        game.key("d", duration="0.35")
        time.sleep(0.7)
        start = offset(game)
        game.chord("k")
        loaded(game, start, last, record[86])
        assert digest(flash) == before
        assert len(check_recovery(game.profile, flash)) == 1
    game.key("d", duration="0.35")
    deadline = time.monotonic() + 255  # stock first-autosave interval plus stabilization
    while time.monotonic() < deadline:
        game.check_health()
        if digest(flash) != before and not flash.with_suffix(".bin.temp").exists():
            saved = native_records(flash)
            if saved != original and any(record["type"] == 2 for record in saved):
                break
        time.sleep(0.25)
    else:
        raise AssertionError("Natural autosave did not commit")
    game.close_gracefully()
    after = digest(flash)
    assert native_records(flash) == saved
    for path in (game.profile / "mods").iterdir():
        path.unlink()
    (game.profile / "mods.json").write_text(json.dumps({"enabled_mods": [], "mod_order": []}))
    game.start("native-reopened")
    game.load_original(modded=False)
    opened = game.wait_for(r"Loaded entrance: (-?\d+) in scene: (\d+)")
    time.sleep(2)
    game.screenshot("native-reopened")
    game.close_gracefully()
    assert digest(flash) == after
    return {"mode": args.mode, "flash_before": before, "flash_after": after,
            "records_before": original, "records_after": saved, "reopened": opened.groups()}


def deku_bubble(game):
    before = sample(game)
    assert before.form == 3 and before.magic >= 2, before
    game.key("Shift_L", "0.60")
    time.sleep(1.0)
    game.key("space")  # Return from stock first-person aiming after firing.
    time.sleep(0.7)
    after = sample(game)
    assert after.magic == before.magic - 2, (before, after)
    return after


def assert_same_progress(expected, actual):
    assert actual == expected, {key: (expected[key], actual[key]) for key in expected if expected[key] != actual[key]}


def native_progression(game, args, flash):
    modded = args.mode == "progression"
    install_observer(game.profile, args, modded)
    original = native_records(flash)
    original_save = saved_pair(original, 2)
    assert original_save["progress"]["rupees"] > 0 and original_save["progress"]["magic_acquired"]
    before = digest(flash)
    initial = start_observed(game, "progress-start")
    assert_native_open(game, original_save)
    progress = deku_bubble(game)
    assert progress.magic == original_save["progress"]["magic"] - 2
    move(game, "w", "0.25")
    if modded:
        start = offset(game)
        game.chord("l")
        data = checkpoint_data(checkpoint_file(game))
        assert_captured(game, data, start)
        discarded = deku_bubble(game)
        source = move(game, "w", "0.45")
        start = offset(game)
        game.chord("k")
        restored = assert_restored(game, data, source, start)
        assert restored.magic == progress.magic and restored.magic != discarded.magic
        assert (restored.health, restored.rupees) == (progress.health, progress.rupees)
        assert game.shortcut_count == 2
        assert digest(flash) == before and len(check_recovery(game.profile, flash)) == 1

    assert move(game, "a").scene == initial.scene
    game.wait_for(r"native observer\] autosave scene=\d+ file=0 clock=\d+", timeout=255)
    deadline = time.monotonic() + 10
    while (digest(flash) == before or flash.with_suffix(".bin.temp").exists()) and time.monotonic() < deadline:
        game.check_health()
        time.sleep(0.1)
    assert digest(flash) != before and not flash.with_suffix(".bin.temp").exists()
    game.close_gracefully()
    saved = native_records(flash)
    autosave = saved_pair(saved, 2)
    assert autosave["identity"] == original_save["identity"]
    expected_resources = {"health": progress.health, "magic": progress.magic, "rupees": progress.rupees}
    assert {field: autosave["progress"][field] for field in expected_resources} == expected_resources
    assert [r for r in saved if (r["group"], r["slot"]) != ("owl", 0)] == [
        r for r in original if (r["group"], r["slot"]) != ("owl", 0)]

    if modded:
        (game.profile / "mods" / "save_anywhere.nrm").unlink()
        (game.profile / "mods" / "save_anywhere_storage.so").unlink()
        set_mods(game.profile, [OBSERVER_ID])
    persisted = digest(flash)
    reopened = start_observed(game, "progress-reopened-without-save-anywhere")
    opened = assert_native_open(game, autosave)
    assert reopened.scene == 111 and digest(flash) == persisted
    assert (reopened.health, reopened.magic, reopened.rupees) == (progress.health, progress.magic, progress.rupees)
    evidence = {"original": original, "gameplay": progress._asdict(), "autosave": autosave,
                "reopened": reopened._asdict(), "reopened_progress": opened}
    (game.evidence / "native-autosave.json").write_text(json.dumps(evidence, indent=2))
    cycle = saved_pair(song_of_time(game, flash, diagnostics=False, observed=True), 0)
    assert cycle["identity"] == autosave["identity"] and cycle["progress"]["rupees"] == 0
    for field in ("max_health", "magic_capacity", "magic_acquired", "masks", "equipment", "owl_flags"):
        assert cycle["progress"][field] == autosave["progress"][field], field
    game.close_gracefully()
    return {**evidence, "song_of_time": cycle}


def wait_for_color(game, name, crop, matches, count):
    screenshot = game.evidence / (name + ".png")
    deadline = time.monotonic() + 20
    while time.monotonic() < deadline:
        game.screenshot(name)
        pixels = subprocess.check_output(
            ["convert", str(screenshot), "-crop", crop, "-depth", "8", "rgb:-"], timeout=5
        )
        if sum(matches(r, g, b) for r, g, b in zip(pixels[::3], pixels[1::3], pixels[2::3])) > count:
            return
        time.sleep(0.35)
    raise AssertionError(f"The expected stock UI did not appear. See {screenshot}")


def prepare_song_of_time(game, observed):
    start = offset(game)
    game.key("k", duration="0.22")  # Recompiled's stock D-pad ocarina binding.
    if observed:
        game.wait_for(r"native observer\] ocarina ready", start)
    else:
        time.sleep(1.0)
    game.screenshot("ocarina-" + str(start))
    for note in ("Right", "space", "Down") * 2:
        game.key(note, duration="0.16" if observed else "0.22")
        time.sleep(0.12 if observed else 0.20)
    wait_for_color(game, "song-choice-" + str(start), "120x95+280+646",
                   lambda r, g, b: r < 100 and g > 125 and b < 100, 350)
    return start


def song_of_time(game, flash, diagnostics=True, observed=False):
    start = prepare_song_of_time(game, observed)
    game.key("space")
    return wait_for_cycle_save(game, flash, start, diagnostics, observed)


def wait_for_cycle_save(game, flash, start, diagnostics, observed):
    if diagnostics:
        game.wait_for(r"native flash admission=1 page=0 ", start, timeout=30)
    if observed:
        initialized = game.wait_for(r"native observer\] initialized scene=111 ", start, timeout=90)
        game.wait_for(r"native observer\] playable scene=111 ", initialized.end(), timeout=120)
    else:
        game.wait_for(r"gameplay initialized scene=111 ", start, timeout=90)
        wait_for_color(game, "clock-town-ready-" + str(start), "260x240+920+580",
                       lambda r, g, b: r < 80 and g > 155 and b > 155, 600)
    game.key("w", duration="0.35")
    time.sleep(0.8)
    assert not flash.with_suffix(".bin.temp").exists()
    records = native_records(flash)
    assert all(record["type"] == 0 for record in records if record["group"] == "cycle")
    assert all(record["group"] != "owl" for record in records)
    return records


def cross_scene(game, args, flash):
    game.start("cross-scene")
    game.load_original()
    time.sleep(6)
    game.key("Shift_L")
    time.sleep(1.0)
    game.key("s", duration="0.33")
    time.sleep(0.9)
    captured, record = committed_capture(game, CAPTURE, offset(game))
    assert captured[1] == "70", "The ordinary Woodfall owl fixture is required"
    song_of_time(game, flash)
    after_song = digest(flash)
    start = offset(game)
    game.chord("k")
    loaded(game, start, captured, record[86])
    game.screenshot("returned-to-woodfall")
    assert digest(flash) == after_song
    assert len(check_recovery(game.profile, flash)) == 1
    song_of_time(game, flash)
    game.close_gracefully()
    return {"target_scene": captured[1], "source_scene": 111, "restored_clock": captured[4],
            "native_after_first_song": after_song, "native_records": native_records(flash)}


def save_at_owl(game, flash, name, diagnostics=True):
    start = offset(game)
    before = digest(flash)
    game.input("keydown", "q", "sleep", "0.12", "keydown", "w", "sleep", "0.55", "keyup", "w", "q")
    time.sleep(0.6)
    game.key("space")
    time.sleep(3)
    game.screenshot(name + "-intro")
    game.key("space")
    time.sleep(2)
    game.key("space")
    wait_for_color(game, name + "-choice", "120x95+280+646",
                   lambda r, g, b: r < 100 and g > 125 and b < 100, 350)
    game.key("s", duration="0.35")
    game.key("space")
    save_event = r"native flash admission=1 page=256 " if diagnostics else r"native observer\] owl save scene=70 file=0"
    game.wait_for(save_event, start, timeout=20)
    deadline = time.monotonic() + 10
    while time.monotonic() < deadline:
        if digest(flash) != before and not flash.with_suffix(".bin.temp").exists():
            saved = native_records(flash)
            if any(record["type"] == 1 for record in saved):
                time.sleep(6)  # Let the stock Owl save-and-quit sequence reach the title.
                return saved
        time.sleep(0.2)
    raise AssertionError("The stock Owl Statue did not commit a valid owl save")


def owl_save(game, args, flash):
    stock = args.mode == "vanilla-owl"
    install_observer(game.profile, args, save_anywhere=not stock)
    initial = native_records(flash)
    assert start_observed(game, "owl-before-restore").scene == 70
    assert_native_open(game, saved_pair(initial, 1))
    game.key("Shift_L")
    time.sleep(1.5)
    if stock:
        saved = saved_pair(save_at_owl(game, flash, "stock", diagnostics=False), 1)
        game.close_gracefully()
        assert start_observed(game, "stock-owl-reopened").scene == 70
        assert_native_open(game, saved)
        game.close_gracefully()
        return {"initial": initial, "owl": saved}
    captured, record = committed_capture(game, CAPTURE, offset(game))
    assert captured[1] == "70", "The ordinary Woodfall owl fixture is required"
    original = save_at_owl(game, flash, "before")
    game.close_gracefully()
    game.start("owl-after-restore")
    game.load_original()
    time.sleep(6)
    game.key("Shift_L")
    time.sleep(1.5)
    persisted_before_load = digest(flash)
    start = offset(game)
    game.chord("k")
    loaded(game, start, captured, record[86])
    assert digest(flash) == persisted_before_load and len(check_recovery(game.profile, flash)) == 1
    time.sleep(1.5)
    restored = save_at_owl(game, flash, "after")
    persisted_after_save = digest(flash)
    game.restart_without_mods("native-owl-reopened", args.native_observer, scene=70, day=int(captured[3]))
    assert_native_open(game, saved_pair(restored, 1))
    game.screenshot("native-owl-reopened")
    game.close_gracefully()
    assert digest(flash) == persisted_after_save
    assert native_records(flash) == restored
    assert_same_progress(saved_pair(original, 1)["progress"], saved_pair(restored, 1)["progress"])
    return {"initial": initial, "before_restore": original, "after_restore": restored, "owl": saved_pair(restored, 1)}


def checkpoint_file(game, previous=None):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        game.check_health()
        files = list((game.profile / "saves").rglob("4.mmsave"))
        if files:
            checkpoint, = files
            data = checkpoint_data(checkpoint)
            if previous is None or data[68:76] != previous[68:76]:
                return checkpoint
        time.sleep(0.05)
    raise AssertionError("The single Quick Save press did not commit a checkpoint")


def checkpoint_data(path):
    data = path.read_bytes()
    assert data[:8] == b"MMSAVE\r\n" and struct.unpack_from(">HH", data, 8) == (1, 208)
    assert data[57] == 4 and not data[58] & 2
    assert int.from_bytes(data[68:76], "big") > 0
    assert len(data) == 208 + struct.unpack_from(">I", data, 76)[0]
    assert zlib.crc32(data[:20] + bytes(4) + data[24:]) == struct.unpack_from(">I", data, 20)[0]
    return data


def checkpoint_location(data):
    scene, room, day, clock = struct.unpack_from(">hBBH", data, 80)
    point = struct.unpack_from(">3f", dict(symbol_sections(data))[4], 15)
    return (scene, room, day), clock, tuple(value * 1000 for value in point)


def assert_captured(game, data, start):
    place, clock, point = checkpoint_location(data)
    assert any(frame[:3] == place and (frame.clock - clock) % 65536 <= 3 and
               math.dist(frame.position, point) < 20 for frame in samples(game, start)), (place, clock, point)


def overlay(game, name):
    game.screenshot(name)
    path = game.evidence / (name + ".png")

    def pixels(crop, match):
        rgb = subprocess.check_output(["convert", str(path), "-crop", crop, "-depth", "8", "rgb:-"], timeout=5)
        return sum(match(r, g, b) for r, g, b in zip(rgb[::3], rgb[1::3], rgb[2::3]))

    # Read the flat fills of the three UI elements, away from their text and rounded edges.
    shade = lambda r, g, b: 8 <= r <= 24 and 6 <= g <= 21 and 20 <= b <= 32
    manager = pixels("240x100+755+330", lambda r, g, b: (r, g, b) == (32, 24, 51)) > 2500
    confirm = pixels("35x105+878+353", shade) > 3000 and not manager
    toast = pixels("8x26+1227+44", shade) > 160 and not manager
    return manager, confirm, toast


def assert_restored(game, data, source, start):
    place, clock, point = checkpoint_location(data)
    assert source[:3] != place or math.dist(source.position, point) > 12000, source
    game.wait_for(rf"native observer\] initialized scene={place[0]}\b", start)
    time.sleep(1.0)
    log = game.log.read_text(errors="replace")[start:]
    assert re.findall(r"native observer\] initialized scene=(-?\d+)", log) == [str(place[0])], log[-3000:]
    observed = samples(game, start + log.index("native observer] initialized scene="))
    frames = [frame for frame in observed
              if frame[:3] == place and math.dist(frame.position, point) < 1500]
    assert len({frame.frame for frame in frames}) >= 4, frames
    first, last = frames[0], observed[-1]
    assert last == frames[-1], (last, frames[-1])
    assert (first.clock - clock) % 65536 <= 3 * (first.frame + 1), (clock, first)
    assert (last.clock - first.clock) % 65536 <= 3 * (last.frame - first.frame), (first, last)
    return last


def published_defaults(game, args, flash):
    config = game.profile / "mod_config" / f"{GAME_ID}.json"
    assert not config.exists()
    install_observer(game.profile, args, save_anywhere=True)
    start_observed(game, "unmodified-defaults")
    before = digest(flash)
    backup = digest(flash.with_suffix(".bin.bak"))
    start = offset(game)
    game.chord("l")
    checkpoint = checkpoint_file(game)
    data = checkpoint_data(checkpoint)
    assert_captured(game, data, start)
    assert overlay(game, "save-result") == (False, False, True)
    source = move(game, "w", "0.45")
    start = offset(game)
    game.chord("k")
    restored = assert_restored(game, data, source, start)
    assert overlay(game, "load-result") == (False, False, True)
    moved = move(game, "a")
    time.sleep(3.5)
    assert overlay(game, "completion-expired") == (False, False, False)
    assert len(check_recovery(game.profile, flash)) == 1
    assert game.shortcut_count == 2
    assert "[Save Anywhere]" not in game.log.read_text(errors="replace")
    assert not config.exists() or json.loads(config.read_text())["storage"].get("diagnostics", "Off") == "Off"
    game.close_gracefully()
    assert before == digest(flash) and backup == digest(flash.with_suffix(".bin.bak"))
    return {"checkpoint_sha256": digest(checkpoint), "flash_before": before, "flash_after": digest(flash),
            "source": source._asdict(), "restored": restored._asdict(), "continued": moved._asdict()}


def hold_storage(game, gate, key, message, name):
    gate.with_suffix(".ready").unlink(missing_ok=True)
    gate.touch()
    progress = game.request(key, message, offset(game))
    deadline = time.monotonic() + 5
    while not gate.with_suffix(".ready").exists() and time.monotonic() < deadline:
        game.check_health()
        time.sleep(0.05)
    assert gate.with_suffix(".ready").exists()
    assert overlay(game, name)[2]
    return progress


def notifications(game, args, flash):
    install_observer(game.profile, args, save_anywhere=True)
    before = digest(flash)
    start_observed(game, "notifications-off")
    saved = game.request("l", r"Checkpoint saved\.", offset(game))
    path = checkpoint_file(game)
    data = checkpoint_data(path)
    assert overlay(game, "silent-save") == (False, False, False)
    source = move(game, "w", "0.45")
    start = offset(game)
    game.chord("k")
    assert_restored(game, data, source, start)
    assert overlay(game, "silent-load") == (False, False, False)
    move(game, "a")

    with path.with_name("transaction.lock").open("a") as lock:
        fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
        game.request("l", "Storage operation could not be confirmed", saved.end())
        assert overlay(game, "storage-error") == (False, False, True)
        assert checkpoint_data(path) == data
    time.sleep(3.5)
    assert overlay(game, "storage-error-expired") == (False, False, False)
    move(game, "w", "0.25")

    for action in ("cancel", "expire"):
        game.key("Return")
        time.sleep(0.7)
        queued = game.request("l", "Save queued for a later supported frame", offset(game))
        assert overlay(game, f"queued-{action}")[2]
        if action == "cancel":
            game.request("j", "Pending checkpoint operation canceled", queued.end())
        else:
            game.wait_for("The queued save expired", queued.end())
        assert overlay(game, f"deferred-{action}")[2]
        game.key("Return")
        time.sleep(3.6)
        assert overlay(game, f"deferred-{action}-cleared") == (False, False, False)
        assert checkpoint_data(path) == data
        move(game, "a" if action == "cancel" else "d", "0.25")

    gate = game.profile / "storage-gate-write"
    try:
        progress = hold_storage(game, gate, "l", "Saving checkpoint…", "held-storage-operation")
        move(game, "w", "0.25")
        timed_out = game.wait_for("Storage is still working. The disk change may still complete", progress.end(), timeout=13)
        assert overlay(game, "write-timeout")[2]
        assert checkpoint_data(path) == data
        # A newer rejection supersedes the stalled write's warning.
        game.request("l", "Another checkpoint operation is already in progress", timed_out.end())
    finally:
        gate.unlink(missing_ok=True)
    checkpoint_file(game, data)
    game.wait_for("The pending disk change completed", timed_out.end())
    assert overlay(game, "newer-toast-after-late-completion")[2]
    time.sleep(3.5)
    assert overlay(game, "late-write-cleared") == (False, False, False)
    move(game, "a", "0.25")
    assert digest(flash) == before

    data = checkpoint_data(path)
    song_start = prepare_song_of_time(game, observed=True)
    gate = game.profile / "storage-gate-read"
    try:
        progress = hold_storage(game, gate, "k", "Loading checkpoint…", "progress-before-scene-transition")
        game.key("space")
        canceled = game.wait_for("The pending checkpoint operation was canceled because the scene changed", progress.end())
        initialized = game.wait_for(r"native observer\] initialized scene=", canceled.end())
        assert "Storage timed out" not in game.log.read_text(errors="replace")[progress.end():initialized.end()]
        time.sleep(0.25)
        assert overlay(game, "scene-transition-cleared") == (False, False, False)
    finally:
        gate.unlink(missing_ok=True)
    game.wait_for(r"discarded op=\d+ after gameplay changed", progress.end())
    wait_for_cycle_save(game, flash, song_start, diagnostics=True, observed=True)
    assert checkpoint_data(path) == data and len(list((game.profile / "saves").rglob("*.saflash"))) == 1
    assert overlay(game, "late-previous-scene-cleared") == (False, False, False)
    move(game, "a")
    game.close_gracefully()
    return {"success_toasts": "disabled", "storage_error": "expired", "deferred_cancel": "expired",
            "deferred_timeout": "expired", "storage_timeout": "expired", "late_write": "newer toast preserved",
            "scene_transition": "overlay cleared and stale completion discarded"}


def upgrade(game, args, flash):
    confirm, shortcut, notifications = {
        "missing": (None, "L + Z + D-Pad", "On"),
        "on": ("On", "L + Z + D-Pad", "On"),
        "off": ("Off", "L + Z + D-Pad", "On"),
        "custom-shortcut": ("Off", "L + R + D-Pad", "On"),
        "notifications-off": ("Off", "L + Z + D-Pad", "Off"),
    }[args.upgrade_config]
    assert digest(args.previous_package) == "4c1ec1cce682e1909c9bb1b1185c7990c71c36b2accdeda4bfe01f12ff2b4d78"
    settings = {"shortcuts": shortcut, "notifications": notifications, "auto_interval": 240}
    if confirm is not None:
        settings["confirm_load"] = confirm
    assert install_package(game.profile, args.previous_package, settings) == "1.0.0"
    if shortcut == "L + R + D-Pad":
        game.modifier_keys = ("e", "r")
    install_observer(game.profile, args, save_anywhere=True)
    original = native_records(flash)
    before = digest(flash)
    backup = digest(flash.with_suffix(".bin.bak"))
    start_observed(game, "published-1.0.0")
    game.chord("l")
    path = checkpoint_file(game)
    older = checkpoint_data(path)
    move(game, "w", "0.75")
    old_start = offset(game)
    game.chord("l")
    assert checkpoint_file(game, older) == path
    newer = checkpoint_data(path)
    assert_captured(game, newer, old_start)
    previous_path = path.with_suffix(".mmsave.bak")
    assert checkpoint_data(previous_path) == older
    game.close_gracefully()

    config = game.profile / "mod_config" / f"{GAME_ID}.json"
    if confirm is None:
        raw = json.loads(config.read_text())
        raw["storage"].pop("confirm_load", None)
        config.write_text(json.dumps(raw))
    recorded_config = config.read_bytes()
    # Replace the two distributed files in place. Leave every existing save and setting in the profile.
    assert install_package(game.profile, args.package, write_config=False) != "1.0.0"
    assert config.read_bytes() == recorded_config
    initial = start_observed(game, "after-upgrade")
    assert checkpoint_data(path) == newer and checkpoint_data(previous_path) == older
    assert initial.scene == checkpoint_location(newer)[0][0]
    start = offset(game)
    game.chord("k")
    if confirm == "On":
        game.wait_for(r"Quick Load confirmation snapshot=", start)
        assert overlay(game, "dedicated-confirmation")[:2] == (False, True)
        assert not list((game.profile / "saves").rglob("*.saflash"))
        game.click(472, 511)
    restored = assert_restored(game, newer, initial, start)
    assert overlay(game, "upgraded-load") == (False, False, notifications == "On")
    move(game, "a")
    log = game.log.read_text(errors="replace")[start:]
    assert "save manager opened" not in log and log.count("shortcut direction=0400 action=6") == 1
    assert ("Quick Load confirmation snapshot=" in log) == (confirm == "On")
    assert "rollback=0" in log
    recoveries = check_recovery(game.profile, flash)
    assert len(recoveries) == 1
    assert game.shortcut_count == 3
    game.close_gracefully()
    assert before == digest(flash) and backup == digest(flash.with_suffix(".bin.bak"))
    assert native_records(flash) == original
    assert checkpoint_data(path) == newer and checkpoint_data(previous_path) == older
    assert newer[28:57] == older[28:57] == bytes([original[0]["slot"]]) + bytes.fromhex(original[0]["identity"])
    saved_settings = json.loads(config.read_text())["storage"]
    assert all(saved_settings[key] == value for key, value in settings.items())
    assert saved_settings.get("confirm_load", "Off") == (confirm or "Off")
    return {"stored_confirmation": confirm, "effective_confirmation": confirm or "Off", "settings": saved_settings,
            "slot": newer[28], "identity": newer[29:57].hex(), "checkpoint_generation": newer[68:76].hex(),
            "backup_generation": older[68:76].hex(), "restored": restored._asdict(), "native_sha256": before,
            "native_backup_sha256": backup, "previous_package_sha256": digest(args.previous_package)}


def interrupted(game, args, flash):
    game.start("interrupted-restore")
    game.load_original()
    time.sleep(6)
    before = digest(flash)
    committed_capture(game, CAPTURE, offset(game))
    checkpoint = checkpoint_file(game)
    saved = digest(checkpoint)
    start = offset(game)
    game.input("keydown", "e", "q", "k")
    try:
        game.wait_for("Restoring checkpoint", start)
        game.process.kill()
        assert game.process.wait(timeout=10) < 0
    finally:
        # Release host keys after the process has terminated.
        subprocess.run(["xdotool", "keyup", "k", "q", "e"], check=True)
    assert "restore completed" not in game.log.read_text(errors="replace")[start:]
    assert digest(flash) == before and digest(checkpoint) == saved
    assert len(check_recovery(game.profile, flash)) == 1
    for path in (game.profile / "mods").iterdir():
        path.unlink()
    (game.profile / "mods.json").write_text(json.dumps({"enabled_mods": [], "mod_order": []}))
    game.start("unmodded-after-interruption")
    game.load_original(modded=False)
    game.close_gracefully()
    assert before == digest(flash)
    return {"flash_before": before, "flash_after": digest(flash), "checkpoint_sha256": saved}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for filename in ("game", "rom", "flash", "package", "evidence"):
        parser.add_argument("--" + filename, type=Path, required=True)
    parser.add_argument("--virtual-controller", type=Path)
    parser.add_argument("--storage-delay", type=Path, help="Linux storage gate fixture for the notification scenario")
    parser.add_argument("--native-observer", type=Path, default=Path("build/save_anywhere_native_observer.nrm"))
    parser.add_argument("--previous-package", type=Path, help="Published 1.0.0 Linux ZIP for the upgrade scenario")
    parser.add_argument("--upgrade-config", choices=("missing", "on", "off", "custom-shortcut", "notifications-off"),
                        default="missing")
    parser.add_argument("--stock-result", type=Path, help="Compare a progression or Owl result with its stock run")
    parser.add_argument("--alternate", action="store_true", help="Use the optional L + R keyboard chord")
    parser.add_argument("--cycles", type=int, default=30)
    parser.add_argument("--mode", choices=("ordinary", "cross-scene", "owl-save", "defaults", "upgrade", "interrupted", "vanilla",
                                           "enabled", "after-checkpoint", "vanilla-replay", "enabled-replay",
                                           "progression", "vanilla-progression", "vanilla-owl", "notifications"),
                        default="ordinary")
    args = parser.parse_args()
    if args.cycles < 1:
        parser.error("--cycles must be positive")
    if args.alternate and (args.virtual_controller or args.mode != "ordinary"):
        parser.error("--alternate uses the ordinary keyboard suite")
    if args.mode in ("owl-save", "vanilla-owl", "defaults", "upgrade", "progression", "vanilla-progression",
                     "notifications") and not args.native_observer.is_file():
        parser.error("Build the read-only native observer with make game-probe")
    if args.mode == "notifications" and not (args.storage_delay and args.storage_delay.is_file()):
        parser.error("--mode notifications requires the --storage-delay fixture")
    if args.mode == "upgrade" and not args.previous_package:
        parser.error("--mode upgrade requires the published --previous-package")
    if args.mode == "upgrade" and args.virtual_controller and args.upgrade_config == "custom-shortcut":
        parser.error("The custom shortcut scenario uses the L + R keyboard mapping")
    if args.stock_result and args.mode not in ("progression", "owl-save"):
        parser.error("--stock-result compares progression or owl-save with its stock run")
    if not os.environ.get("SA_GAME_TEST_XVFB"):
        os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1280x900x24", "env", "SA_GAME_TEST_XVFB=1",
                             sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]])
    args.evidence.mkdir()
    with tempfile.TemporaryDirectory(prefix="save-anywhere-ordinary-") as directory:
        game = Game(args.game.resolve(), Path(directory), args.evidence)
        game.controller_fixture = args.virtual_controller
        game.storage_delay_fixture = args.storage_delay
        if args.alternate:
            game.modifier_keys = ("e", "r")
        flash = install(game, args)
        (args.evidence / "inputs.json").write_text(json.dumps({
            "package_sha256": digest(args.package), "runtime_sha256": digest(args.game),
            "initial_flash_sha256": digest(flash), "mode": args.mode,
            "controller": bool(args.virtual_controller),
        }, indent=2))
        try:
            run = {"ordinary": ordinary, "cross-scene": cross_scene, "owl-save": owl_save, "defaults": published_defaults,
                   "upgrade": upgrade, "progression": native_progression, "vanilla-progression": native_progression,
                   "notifications": notifications, "vanilla-owl": owl_save,
                   "interrupted": interrupted}.get(args.mode, native_autosave)
            result = run(game, args, flash)
            (args.evidence / "result.json").write_text(json.dumps(result, indent=2))
            if args.stock_result:
                stock = json.loads(args.stock_result.read_text())
                original, checks = ("original", ("autosave", "song_of_time")) if args.mode == "progression" else ("initial", ("owl",))
                assert stock[original] == result[original]
                for key in checks:
                    assert_same_progress(stock[key]["progress"], result[key]["progress"])
        finally:
            game.close()


if __name__ == "__main__":
    main()
