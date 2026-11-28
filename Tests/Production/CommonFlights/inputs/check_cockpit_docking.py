"""Check the common virtual cockpit mode changes and independent ISS save/reload."""
import argparse
import csv
import hashlib
import json
import math
from pathlib import Path


def rows(path):
    with path.open() as stream:
        return list(csv.DictReader(stream))


def cockpit(run):
    result = {}
    states = rows(run / 'cockpit-state.csv')
    sequence = []
    for row in states:
        state = tuple(int(row[k]) for k in ('cockpit','hud','left_mfd','right_mfd'))
        if not sequence or sequence[-1][1] != state:
            sequence.append((int(row['tick']), state))
    result['mode_transitions'] = sequence
    expected = [(3, 2, 4, 3), (3, 1, 2, 1)]
    result['mode_change_passed'] = [entry[1] for entry in sequence] == expected
    result['stock_vessels_observed'] = sorted({r['object'] for r in rows(run/'flight-state.csv')})
    result['full_stock_scene'] = len(result['stock_vessels_observed']) == 8
    textures = []
    for mfd in range(2):
        frames = []
        for frame in (20, 50):
            prefix = run / f'mfd-{mfd}-{frame}'
            if not prefix.with_suffix('.rgba').is_file():
                break
            rec = json.loads(prefix.with_suffix('.json').read_text())
            rec['sha256'] = hashlib.sha256(prefix.with_suffix('.rgba').read_bytes()).hexdigest()
            frames.append(rec)
        if len(frames) == 2:
            textures.append(frames)
    if len(textures) == 2:
        result['opengl_mfd_textures'] = textures
        result['both_opengl_mfd_textures_change'] = all(
            frames[0]['sha256'] != frames[1]['sha256']
            and all(f['colored_pixels'] >= 10 for f in frames)
            for frames in textures)
    return result


def pairs(file):
    by_tick = {}
    for row in rows(file):
        tick = int(row['tick'])
        by_tick.setdefault(tick, {})[row['object']] = row
    return {t: p for t, p in by_tick.items() if set(p) == {'ISS', 'DG-01'}}


def linked(pair):
    return pair['ISS']['dock'] == 'DG-01' and pair['DG-01']['dock'] == 'ISS'


def free(pair):
    return all(not row['dock'] for row in pair.values())


def port_separation(pair):
    def port(vessel, local):
        row = pair[vessel]
        return [float(row['r'+axis]) + sum(float(row[f'm{i+1}{j+1}'])*offset
                                          for j, offset in enumerate(local))
                for i, axis in enumerate('xyz')]
    return math.dist(port('ISS', (0.08,-5.8,15.7)), port('DG-01',(0,-0.49,10.076)))


def dock_lines(file):
    mates = {}
    active = None
    for raw in file.read_text().splitlines():
        line = raw.strip()
        if line.startswith('ISS:') or line.startswith('DG-01:'):
            active = line.split(':', 1)[0]
        elif line == 'END':
            active = None
        elif active and line.startswith('DOCKINFO '):
            mates[active] = line.split()[1:]
    return mates


def docking(approach, reopened, docked_file, undocked_file):
    inbound = pairs(approach/'flight-state.csv')
    outbound = pairs(reopened/'flight-state.csv')
    first = min(inbound)
    last = max(outbound)
    hit = next((t for t,pair in inbound.items() if linked(pair)), None)
    released = next((t for t,pair in outbound.items() if free(pair)), None)
    mates = dock_lines(docked_file)
    final_mates = dock_lines(undocked_file)
    initial_sep = port_separation(outbound[min(outbound)])
    final_sep = port_separation(outbound[last])
    checks = {
        'approach_started_free': free(inbound[first]),
        'at_least_one_reciprocal_capture': hit is not None,
        'approach_ended_linked': linked(inbound[max(inbound)]),
        'docked_save_reciprocal_ports': mates == {'DG-01':['0:0,ISS'], 'ISS':['0:0,DG-01']},
        'reopened_initially_linked': linked(outbound[min(outbound)]),
        'undocked_after_reopen': released is not None and released > min(outbound) and free(outbound[last]),
        'port_separation_increased': final_sep - initial_sep > 0.25,
        'undocked_save_has_no_mates': not final_mates,
    }
    return {
        'passed': all(checks.values()), 'checks': checks,
        'first_docked_tick': hit,
        'first_docked_seconds': None if hit is None else float(inbound[hit]['DG-01']['seconds']),
        'release_tick_after_reload':released, 'approach_initial_range_m':port_separation(inbound[first]),
        'reload_initial_range_m':initial_sep,'post_undock_range_m':final_sep,
        'docked_save_graph':mates,'undocked_save_graph':final_mates,
    }


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    subs=parser.add_subparsers(dest='mode',required=True)
    test=subs.add_parser('vc')
    test.add_argument('run',type=Path)
    test=subs.add_parser('iss')
    for name in ('approach','reopened','docked_file','undocked_file'):
        test.add_argument(name,type=Path)
    opts=parser.parse_args()
    result=cockpit(opts.run) if opts.mode=='vc' else docking(opts.approach,opts.reopened,opts.docked_file,opts.undocked_file)
    print(json.dumps(result, indent=2))
