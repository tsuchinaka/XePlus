#!/usr/bin/env python3
"""Non-root live thermal, RAPL wattage, and GT frequency monitor for XePlus (-wex-pmg4)."""
import argparse
import struct
import subprocess
import sys
import time

FMT = "<IIiiiIIIIIIIQ"
SIZE = struct.calcsize(FMT)

FLAG_PKG_TEMP = 1 << 0
FLAG_CORE_TEMP = 1 << 1
FLAG_RAPL = 1 << 2
FLAG_HYBRID = 1 << 3
FLAG_GT_ACTUAL = 1 << 4


def read_snapshot():
    raw = subprocess.check_output(["sysctl", "-b", "debug.xepm.sensors"])
    if len(raw) != SIZE:
        raise RuntimeError(f"Unexpected debug.xepm.sensors size {len(raw)} (expected {SIZE})")
    vals = struct.unpack(FMT, raw)
    return {
        "version": vals[0],
        "flags": vals[1],
        "tj_max_c": vals[2],
        "pkg_temp_c": vals[3],
        "core_temp_c": vals[4],
        "energy_unit_shift": vals[5],
        "pkg_energy": vals[6],
        "ia_energy": vals[7],
        "gt_energy": vals[8],
        "gt_freq_mhz": vals[9],
        "gt_actual_mhz": vals[11],
        "core_type": vals[10],
        "ts_ns": vals[12],
    }


def delta_u32(after, before):
    return (after - before) & 0xFFFFFFFF


def sample_once(interval_s):
    s1 = read_snapshot()
    time.sleep(interval_s)
    s2 = read_snapshot()
    dt = max((s2["ts_ns"] - s1["ts_ns"]) / 1e9, 1e-6)

    parts = []
    if s2["flags"] & FLAG_PKG_TEMP:
        parts.append(f"Pkg {s2['pkg_temp_c']}°C")
    if s2["flags"] & FLAG_CORE_TEMP:
        parts.append(f"Core {s2['core_temp_c']}°C (TjMax {s2['tj_max_c']}°C)")

    if (s2["flags"] & FLAG_RAPL) and s2["energy_unit_shift"] > 0:
        unit_j = 1.0 / float(1 << s2["energy_unit_shift"])
        pkg_w = delta_u32(s2["pkg_energy"], s1["pkg_energy"]) * unit_j / dt
        ia_w = delta_u32(s2["ia_energy"], s1["ia_energy"]) * unit_j / dt
        gt_w = delta_u32(s2["gt_energy"], s1["gt_energy"]) * unit_j / dt
        parts.append(f"Power: Pkg {pkg_w:.2f}W | CPU {ia_w:.2f}W | GPU {gt_w:.2f}W")

    gt = f"GT req {s2['gt_freq_mhz']} MHz"
    if s2["flags"] & FLAG_GT_ACTUAL and s2.get("gt_actual_mhz"):
        gt += f" · act {s2['gt_actual_mhz']} MHz"
    parts.append(gt)
    if s2["flags"] & FLAG_HYBRID:
        parts.append("CPU: Hybrid")
    return "  |  ".join(parts)


def main():
    ap = argparse.ArgumentParser(description="XePlus non-root thermal & RAPL monitor")
    ap.add_argument("-i", "--interval", type=float, default=1.0, help="Sampling interval in seconds")
    ap.add_argument("-w", "--watch", action="store_true", help="Continuously print samples")
    args = ap.parse_args()

    try:
        while True:
            print(sample_once(args.interval), flush=True)
            if not args.watch:
                break
    except KeyboardInterrupt:
        pass
    except subprocess.CalledProcessError:
        print("debug.xepm.sensors not available (boot with XePlus -wex-pmg4).", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
