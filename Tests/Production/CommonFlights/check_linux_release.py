"""Run the Linux release flight matrix and the six full stock launcher tours."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import json
import os
from pathlib import Path
import platform
import shutil
import subprocess
import sys

from launcher_tours import PROFILES, TOURS, run_tour
from run_flights import digest

HERE = Path(__file__).resolve().parent


def stock_matrix(args):
    # The established scorer reads final/, final-sparse/, engine/ and inputs/ together.
    root = args.output / "stock"
    root.mkdir()
    for name in ("assets", "engine", "inputs"):
        (root / name).symlink_to(args.root / name, target_is_directory=True)
    observer = Path(os.environ.get("ORBITER_COMMON_OBSERVER", root / "inputs/read_finalized_tick.so")).resolve(strict=True)
    env = dict(os.environ, ORBITER_COMMON_OBSERVER=str(observer))
    with (root / "matrix.log").open("w") as log:
        for lane in PROFILES:
            cmd = [sys.executable, HERE / "run_flights.py", "--root", root, "--cache", args.cache]
            for extra in (["--output", root / "final", lane],
                          ["--output", root / "final-sparse", "--arm-stride", "4", lane, "atlantis"]):
                subprocess.run(cmd + extra, env=env, stdout=log, stderr=subprocess.STDOUT, check=True)
        subprocess.run([sys.executable, HERE / "score_flights.py", "--root", root, "--output", root / "results.json",
                        "--require-parity", "--require-samples", "4"], stdout=log, stderr=subprocess.STDOUT, check=True)
    scores = json.loads((root / "results.json").read_text())
    return {"passed": scores["passed"], "flight_matrix": scores["flight_matrix"]}


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True, help="Candidate engine/, assets/ and prepared inputs/")
    parser.add_argument("--cache", type=Path, required=True, help="Linux data cache and private Weston input fixture")
    parser.add_argument("--profiles", type=Path, help="Installed launcher profiles (default: ROOT/profiles)")
    parser.add_argument("--launcher", default="orbiter-qt-launcher", help="Qt project launcher executable")
    parser.add_argument("--output", type=Path, required=True, help="New directory for all evidence")
    parser.add_argument("--jobs", type=int, choices=range(1, 8), default=3, help="Concurrent checks (default: 3)")
    parser.add_argument("--capture-screenshots", action="store_true", help="Capture screenshots during launcher tours")
    args = parser.parse_args()
    args.root = args.root.resolve()
    args.cache = args.cache.resolve()
    args.profiles = (args.profiles or args.root / "profiles").resolve()
    launcher = shutil.which(args.launcher)
    if not launcher or not shutil.which("strace"):
        parser.error("The Linux release check requires the Qt project launcher and strace")
    args.launcher = Path(launcher).resolve()
    args.output = args.output.resolve()
    args.output.mkdir(parents=True, exist_ok=False)

    checks = {}
    with ThreadPoolExecutor(max_workers=args.jobs) as workers:
        work = {}
        for tour in TOURS:
            for lane in PROFILES:
                case = f"{lane}/{tour.name}"
                future = workers.submit(run_tour, args, lane, tour, args.output / "tours" / case)
                work[future] = case
        work[workers.submit(stock_matrix, args)] = "stock"
        for future in as_completed(work):
            case = work[future]
            try:
                result = future.result()
            except Exception as exc:
                result = {"passed": False, "error": f"{type(exc).__name__}: {exc}"}
            checks[case] = result
            if case != "stock":
                (args.output / "tours" / case / "result.json").write_text(json.dumps(result, indent=2) + "\n")
            print(f"{case}: " + ("PASS" if result["passed"] else f"FAIL {result.get('error', '')}"), flush=True)

    passed = all(result["passed"] for result in checks.values())
    report = {"passed": passed, "system": platform.freedesktop_os_release().get("PRETTY_NAME"),
              "launcher": str(args.launcher), "launcher_sha256": digest(args.launcher), "checks": checks}
    (args.output / "release-results.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
