"""Run bounded three-engine parity checks across installed Linux add-on vessels."""
import argparse
from dataclasses import dataclass
import errno
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import zipfile

from PIL import Image, ImageDraw

from check_msaa import scene_samples
from sweep_parity import LANES, PAIRS, build_env, compare_images

DEFAULT_GATE = (45.0, 30.0, 0.70)
ADDON_GATES = {
    "project_mercury_x": (15.0, 3.0, None),
}
LOG_ERROR_RE = re.compile(
    r"(?:undefined symbol|cannot open shared object|version `GLIBC|ERROR:|FATAL:|Aborted|Segmentation fault)",
    re.IGNORECASE,
)


@dataclass(frozen=True)
class AddonSpec:
    name: str
    scenario: str
    folder: str
    archive: str | None = None
    payload_subpath: str = ""
    ticks: int = 60
    active_modules: tuple[str, ...] = ()
    script_mfds: tuple[str, ...] = ()


ADDONS = (
    AddonSpec(
        name="project_mercury_x",
        folder="ProjectMercuryX-native-linux-opengl-x86_64",
        scenario="Scenarios/Mercury - Native Linux Saves/01 Freedom 7 - ascent.scn",
    ),
    AddonSpec(
        name="crew_dragon",
        folder="CrewDragon-linux-opengl-x86_64",
        scenario="Scenarios/SpaceX Showcase/Crew Dragon - Inspiration4.scn",
    ),
    AddonSpec(
        name="falcon9",
        folder="Falcon9-linux-opengl-x86_64",
        scenario="Scenarios/SpaceX Showcase/Falcon 9 - OG2 daylight.scn",
    ),
    AddonSpec(
        name="falcon_heavy",
        folder="FalconHeavy-linux-opengl-x86_64",
        scenario="Scenarios/SpaceX Showcase/Falcon Heavy - Roadster.scn",
    ),
    AddonSpec(
        name="starship",
        folder="Starship-linux-opengl-x86_64",
        scenario="Scenarios/SpaceX Showcase/Starship - Boca Chica.scn",
    ),
    AddonSpec(
        name="gemini_viii",
        folder="Gemini-VIII",
        archive="Gemini-VIII-Linux-OpenGL-x86_64.tar.zst",
        scenario="Scenarios/Earth 1962/Gemini IV.scn",
    ),
    AddonSpec(
        name="nassp_apollo7",
        folder="NASSP-9",
        archive="NASSP-9-linux-x86_64-ubuntu26.04.pyz",
        payload_subpath="payload",
        scenario=(
            "Scenarios/Project Apollo - NASSP/Apollo 7 - Native Linux Saves/"
            "Apollo 7 - Current Linux build after orbital insertion.scn"
        ),
        active_modules=("ProjectApolloMFD", "ApolloRTCCMFD"),
        script_mfds=(r"MFD\AGCDECMFD.cfg",),
    ),
)


def _link_or_copy(src: Path, dst: Path) -> None:
    real_src = src.resolve()
    try:
        os.link(real_src, dst)
    except OSError as exc:
        if exc.errno == errno.EXDEV:
            shutil.copy2(real_src, dst)
        else:
            raise


def overlay_tree(base: Path | None, over: Path | None, dest: Path, base_wins: bool = False) -> None:
    """Build a real-file (hardlink-when-possible) overlay of `over` on top of `base` in `dest`."""
    dest.mkdir(parents=True, exist_ok=True)
    base_entries = {p.name.lower(): p for p in sorted(base.iterdir())} if base and base.is_dir() else {}
    over_entries = {p.name.lower(): p for p in sorted(over.iterdir())} if over and over.is_dir() else {}
    for key in sorted(base_entries.keys() | over_entries.keys()):
        b = base_entries.get(key)
        o = over_entries.get(key)
        if b is not None and o is not None:
            if b.is_dir() and o.is_dir():
                name = b.name if base_wins else o.name
                overlay_tree(b, o, dest / name, base_wins=base_wins)
            else:
                chosen = b if base_wins else o
                if chosen.is_dir():
                    overlay_tree(chosen, None, dest / chosen.name, base_wins=base_wins)
                else:
                    _link_or_copy(chosen, dest / chosen.name)
        else:
            chosen = b if b is not None else o
            assert chosen is not None
            if chosen.is_dir():
                overlay_tree(chosen, None, dest / chosen.name, base_wins=base_wins)
            else:
                _link_or_copy(chosen, dest / chosen.name)


