"""Score mission events from a matched Linux run and compare flight-state traces."""
import argparse
import csv
import hashlib
import importlib.util
import itertools
import json
import math
import re
from pathlib import Path
from PIL import Image, ImageStat

from collect_flights import picture


LANES = ("opengl", "vulkan", "d3d9")
FLIGHTS = ("runway", "vc", "iss", "iss-reopen", "atlantis", "moon")

def visible_mfds(run, lane):
    rectangles = [(352, 520, 530, 705), (750, 520, 928, 705)]
    evidence = {}
    for tick, frame in ((20, 2), (50, 5)):
        if lane == "opengl":
            p = run / f"instrument-{tick}.rgba"
            pic = Image.frombytes("RGBA", (1280,720), p.read_bytes(), "raw", "RGBA", 0, -1).convert("RGB")
        else:
            p = run / "captures" / f"frame-{frame:06}.bmp"
            with Image.open(p) as bmp:
                pic = bmp.convert("RGB")
        faces = [pic.crop(box).tobytes() for box in rectangles]
        evidence[tick] = {"file": str(p.relative_to(run)), "green_pixels": [
            sum(g > r + 25 and g > b + 15 for r, g, b in zip(face[::3], face[1::3], face[2::3])) for face in faces],
            "sha256": [hashlib.sha256(face).hexdigest() for face in faces]}
    active = all(n > 100 for snap in evidence.values() for n in snap["green_pixels"])
    changed = all(a != b for a, b in zip(evidence[20]["sha256"], evidence[50]["sha256"]))
    return {"passed": active and changed, "rectangles_top_down": rectangles, "samples": evidence}


def lunar_view(run, lane):
    # At this fixed stock camera position the bottom 220 rows look onto the pad
    # and foreground. This scene-specific check excludes the sky and glider.
    pixels = picture(run, lane, "moon").crop((0, 500, 1280, 720)).tobytes()
    bright = sum(max(r,g,b) > 24 for r,g,b in zip(pixels[::3],pixels[1::3],pixels[2::3]))
    fraction = bright / (1280 * 220)
    view = {"foreground_fraction_above_24": fraction, "passed": fraction > 0.5}
    if lane != "opengl":
        row = min(read_rows(run/"frames.csv"), key=lambda r: abs(float(r["sim_seconds"]) - 308720.8527))
        view["terrain_draws"] = int(row["terrain_draws"])
        view["passed"] = view["passed"] and view["terrain_draws"] > 0
    return view


def shuttle_view(run, lane):
    # Fixed rectangles lie inside the same hull panel and extended arm segment
    # in all three 1280x720 backbuffers at the ten-second stock grapple view.
    frame = picture(run, lane, "atlantis")
    hull, arm = (761, 363, 789, 391), (457, 196, 461, 203)
    rgb = ImageStat.Stat(frame.crop(hull)).median
    return {"rect_top_down": hull, "median_rgb": rgb, "near_black": max(rgb) < 8,
            "arm_rect_top_down": arm, "arm_median_rgb": ImageStat.Stat(frame.crop(arm)).median}


def read_rows(file):
    with file.open() as stream:
        return list(csv.DictReader(stream))


def scored_runway(folder):
    rows = read_rows(folder / "vulkan-circuit.csv")
    log = (folder / "flight.log").read_text()
    event = re.search(r"circuit touchdown: ([-.\d]+) m lateral, ([.\d]+) m along, ([.\d]+) m/s at ([.\d]+) s", log)
    stop = re.search(r"circuit completed: ([-.\d]+) m lateral, ([.\d]+) m along runway at ([.\d]+) s", log)
    phases = list(dict.fromkeys(row["phase"] for row in rows))
    return dict(passed=bool(event and stop and phases == ["roll", "departure", "crosswind", "downwind", "base", "final", "rollout"]),
                phases=phases, touchdown_seconds=float(event[4]) if event else None,
                stopped_seconds=float(stop[3]) if stop else None, final_lateral_m=float(stop[1]) if stop else None)


def scored_arm(folder):
    rows = {row["phase"]: row for row in read_rows(folder / "vulkan-grapple.csv")}
    attached = ("grappled", "carried")
    gaps = {name: float(row["gap_m"]) for name, row in rows.items()}
    states = all(row["arm_holds_carina"] == row["carina_on_arm"] == str(int(name in attached))
                 for name, row in rows.items())
    passed = (set(rows) == {"incoming", "approach", "grappled", "carried", "released", "clear"}
              and states and gaps["approach"] < .1 and gaps["grappled"] < .02 and gaps["carried"] < .1
              and gaps["released"] < .25 and gaps["clear"] > 2 and "LuaCall (" not in (folder / "flight.log").read_text())
    return dict(passed=passed, phases=list(rows), gap_m=gaps)


