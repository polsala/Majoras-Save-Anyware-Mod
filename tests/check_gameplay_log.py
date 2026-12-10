# SPDX-FileCopyrightText: 2026 PSala
# SPDX-License-Identifier: GPL-3.0-only

"""Check capture, verified restore, rollback and first-update diagnostics."""
import argparse
import pathlib
import re

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("logs", nargs="+", type=pathlib.Path)
parser.add_argument("--require-restores", type=int, default=1)
parser.add_argument("--require-rollbacks", type=int, default=0)
parser.add_argument("--require-movement", type=int, default=0)
args = parser.parse_args()
captures = set()
restored_captures = {}
restores = rollbacks = movement = 0

for path in args.logs:
    prior = None
    verified = {}
    for line in path.read_text(errors="replace").splitlines():
        capture = re.search(
            r"capture scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) size=(\d+) digest=([0-9a-f]{8})", line
        )
        if capture:
            scene, room, day, tick, _, digest = capture.groups()
            captures.add((scene, room, day, tick, digest))
        restore = re.search(
            r"restore scene=(\d+) room=(\d+) day=(\d+) clock=(\d+) form=(\d+) exact_position=(\d+)", line
        )
        if restore:
            prior = restore.groups()
        ready = re.search(
            r"first-frame expected=([0-9a-f]{8}) actual=([0-9a-f]{8}) day=(\d+) clock=(\d+)"
            r"(?: op=(\d+) rollback=([01]))?", line
        )
        if ready:
            assert prior is not None, f"{path}: verification lacks restore metadata"
            expected, actual, day, tick, operation, rollback = ready.groups()
            assert operation is not None, f"{path}: missing operation identity"
            assert operation not in verified, f"{path}: operation verified twice"
            verified[operation] = (prior, expected, actual, day, tick, rollback)
            prior = None
        rejected = re.search(r"op=(\d+) snapshot=[0-9a-f]+ rejected=.* rollback=([01])", line)
        if rejected and rejected[1] in verified:
            assert verified.pop(rejected[1])[-1] == rejected[2], f"{path}: rejection belongs to a different attempt"
        simulated = re.search(
            r"first simulated update op=(\d+) frame=(\d+) tick_before=(\d+) tick_after=(\d+) movement=([01])", line
        )
        if simulated:
            operation, frame, before, _, moving = simulated.groups()
            assert operation in verified, f"{path}: simulation lacks verified boundary"
            metadata, expected, actual, day, tick, rollback = verified.pop(operation)
            scene, room, restore_day, restore_tick, _, exact = metadata
            assert expected == actual, f"{path}: restored gameplay fields differ"
            assert (day, tick) == (restore_day, restore_tick), f"{path}: clock changed during restore"
            assert before == tick, f"{path}: simulation started at the wrong tick"
            assert exact == "1", f"{path}: restored position differs"
            assert int(frame) == 1, f"{path}: simulation advanced before verification"
            if rollback == "1":
                rollbacks += 1
            else:
                restored_captures[(scene, room, day, tick, actual)] = path
                restores += 1
            movement += moving == "1"
    assert not verified, f"{path}: missing first simulated update"

for state, path in restored_captures.items():
    assert state in captures, f"{path}: no corresponding capture for {state}"

assert restores >= args.require_restores, f"Only {restores} matching restores"
assert rollbacks >= args.require_rollbacks, f"Only {rollbacks} matching rollbacks"
assert movement >= args.require_movement, f"Only {movement} first simulated updates with movement"
print(f"Verified {restores} restores, {rollbacks} rollbacks and {movement} resumed movement updates.")