def resolve_addon_root(spec: AddonSpec, addons_dir: Path, staged_dir: Path | None, extract_root: Path) -> Path:
    """Locate or unpack the root directory for an add-on specification."""
    candidates = [addons_dir / spec.folder]
    if staged_dir is not None:
        candidates.append(staged_dir / spec.folder)
    for cand in candidates:
        root = cand / spec.payload_subpath if spec.payload_subpath else cand
        if root.is_dir():
            return root
    if not spec.archive:
        raise FileNotFoundError(f"Missing add-on directory: {candidates[0]}")
    archive = addons_dir / spec.archive
    if not archive.is_file():
        raise FileNotFoundError(f"Missing add-on archive: {archive}")
    out = extract_root / spec.folder
    out.mkdir(parents=True, exist_ok=True)
    if archive.suffix == ".pyz":
        with zipfile.ZipFile(archive) as zf:
            zf.extractall(out)
    else:
        subprocess.run(
            ["tar", "--zstd", "-xf", str(archive), "--exclude=*/planet-archives*", "--strip-components=1", "-C", str(out)],
            check=True,
        )
    return out / spec.payload_subpath if spec.payload_subpath else out


def ensure_script_mfds(assets_dir: Path, entries: tuple[str, ...]) -> None:
    """Register ScriptMFD entries in a real writable copy of Config/MFD/ScriptMFD.cfg."""
    if not entries:
        return
    reg = assets_dir / "Config/MFD/ScriptMFD.cfg"
    if not reg.is_file():
        return
    text = reg.read_text(errors="replace")
    if reg.is_symlink() or reg.stat().st_nlink > 1:
        reg.unlink()
    lines = text.splitlines()
    lowered = {line.strip().replace("/", "\\").lower() for line in lines}
    added = False
    for item in entries:
        norm = item.strip().replace("/", "\\").lower()
        if norm not in lowered:
            lines.append(item)
            lowered.add(norm)
            added = True
    if added or not reg.exists():
        reg.write_text("\n".join(lines) + "\n")


def stage_addon_env(
    spec: AddonSpec,
    addon_root: Path,
    root: Path,
    cache: Path,
    stage_dir: Path,
    samples: int,
    rebuilt_modules_dir: Path | None = None,
) -> dict:
    """Stage isolated assets, celestial data, planet archives, modules, and config for one add-on."""
    addon_assets = addon_root / "resources" if (addon_root / "resources").is_dir() else addon_root / "assets"
    addon_data = addon_root / "celestial-data" if (addon_root / "celestial-data").is_dir() else addon_root / "data"
    rebuilt_mods = rebuilt_modules_dir / spec.name / "NativeModules" if rebuilt_modules_dir else None
    if rebuilt_mods is not None and rebuilt_mods.is_dir():
        addon_mods = rebuilt_mods
        module_source = "rebuilt"
    else:
        addon_mods = addon_root / "engine/NativeModules" if (addon_root / "engine/NativeModules").is_dir() else addon_root / "runtime/NativeModules"
        module_source = "prebuilt"
    addon_planets = addon_root / "planet-archives" if (addon_root / "planet-archives").is_dir() else None

    stock_assets = (root / "assets").resolve()
    stock_data = (root / "data").resolve() if (root / "data").is_dir() else (cache / "native-celestial-data").resolve()
    stock_planets = (root / "planets").resolve() if (root / "planets").is_dir() else (cache / "archive-data").resolve()
    stock_mods = (root / "engine/NativeModules").resolve()

    assets_stage = stage_dir / "assets"
    data_stage = stage_dir / "data"
    planets_stage = stage_dir / "planets"
    mods_stage = stage_dir / "NativeModules"

    overlay_tree(stock_assets, addon_assets, assets_stage, base_wins=False)
    ensure_script_mfds(assets_stage, spec.script_mfds)
    overlay_tree(stock_data, addon_data, data_stage, base_wins=False)
    overlay_tree(stock_planets, addon_planets, planets_stage, base_wins=False)

    # Preserve freshly built stock Graphics, Plugin, Celbody, and Vessel modules;
    # only layer add-on-specific Vessel, Plugin, and Celbody modules alongside them.
    mods_stage.mkdir(parents=True, exist_ok=True)
    for subdir in sorted(stock_mods.iterdir()):
        if subdir.name == "Graphics":
            overlay_tree(subdir, None, mods_stage / "Graphics", base_wins=True)
        elif subdir.name in ("Vessel", "Plugin", "Celbody"):
            addon_sub = addon_mods / subdir.name if (addon_mods / subdir.name).is_dir() else None
            overlay_tree(subdir, addon_sub, mods_stage / subdir.name, base_wins=True)
        else:
            overlay_tree(subdir, None, mods_stage / subdir.name, base_wins=True)
    for extra in sorted(addon_mods.iterdir()):
        if extra.name not in {"Graphics", "Vessel", "Plugin", "Celbody"} and not (mods_stage / extra.name).exists():
            overlay_tree(extra, None, mods_stage / extra.name, base_wins=True)

    cfg_lines = [
        "WindowWidth = 1280",
        "WindowHeight = 720",
        "Fullscreen = FALSE",
        "StartPaused = FALSE",
        "EnableLocalLights = TRUE",
        "EnableParticleStreams = TRUE",
        "EnableClouds = TRUE",
        "EnableCloudShadows = TRUE",
        "EnableNightlights = TRUE",
        "EnableWaterReflection = TRUE",
        "EnableSpecularReflection = TRUE",
        f"SceneAntialias = {samples}",
    ]
    if spec.active_modules:
        cfg_lines.append("ACTIVE_MODULES")
        for mod in spec.active_modules:
            cfg_lines.append(f"  {mod}")
        cfg_lines.append("END_MODULES")
    cfg_path = stage_dir / "addon.cfg"
    cfg_path.write_text("\n".join(cfg_lines) + "\n")

    return {
        "assets": assets_stage,
        "data": data_stage,
        "planets": planets_stage,
        "modules": mods_stage,
        "config": cfg_path,
        "scenario": assets_stage / spec.scenario,
        "module_source": module_source,
    }