def scored_moon(folder):
    rows = read_rows(folder / "transit.csv")
    bodies = list(dict.fromkeys(row["body"] for row in rows))
    contact = next((row for row in rows if row["body"] == "Moon" and row["contact"] == "1"), None)
    # Final coordinates from the stock recording, in radians.
    lng, lat = -.583594646884, .717651470719
    recorded = min(rows, key=lambda r: abs(float(r["t"]) - 308720.3643936))
    dlat, dlng = float(recorded["lat"]) - lat, float(recorded["lng"]) - lng
    h = math.sin(dlat/2)**2 + math.cos(lat)*math.cos(float(recorded["lat"]))*math.sin(dlng/2)**2
    error = 2 * 1738000 * math.asin(math.sqrt(h))
    return dict(passed=bool(bodies == ["Earth", "Moon"] and contact and error < 1 and rows[-1]["contact"] == "1"),
                bodies=bodies, first_moon_contact_seconds=float(contact["t"]) if contact else None,
                recorded_landing_sample_seconds=float(recorded["t"]), recorded_location_error_m=error)


def compare_traces(left, right):
    def sha(p):
        with p.open("rb") as f:
            return hashlib.file_digest(f, "sha256").hexdigest()
    identity = sha(left) == sha(right)
    result = dict(byte_identical=identity)
    if identity:
        return result
    result.update(same_tick_and_vessel=True, max_position_difference_m=0, max_speed_vector_difference_mps=0)
    with left.open() as a, right.open() as b:
        for x, y in itertools.zip_longest(csv.DictReader(a), csv.DictReader(b)):
            if not x or not y or (x["tick"], x["object"]) != (y["tick"], y["object"]):
                result["same_tick_and_vessel"] = False
                break
            for key, prefix in (("max_position_difference_m", "r"), ("max_speed_vector_difference_mps", "v")):
                delta = math.dist([float(x[prefix+k]) for k in "xyz"], [float(y[prefix+k]) for k in "xyz"])
                result[key] = max(result[key], delta)
    return result


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--require-parity", action="store_true", help="Fail on a flight, cadence or lighting regression")
    parser.add_argument("--require-samples", type=int, choices=(1, 2, 4, 8),
                        help="Check the requested and negotiated count in every graphics process")
    args = parser.parse_args()
    root = args.root
    spec = importlib.util.spec_from_file_location("cockpit_docking", root / "inputs/check_cockpit_docking.py")
    checks = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(checks)
    report = {"lanes": {}, "flight_state_vs_vulkan": {}, "flight_matrix": {}}
    host_hashes, sdk_hashes, configs = set(), set(), set()
    config = (root / "inputs/flight.cfg").read_bytes()
    if not re.search(rb"^\s*EnableParticleStreams\s*=\s*TRUE\s*$", config, re.M | re.I):
        raise ValueError("The common flight suite requires particle streams enabled")
    if not re.search(rb"^\s*EnableLocalLights\s*=\s*TRUE\s*$", config, re.M | re.I):
        raise ValueError("The common flight suite requires vessel local lighting enabled")
    report["local_lights_enabled"] = True
    config_hash = hashlib.sha256(config).hexdigest()
    report["particles_enabled"] = True
    sdk_relative = Path("native-sdk/OrbiterNativeBuild.h")
    expected_sdk = hashlib.sha256((root / "engine" / sdk_relative).read_bytes()).hexdigest()
    scenario_hashes = {case: set() for case in FLIGHTS}
    for lane in LANES:
        run = root / "final" / lane
        receipts = {}
        module_hashes = set()
        for case in FLIGHTS:
            rec = json.loads((run / case / "result.json").read_text())
            if rec["status"] != "exited" or rec["exit_code"] != 0:
                raise ValueError(f"{lane}/{case} did not finish normally")
            cmd, hashes = rec["command"], rec["sha256"]
            assert "--isolated-renderer-random" in cmd
            assert json.loads((run/case/"numerics.json").read_text())["renderer_random"] == "isolated-msvc-lcg32"
            host_hashes.add(hashes[cmd[0]])
            sdk_hashes.add(hashes[str(Path(cmd[0]).parent / sdk_relative)])
            module_hashes.update(v for p,v in hashes.items() if "/NativeModules/Graphics/" in p)
            configs.add(hashes[cmd[cmd.index("--config")+1]])
            scenario_hashes[case].add(hashes[cmd[cmd.index("--scenario")+1]])
            receipts[case] = rec
        vc = checks.cockpit(run/"vc")
        vc["state_passed"] = vc["mode_change_passed"] and vc["full_stock_scene"]
        vc["visible_mfds"] = visible_mfds(run/"vc", lane)
        vc["passed"] = vc["state_passed"] and vc["visible_mfds"]["passed"]
        if len(module_hashes) != 1:
            raise ValueError(f"The graphics module changed between {lane} flights")
        docking = checks.docking(run/"iss", run/"iss-reopen", run/"iss/docked.scn", run/"iss-reopen/undocked.scn")
        moon = scored_moon(run/"moon")
        moon["playback_passed"] = moon["passed"]
        moon["visible_landing_site"] = lunar_view(run/"moon", lane)
        moon["passed"] = moon["playback_passed"] and moon["visible_landing_site"]["passed"]
        arm = scored_arm(run/"atlantis")
        arm["hull_sample"] = shuttle_view(run/"atlantis", lane)
        report["lanes"][lane] = dict(runway=scored_runway(run/"runway"), vc=vc, iss=docking,
            atlantis=arm, moon=moon,
            atlantis_sparse=scored_arm(root/"final-sparse"/lane/"atlantis"), launches=receipts)
        results = report["lanes"][lane]
        report["flight_matrix"][lane] = {
            "runway_passed": results["runway"]["passed"], "virtual_cockpit_passed": vc["passed"],
            "iss_dock_reopen_undock_passed": docking["passed"], "atlantis_maneuver_passed": arm["passed"],
            "atlantis_hull_near_black": arm["hull_sample"]["near_black"],
            "atlantis_every_fourth_tick_passed": results["atlantis_sparse"]["passed"],
            "brighton_beach_playback_and_view_passed": moon["passed"]}
        if lane != "vulkan":
            report["flight_state_vs_vulkan"][lane] = {
                case:compare_traces(run/case/"flight-state.csv", root/"final/vulkan"/case/"flight-state.csv") for case in FLIGHTS}
    if len(host_hashes) != 1 or sdk_hashes != {expected_sdk} or configs != {config_hash} or any(len(s)!=1 for k,s in scenario_hashes.items() if k!="iss-reopen"):
        raise ValueError("Host, SDK or initial scenario inputs differ")
    reference = report["lanes"]["vulkan"]["atlantis"]["hull_sample"]
    for lane in LANES:
        results = report["lanes"][lane]
        matrix = report["flight_matrix"][lane]
        sample = results["atlantis"]["hull_sample"]
        # Allow different tone curves but reject a silhouette or a washed-out
        # shuttle. Keep the fixed reference from becoming a wholly dark frame.
        matrix["atlantis_hull_and_arm_visible"] = all(
            32 <= m and ref * 0.5 <= m <= ref * 1.5
            for field in ("median_rgb", "arm_median_rgb")
            for m, ref in zip(sample[field], reference[field]))
        normal = results["atlantis"]["gap_m"].get("clear")
        sparse = results["atlantis_sparse"]["gap_m"].get("clear")
        matrix["atlantis_clearance_repeatable"] = (
            normal is not None and sparse is not None and abs(normal - sparse) < 0.005)
    trace_ok = all(
        trace.get("byte_identical") or (trace.get("same_tick_and_vessel") and trace.get("max_position_difference_m", 1.0) < 1e-3)
        for traces in report["flight_state_vs_vulkan"].values()
        for trace in traces.values()
    )
    report["flight_state_determinism_passed"] = trace_ok
    report["passed"] = trace_ok and all(
        all(value if key != "atlantis_hull_near_black" else not value
            for key, value in matrix.items()) for matrix in report["flight_matrix"].values())
    report.update(host_sha256=host_hashes.pop(), sdk_header_sha256=sdk_hashes.pop(),
                  scenario_sha256={k:sorted(v) for k,v in scenario_hashes.items()})
    if args.require_samples is not None:
        from check_msaa import scene_samples
        sample_counts = {}
        for lane in LANES:
            for run, cases in (("final", FLIGHTS), ("final-sparse", ("atlantis",))):
                for case in cases:
                    path = Path(run)/lane/case
                    effective, requested = scene_samples(root/path)
                    sample_counts[str(path)] = {"requested": requested, "effective": effective}
                    if effective != args.require_samples or requested != args.require_samples:
                        raise ValueError(f"{path} requested {requested} samples and used {effective}")
        report["scene_samples"] = sample_counts
    args.output.write_text(json.dumps(report, indent=2) + "\n")
    if args.require_parity and not report["passed"]:
        raise SystemExit(1)


if __name__ == "__main__":
    main()
