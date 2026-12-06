#!/usr/bin/env python3
"""Non-root live thermal, RAPL wattage, profile, and GT frequency monitor for XePlus."""
import argparse
import json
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

PROFILE_NAMES = {
    -1: "custom",
    0: "balanced",
    1: "performance",
    2: "quiet",
    3: "gpu",
}


def read_sysctl_int(name):
    try:
        out = subprocess.check_output(["sysctl", "-n", name], stderr=subprocess.DEVNULL)
        return int(out.strip())
    except Exception:
        return None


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


def sample_dict(interval_s):
    s1 = read_snapshot()
    time.sleep(interval_s)
    s2 = read_snapshot()
    dt = max((s2["ts_ns"] - s1["ts_ns"]) / 1e9, 1e-6)

    rec = {
        "tj_max_c": s2["tj_max_c"],
        "gt_req_mhz": s2["gt_freq_mhz"],
    }
    if s2["flags"] & FLAG_PKG_TEMP:
        rec["pkg_temp_c"] = s2["pkg_temp_c"]
    if s2["flags"] & FLAG_CORE_TEMP:
        rec["core_temp_c"] = s2["core_temp_c"]
    if (s2["flags"] & FLAG_RAPL) and s2["energy_unit_shift"] > 0:
        unit_j = 1.0 / float(1 << s2["energy_unit_shift"])
        rec["pkg_w"] = round(delta_u32(s2["pkg_energy"], s1["pkg_energy"]) * unit_j / dt, 2)
        rec["cpu_w"] = round(delta_u32(s2["ia_energy"], s1["ia_energy"]) * unit_j / dt, 2)
        rec["gpu_w"] = round(delta_u32(s2["gt_energy"], s1["gt_energy"]) * unit_j / dt, 2)
    if s2["flags"] & FLAG_GT_ACTUAL and s2.get("gt_actual_mhz"):
        rec["gt_act_mhz"] = s2["gt_actual_mhz"]
    if s2["flags"] & FLAG_HYBRID:
        rec["hybrid_cpu"] = True
    gpu_cap = read_sysctl_int("debug.xepm.gpu_max_mhz")
    if gpu_cap is not None and gpu_cap > 0:
        rec["gpu_max_mhz"] = gpu_cap
    prof = read_sysctl_int("debug.xepm.profile")
    if prof is not None:
        rec["profile"] = PROFILE_NAMES.get(prof, str(prof))
    return rec


def format_sample(rec):
    parts = []
    if "pkg_temp_c" in rec:
        parts.append(f"Pkg {rec['pkg_temp_c']}°C")
    if "core_temp_c" in rec:
        parts.append(f"Core {rec['core_temp_c']}°C (TjMax {rec['tj_max_c']}°C)")
    if "pkg_w" in rec:
        parts.append(f"Power: Pkg {rec['pkg_w']:.2f}W | CPU {rec['cpu_w']:.2f}W | GPU {rec['gpu_w']:.2f}W")
    gt = f"GT req {rec['gt_req_mhz']} MHz"
    if "gt_act_mhz" in rec:
        gt += f" · act {rec['gt_act_mhz']} MHz"
    if "gpu_max_mhz" in rec:
        gt += f" (cap {rec['gpu_max_mhz']} MHz)"
    parts.append(gt)
    if "profile" in rec:
        parts.append(f"Profile: {rec['profile']}")
    if rec.get("hybrid_cpu"):
        parts.append("CPU: Hybrid")
    return "  |  ".join(parts)


def main():
    ap = argparse.ArgumentParser(description="XePlus non-root thermal, RAPL, and GT monitor")
    ap.add_argument("-i", "--interval", type=float, default=1.0, help="Sampling interval in seconds")
    ap.add_argument("-w", "--watch", action="store_true", help="Continuously print samples")
    ap.add_argument("--json", action="store_true", help="Emit JSON objects instead of text")
    args = ap.parse_args()

    try:
        while True:
            rec = sample_dict(args.interval)
            print(json.dumps(rec) if args.json else format_sample(rec), flush=True)
            if not args.watch:
                break
    except KeyboardInterrupt:
        pass
    except subprocess.CalledProcessError:
        print("debug.xepm.sensors not available (boot with XePlus).", file=sys.stderr)
        sys.exit(1)


if __name__ == "__main__":
    main()