def _engine_abi_profile(engine: Path) -> tuple[str, str, set[str]]:
    sdk_header = (engine / "native-sdk/OrbiterNativeBuild.h").read_text()
    m = re.search(r'^#define ORBITER_NATIVE_BUILD_BASE "(\w+)"', sdk_header, re.M)
    if not m:
        raise RuntimeError(f"Missing ORBITER_NATIVE_BUILD_BASE in {engine}")
    expected_build = m.group(1)
    boundary_strings = subprocess.check_output(["strings", str(engine / "liborbiter_production_boundary.so")], text=True).splitlines()
    expected_abi = next(s for s in boundary_strings if s.startswith("gcc-") and ":libstdc++-" in s)
    defined = set()
    for lib_rel in ("liborbiter_production_vessels.so", "liborbiter_production_boundary.so", "liborbiter_native_atlantis.so", "lib/liblua.so"):
        lib_path = engine / lib_rel
        if not lib_path.is_file():
            continue
        out = subprocess.check_output(["nm", "-D", "--defined-only", str(lib_path)], text=True)
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 3:
                defined.add(parts[2].split("@")[0])
    return expected_build, expected_abi, defined


def check_abi_compatibility(
    spec: AddonSpec,
    modules_dir: Path,
    root: Path,
    cache: Path,
    allow_addon_vessels: bool = True,
) -> dict:
    """Verify via ldd, build-ID, C++ ABI string, and nm symbol audit against the unified engine."""
    engine = root / "engine"
    dxvk = cache / "nassp9-apollo7/remaining-missions/wine-baseline/dxvk/usr/lib"
    local_sdl = Path("/work/sdl-build")
    sdl = local_sdl if (local_sdl / "libSDL3.so.0").is_file() else cache / "d3d9-dxvk/native-deps/usr/lib/x86_64-linux-gnu"
    libs = (engine, engine / "lib", engine / "NativeModules/Plugin") if (engine / "runtime.json").is_file() else (engine, sdl, dxvk)
    env = dict(os.environ, LD_LIBRARY_PATH=os.pathsep.join(map(str, libs)))

    stock_mods = (engine / "NativeModules").resolve()
    stock_rels = {p.relative_to(stock_mods).as_posix() for p in stock_mods.rglob("*.so")}
    expected_build, expected_abi, defined_syms = _engine_abi_profile(engine)

    linkage_issues = []
    abi_issues = []
    allowed_plugins = {"luamfd"}
    if allow_addon_vessels:
        allowed_plugins.update({"apollortccmfd", "projectapollomfd"})
    for mod in spec.active_modules:
        if mod.lower() not in allowed_plugins:
            abi_issues.append({
                "module": f"ACTIVE_MODULES/{mod}",
                "reason": "Native production host does not support requested ACTIVE_MODULES plugin",
            })

    std_prefixes = ("_ZSt", "_ZNSt", "_ZNKSt", "_ZNS", "_ZTT", "_ZTV", "_ZTI", "_ZTS", "_Znw", "_Zna", "_Zdl", "_Zda", "_ZThn", "__")
    for folder in ("Vessel", "Plugin", "Celbody"):
        base = modules_dir / folder
        if not base.is_dir():
            continue
        for so in sorted(base.rglob("*.so")):
            rel = so.relative_to(modules_dir).as_posix()
            if rel in stock_rels:
                continue
            target = so.resolve()
            out = subprocess.check_output(["ldd", str(target)], text=True, env=env)
            missing_libs = [line.strip() for line in out.splitlines() if "not found" in line]
            if missing_libs:
                linkage_issues.append({"module": rel, "missing": missing_libs})

            strs = subprocess.check_output(["strings", str(target)], text=True).splitlines()
            cpp_abis = [s for s in strs if s.startswith("gcc-") and ":libstdc++-" in s]
            mod_builds = [s.split(":", 1)[0] for s in strs if re.fullmatch(r"[0-9a-f]{64}:[A-Za-z]+", s) or re.fullmatch(r"[0-9a-f]{64}", s)]
            if cpp_abis and expected_abi not in cpp_abis:
                abi_issues.append({
                    "module": rel,
                    "reason": f"C++ toolchain/ABI mismatch ({cpp_abis[0]} != {expected_abi})",
                })
            if mod_builds and expected_build not in mod_builds:
                abi_issues.append({
                    "module": rel,
                    "reason": f"SDK build mismatch ({mod_builds[0]} != {expected_build})",
                })

            undef = subprocess.check_output(["nm", "-D", "-u", str(target)], text=True)
            missing_syms = []
            for line in undef.splitlines():
                parts = line.split()
                sym = parts[-1].split("@")[0] if parts else ""
                if sym.startswith(("_Z", "oapi", "Orbiter")) and not sym.startswith(std_prefixes) and sym not in defined_syms:
                    missing_syms.append(sym)
            if missing_syms:
                abi_issues.append({
                    "module": rel,
                    "reason": "Undefined Orbiter symbols",
                    "symbols": sorted(set(missing_syms)),
                })

    return {
        "linkage_passed": not linkage_issues,
        "linkage_issues": linkage_issues,
        "abi_compatible": not linkage_issues and not abi_issues,
        "expected_sdk_build": expected_build,
        "expected_cpp_abi": expected_abi,
        "abi_issues": abi_issues,
    }


