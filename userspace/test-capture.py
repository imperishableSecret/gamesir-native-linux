# SPDX-License-Identifier: GPL-2.0-only
"""Generate a C fixture from upstream's two saved input streams. No hardware."""
import json
import sys
from pathlib import Path


def initializer(row):
    data = bytes.fromhex(row["data_hex"])
    assert 0 < len(data) <= 64
    return "{" + ",".join(map(str, data)) + "}"


source = json.loads(Path(sys.argv[1]).read_text())
assert source["origin"] == "real_saved_target_packets_two_independent_recordings"
init = source["native_init"]
assert len(init["packets"]) == 6
print("static const struct { int len; gs_u8 data[64]; } captured_writes[] = {")
for row in init["packets"]:
    assert row["status"] == 0 and row["endpoint"] == 2
    assert row["length"] == len(bytes.fromhex(row["data_hex"]))
    print("{", row["length"], ",", initializer(row), "},")
print("};")
print("static const gs_u8 captured_motion[] =", initializer(init["imu_after_settle"]), ";")
print("static const gs_u8 captured_input[] =", initializer(init["first_gamepad"]), ";")
