#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Run production-package acceptance with stock gameplay input on disposable files."""

import argparse
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time
import zlib

from play_game import FLASH, GAME_ID, ROM, Game, committed_capture, digest, install_package


CAPTURE = r"capture scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) size=(\d+) digest=([0-9a-f]{8})"
POSITION = r"captured position millimeters=(-?\d+),(-?\d+),(-?\d+)"
EXACT = r"restore scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) form=(\d+) exact_position=1"
LOADED = r"restore completed op=\d+ scene=(\d+) room=(\d+) .*frames=3 rollback=0 saved_tick=(\d+)"


def native_records(path):
    flash = path.read_bytes()
    assert len(flash) == 0x20000
    records = []
    for label, offsets, size in (("cycle", (0, 0x2000, 0x4000, 0x6000), 0x100c),
                                 ("owl", (0x8000, 0xc000, 0x10000, 0x14000), 0x3ca0)):
        for offset in offsets:
            data = flash[offset:offset + size]
            if data[0x24:0x2a] == b"ZELDA3":
                assert (sum(data) - sum(data[0x100a:0x100c])) & 0xffff == struct.unpack_from(">H", data, 0x100a)[0]
                records.append({"group": label, "offset": offset, "type": data[0x23], "form": data[0x20],
                                "entrance": struct.unpack_from(">I", data)[0],
                                "clock": struct.unpack_from(">H", data, 0x0c)[0],
                                "day": struct.unpack_from(">I", data, 0x18)[0]})
    return records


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
    (profile / "mods.json").write_text(json.dumps({"enabled_mods": mods, "mod_order": mods}))
    if mods:
        settings = {"shortcuts": "L + R + D-Pad"} if args.alternate else None
        install_package(profile, args.package, settings)
        if args.mode == "defaults":
            (profile / "mod_config" / f"{GAME_ID}.json").unlink()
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


def song_of_time(game, flash):
    start = offset(game)
    game.key("k", duration="0.35")  # Recompiled's stock D-pad ocarina binding.
    time.sleep(1.0)
    game.screenshot("ocarina-" + str(start))
    for note in ("Right", "space", "Down") * 2:
        game.key(note, duration="0.22")
        time.sleep(0.20)
    wait_for_color(game, "song-choice-" + str(start), "120x95+280+646",
                   lambda r, g, b: r < 100 and g > 125 and b < 100, 350)
    game.key("space")
    game.wait_for(r"native flash admission=1 page=0 ", start, timeout=30)
    game.wait_for(r"gameplay initialized scene=111 ", start, timeout=90)
    wait_for_color(game, "clock-town-ready-" + str(start), "260x240+920+580",
                   lambda r, g, b: r < 80 and g > 155 and b > 155, 600)
    game.key("w", duration="0.35")
    time.sleep(0.8)
    assert not flash.with_suffix(".bin.temp").exists()
    records = native_records(flash)
    assert all(record["type"] == 0 for record in records if record["group"] == "cycle")
    assert all(record["group"] != "owl" for record in records)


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


def save_at_owl(game, flash, name):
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
    game.wait_for(r"native flash admission=1 page=256 ", start, timeout=20)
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
    game.start("owl-before-restore")
    game.load_original()
    time.sleep(6)
    game.key("Shift_L")
    time.sleep(1.5)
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
    game.screenshot("native-owl-reopened")
    game.close_gracefully()
    assert digest(flash) == persisted_after_save
    assert native_records(flash) == restored
    return {"before_restore": original, "after_restore": restored}


def checkpoint_file(game):
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        game.check_health()
        files = list((game.profile / "saves").rglob("4.mmsave"))
        if files:
            checkpoint, = files
            data = bytearray(checkpoint.read_bytes())
            checksum = struct.unpack_from(">I", data, 20)[0]
            data[20:24] = bytes(4)
            assert zlib.crc32(data) == checksum
            return checkpoint
        time.sleep(0.05)
    raise AssertionError("The single Quick Save press did not commit a checkpoint")


def published_defaults(game, args, flash):
    game.start("unmodified-defaults")
    game.load_original(modded=False)
    time.sleep(6)
    before = digest(flash)
    game.chord("l")
    checkpoint = checkpoint_file(game)
    game.screenshot("save-result")
    game.key("w", duration="0.45")
    time.sleep(0.65)
    game.screenshot("before-load")
    game.chord("k")
    time.sleep(2.4)
    game.screenshot("load-result")
    assert len(check_recovery(game.profile, flash)) == 1
    assert before == digest(flash)
    game.close_gracefully()
    return {"checkpoint_sha256": digest(checkpoint), "flash_before": before, "flash_after": digest(flash),
            "screenshots": ["save-result.png", "before-load.png", "load-result.png"]}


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
    parser.add_argument("--native-observer", type=Path, default=Path("build/save_anywhere_native_observer.nrm"))
    parser.add_argument("--alternate", action="store_true", help="Use the optional L + R keyboard chord")
    parser.add_argument("--cycles", type=int, default=30)
    parser.add_argument("--mode", choices=("ordinary", "cross-scene", "owl-save", "defaults", "interrupted", "vanilla",
                                           "enabled", "after-checkpoint", "vanilla-replay", "enabled-replay"),
                        default="ordinary")
    args = parser.parse_args()
    if args.cycles < 1:
        parser.error("--cycles must be positive")
    if args.alternate and (args.virtual_controller or args.mode != "ordinary"):
        parser.error("--alternate uses the ordinary keyboard suite")
    if args.mode == "owl-save" and not args.native_observer.is_file():
        parser.error("Build the read-only native observer with make game-probe")
    if not os.environ.get("SA_GAME_TEST_XVFB"):
        os.execvp("xvfb-run", ["xvfb-run", "-a", "-s", "-screen 0 1280x900x24", "env", "SA_GAME_TEST_XVFB=1",
                             sys.executable, str(Path(__file__).resolve()), *sys.argv[1:]])
    args.evidence.mkdir()
    with tempfile.TemporaryDirectory(prefix="save-anywhere-ordinary-") as directory:
        game = Game(args.game.resolve(), Path(directory), args.evidence)
        game.controller_fixture = args.virtual_controller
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
                   "interrupted": interrupted}.get(args.mode, native_autosave)
            result = run(game, args, flash)
            (args.evidence / "result.json").write_text(json.dumps(result, indent=2))
        finally:
            game.close()


if __name__ == "__main__":
    main()