def run_case(args, disp, spec: AddonSpec, staged: dict, lane: str, observer: Path) -> dict:
    run = args.output / spec.name / lane
    run.mkdir(parents=True)
    stride = 1 if lane == "opengl" else 5
    if lane == "opengl":
        (run / "remaining-stock-finalized-frame-v2.txt").write_text(
            f"remaining-stock-matched-clock-v2 {spec.ticks}\n"
        )
    cmd = [
        str(args.root / "engine/orbiter-production"),
        "--assets", str(staged["assets"]),
        "--modules", str(staged["modules"]),
        "--planets", str(staged["planets"]),
        "--data", str(staged["data"]),
        "--graphics", lane,
        "--config", str(staged["config"]),
        "--scenario", str(staged["scenario"]),
        "--fixed-step", "0.05",
        "--ticks", str(spec.ticks),
        "--render-every", str(stride),
        "--isolated-renderer-random",
        "--run",
        "--evidence", str(run),
    ]
    if args.allow_addon_vessels:
        cmd.append("--allow-addon-vessels")
    env = build_env(args, lane, run, disp.environment, observer)
    try:
        proc = subprocess.run(cmd, env=env, cwd=run, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True, timeout=args.timeout)
        returncode = proc.returncode
        log_text = proc.stdout
        timed_out = False
    except subprocess.TimeoutExpired as exc:
        returncode = -1
        log_text = (exc.stdout or "") if isinstance(exc.stdout, str) else ((exc.stdout or b"").decode(errors="replace"))
        timed_out = True
    (run / "flight.log").write_text(log_text)
    log_errors = [line.strip() for line in log_text.splitlines() if LOG_ERROR_RE.search(line)]
    admission_lines = [
        line.strip()
        for line in log_text.splitlines()
        if "Unsupported stock vessel class or capabilities:" in line
    ]
    admission_blocked = bool(admission_lines)
    admission_message = admission_lines[-1] if admission_lines else None

    pic = None
    if lane == "opengl" and (run / "scene.rgba").is_file():
        frame = Image.frombytes("RGBA", (1280, 720), (run / "scene.rgba").read_bytes())
        frame = frame.transpose(Image.Transpose.FLIP_TOP_BOTTOM).convert("RGB")
        pic = run / "opengl-frame.png"
        frame.save(pic)
    else:
        bmp = run / f"{lane}-frame.bmp"
        if bmp.is_file():
            pic = bmp

    extrema = None
    nonblack = False
    if pic is not None:
        with Image.open(pic) as img:
            extrema = img.convert("RGB").getextrema()
        nonblack = any(hi > 5 for _, hi in extrema)

    try:
        effective, requested = scene_samples(run)
    except ValueError:
        effective, requested = None, None

    msaa_ok = (effective == args.samples and requested == args.samples)
    passed = (returncode == 0 and not timed_out and pic is not None and nonblack and msaa_ok and not log_errors)
    return {
        "addon": spec.name,
        "scenario": spec.scenario,
        "lane": lane,
        "ticks": spec.ticks,
        "run_dir": str(run),
        "returncode": returncode,
        "timed_out": timed_out,
        "capture": str(pic) if pic else None,
        "extrema": extrema,
        "nonblack": nonblack,
        "samples_requested": requested,
        "samples_effective": effective,
        "msaa_ok": msaa_ok,
        "admission_blocked": admission_blocked,
        "admission_message": admission_message,
        "log_errors": log_errors,
        "passed": passed,
    }


def write_contact_sheet(
    output: Path,
    specs: list[AddonSpec],
    by_key: dict,
    addon_status: dict,
    abi_reports: dict,
) -> Path:
    w, h, hh, bh = 426, 240, 28, 72
    row_heights = [
        (h + hh) if any((r := by_key.get((s.name, l))) and r.get("capture") for l in LANES) else bh
        for s in specs
    ]
    sheet = Image.new("RGB", (w * len(LANES), sum(row_heights)), (20, 20, 24))
    draw = ImageDraw.Draw(sheet)
    y = 0
    for spec, rh in zip(specs, row_heights):
        status = addon_status[spec.name]
        if rh == bh:
            draw.rectangle((4, y + 4, w * len(LANES) - 5, y + bh - 5), fill=(32, 30, 28), outline=(90, 80, 55))
        for col, lane in enumerate(LANES):
            x = col * w
            rec = by_key.get((spec.name, lane))
            if status == "abi_blocked":
                reasons = ", ".join(sorted({i["reason"] for i in abi_reports[spec.name]["abi_issues"]}))
                draw.text((x + 8, y + 8), f"{spec.name} | {lane} | ABI_BLOCKED", fill=(235, 195, 90))
                if col == 0 and reasons:
                    draw.text((x + 8, y + 32), reasons[:150], fill=(195, 185, 165))
                continue
            label = f"{spec.name} | {lane} | msaa={rec['samples_effective']}/{rec['samples_requested']}"
            if rec["capture"] and rec["passed"]:
                draw.text((x + 8, y + 8), label, fill=(140, 235, 155))
            elif status == "host_admission_blocked" and rec.get("admission_blocked"):
                draw.text((x + 8, y + 8), label + " | HOST_ADMISSION_BLOCKED", fill=(240, 190, 90))
                if col == 0 and rec.get("admission_message"):
                    msg = rec["admission_message"].replace("Orbiter native production: ", "")
                    draw.text((x + 8, y + 32), msg[:150], fill=(205, 195, 175))
            else:
                draw.text((x + 8, y + 8), label + " | FAIL", fill=(255, 90, 90))
            if rec["capture"]:
                with Image.open(rec["capture"]) as img:
                    thumb = img.convert("RGB").resize((w, h), Image.Resampling.BILINEAR)
                    sheet.paste(thumb, (x, y + hh))
        y += rh
    sheet_path = output / "addon-parity-contact-sheet.png"
    sheet.save(sheet_path)
    return sheet_path


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--root", type=Path, required=True)
    parser.add_argument("--addons-dir", type=Path, default=Path.home() / ".local/share/orbiter/addons")
    parser.add_argument("--staged-dir", type=Path, help="Optional directory containing pre-extracted add-on folders")
    parser.add_argument("--rebuilt-modules-dir", type=Path, help="Optional directory with <addon>/NativeModules rebuilt against candidate SDK")
    parser.add_argument("--cache", type=Path, required=True)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--samples", type=int, choices=(1, 2, 4, 8), default=4)
    parser.add_argument("--timeout", type=int, default=120)
    parser.add_argument("--allow-blocked", action="store_true",
                        help="Exit 0 for audit summaries when no unexpected failures occur even if add-ons are admission/ABI blocked")
    parser.add_argument("--allow-addon-vessels", action=argparse.BooleanOptionalAction, default=True,
                        help="Pass --allow-addon-vessels to orbiter-production (default: true; pass --no-allow-addon-vessels to audit default strict admission)")
    parser.add_argument("--addons", nargs="*", help="Optional subset of add-on keys to run")
    args = parser.parse_args()

    args.root = args.root.resolve()
    args.addons_dir = args.addons_dir.resolve()
    if args.staged_dir is not None:
        args.staged_dir = args.staged_dir.resolve()
    if args.rebuilt_modules_dir is not None:
        args.rebuilt_modules_dir = args.rebuilt_modules_dir.resolve()
    args.cache = args.cache.resolve()
    args.output = args.output.resolve()
    shutil.rmtree(args.output, ignore_errors=True)
    args.output.mkdir(parents=True)

    selected = [spec for spec in ADDONS if not args.addons or spec.name in args.addons]
    if not selected:
        parser.error("No add-ons matched --addons")

    observer = Path(os.environ.get("ORBITER_COMMON_OBSERVER", args.root / "inputs/read_finalized_tick.so")).resolve(strict=True)
    extract_root = args.output / "extracted"
    stage_root = args.output / "staged"

    sys.path.insert(0, str(Path(__file__).resolve().parent.parent / "WaylandInput"))
    sys.path.insert(0, str(args.root / "tools"))
    from flight_display import flight_display

    results = []
    linkage_reports = {}
    abi_reports = {}
    addon_status = {}
    with flight_display(args.cache / "phase6-wayland-input-tools-final", args.output / "weston", renderer="gl") as disp:
        for spec in selected:
            addon_root = resolve_addon_root(spec, args.addons_dir, args.staged_dir, extract_root)
            staged = stage_addon_env(
                spec,
                addon_root,
                args.root,
                args.cache,
                stage_root / spec.name,
                args.samples,
                args.rebuilt_modules_dir,
            )
            if not staged["scenario"].is_file():
                raise FileNotFoundError(f"Scenario not found for {spec.name}: {staged['scenario']}")
            compat = check_abi_compatibility(
                spec,
                staged["modules"],
                args.root,
                args.cache,
                allow_addon_vessels=args.allow_addon_vessels,
            )
            linkage_reports[spec.name] = {"passed": compat["linkage_passed"], "issues": compat["linkage_issues"]}
            abi_reports[spec.name] = {
                "module_source": staged["module_source"],
                "abi_compatible": compat["abi_compatible"],
                "expected_sdk_build": compat["expected_sdk_build"],
                "expected_cpp_abi": compat["expected_cpp_abi"],
                "abi_issues": compat["abi_issues"],
            }
            if not compat["abi_compatible"]:
                addon_status[spec.name] = "abi_blocked"
                summary_reasons = sorted({item["reason"] for item in compat["abi_issues"]})
                print(f"{spec.name:18s} SKIPPED (abi_blocked, source={staged['module_source']}): {'; '.join(summary_reasons)}", flush=True)
                shutil.rmtree(stage_root / spec.name, ignore_errors=True)
                continue

            lane_recs = []
            for lane in LANES:
                rec = run_case(args, disp, spec, staged, lane, observer)
                results.append(rec)
                lane_recs.append(rec)
                extra = " HOST_ADMISSION_BLOCKED" if rec["admission_blocked"] else ""
                print(
                    f"{spec.name:18s} {lane:7s} rc={rec['returncode']} nonblack={rec['nonblack']} "
                    f"samples={rec['samples_effective']}/{rec['samples_requested']} "
                    f"log_err={len(rec['log_errors'])} passed={rec['passed']}{extra}",
                    flush=True,
                )
            if all(r["passed"] for r in lane_recs):
                addon_status[spec.name] = "passed"
            elif all(r["admission_blocked"] and r["msaa_ok"] and not r["timed_out"] and not r["log_errors"] for r in lane_recs):
                addon_status[spec.name] = "host_admission_blocked"
            else:
                addon_status[spec.name] = "failed"
            shutil.rmtree(stage_root / spec.name, ignore_errors=True)

    flown_specs = [spec for spec in selected if addon_status[spec.name] == "passed"]
    admission_blocked_specs = [spec for spec in selected if addon_status[spec.name] == "host_admission_blocked"]
    abi_blocked_specs = [spec for spec in selected if addon_status[spec.name] == "abi_blocked"]

    by_key = {(r["addon"], r["lane"]): r for r in results}
    pairwise = {}
    for spec in selected:
        if addon_status[spec.name] in ("abi_blocked", "host_admission_blocked"):
            continue
        rms_limit, luma_limit, corr_min = ADDON_GATES.get(spec.name, DEFAULT_GATE)
        pairs = {}
        for a, b in PAIRS:
            ra, rb = by_key[(spec.name, a)], by_key[(spec.name, b)]
            key = f"{a}_vs_{b}"
            if not ra["capture"] or not rb["capture"]:
                pairs[key] = {"passed": False, "error": "missing capture"}
                continue
            metrics = compare_images(ra["capture"], rb["capture"])
            ok = (
                metrics["mean_luma_diff"] <= luma_limit
                and metrics["rms_rgb"] <= rms_limit
                and (corr_min is None or metrics["luma_corr"] >= corr_min)
            )
            pairs[key] = {**metrics, "rms_limit": rms_limit, "luma_limit": luma_limit, "corr_min": corr_min, "passed": ok}
        pairwise[spec.name] = {"passed": all(v["passed"] for v in pairs.values()), "pairs": pairs}
        if not pairwise[spec.name]["passed"]:
            addon_status[spec.name] = "failed"
        details = " ".join(
            f"{pk}=rms:{pv.get('rms_rgb', -1):.2f},dl:{pv.get('mean_luma_diff', -1):.2f},r:{pv.get('luma_corr', -1):.3f}({pv['passed']})"
            for pk, pv in pairs.items()
        )
        print(f"PAIRWISE {spec.name:18s} passed={pairwise[spec.name]['passed']} [{details}]", flush=True)

    flown_specs = [spec for spec in selected if addon_status[spec.name] == "passed"]
    unexpected_failures = [spec.name for spec in selected if addon_status[spec.name] == "failed"]
    all_addons_flown = (
        len(flown_specs) == len(selected)
        and not unexpected_failures
        and all(v["passed"] for v in linkage_reports.values())
    )
    sheet = write_contact_sheet(args.output, selected, by_key, addon_status, abi_reports)
    summary = {
        "passed": all_addons_flown,
        "all_addons_flown": all_addons_flown,
        "allow_blocked": bool(args.allow_blocked),
        "samples": args.samples,
        "flown_addons": [s.name for s in flown_specs],
        "host_admission_blocked_addons": [s.name for s in admission_blocked_specs],
        "abi_blocked_addons": [s.name for s in abi_blocked_specs],
        "unexpected_failures": unexpected_failures,
        "addon_status": addon_status,
        "contact_sheet": str(sheet),
        "linkage": linkage_reports,
        "abi": abi_reports,
        "cases": results,
        "pairwise_parity": pairwise,
    }
    (args.output / "addon-parity-summary.json").write_text(json.dumps(summary, indent=2) + "\n")
    ok_exit = all_addons_flown or (args.allow_blocked and not unexpected_failures)
    return 0 if ok_exit else 1


if __name__ == "__main__":
    raise SystemExit(main())
