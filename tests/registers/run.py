#!/usr/bin/env python3
"""Does every recompiled function do the same in the form scripts/local_registers.py gives it?

    run.py <new work folder> [--seeds 300] [--ppc ppc-pal-es] [--jobs <n>]

Rewrites the recompiled code, builds the test (registers_test.cpp, which says
how it works) with every function in both forms and runs it. Needs the
recompiled code (ppc/), clang and about 0.7 GB; three minutes on an M1 Pro.
Exits with 0 if no function differs. In the work folder afterwards: result.txt,
and registers_test for a closer look at one function (./registers_test =sub_X 1 300).

    --damage 1000:1   breaks the rewritten code of 1000 functions, chosen with
                      the seed 1, in one place each: how many are found?
    --options "-O3 -fwrapv"   other compiler options. At -O3 a fused
                      multiplication may turn -(a*b - c) into c - a*b, which
                      differ in the sign of a zero: a few functions differ, and
                      theirs is the PowerPC's (-0) in the rewritten form.
"""
import argparse
import collections
import concurrent.futures
import json
import os
import pathlib
import platform
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[1]
SCRIPT = ROOT / 'scripts' / 'local_registers.py'


def step(text):
    print(time.strftime('%H:%M:%S'), text, flush=True)


def call(*command):
    r = subprocess.run([str(c) for c in command], capture_output=True, text=True, errors='replace')
    if r.returncode:
        sys.exit(f"{' '.join(map(str, command))[:300]}\n{(r.stderr or r.stdout)[-2000:]}")
    return r.stdout


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('work', type=pathlib.Path)
    p.add_argument('--seeds', type=int, default=300, help='runs of each function')
    p.add_argument('--first', type=int, default=1, help='the first seed')
    p.add_argument('--ppc', default='ppc', help='the folder of recompiled code: ppc, ppc-pal-es ...')
    p.add_argument('--only', default='', help='only these ppc_recomp.<n>.cpp: 83,12')
    p.add_argument('--damage', default='', help='<functions>:<seed>')
    p.add_argument('--rewrite', default='', help='more options for the rewriting: --rewrite=--poison')
    p.add_argument('--jobs', type=int, default=os.cpu_count() or 4)
    p.add_argument('--compiler', default='clang++')
    p.add_argument('--options', default='-O1 -fwrapv -ffp-contract=off')
    a = p.parse_args()
    ppc = (ROOT / a.ppc).resolve()
    a.work.mkdir(parents=True)
    work = a.work.resolve()

    step('rewriting')
    region = []
    if a.ppc.startswith('ppc-pal-'):                                            # another region: its names and addresses
        name = a.ppc[4:].replace('-', '_')
        region = ['--names', ROOT / f'runtime/region/{name}_names.h', '--addresses', ROOT / f'runtime/region/{name}_addresses.inc']
    call(sys.executable, '-I', SCRIPT, 'replaced', work / 'replaced.txt', ROOT / 'runtime')
    print('  ', call(sys.executable, '-I', SCRIPT, 'rewrite', ppc, work / 'rewritten', '--replaced', work / 'replaced.txt', *region,
                     '--facts', work / 'facts', '--jobs', a.jobs, *a.rewrite.split()).strip())
    print('  ', call(sys.executable, HERE / 'sources.py', ppc, work / 'rewritten', work / 'facts', work / 'replaced.txt', work / 'src', *region,
                     '--only', a.only, '--damage', a.damage).strip())

    step('compiling')
    options = ['-std=c++20', *a.options.split(), '-w', '-fno-strict-aliasing', '-I', HERE, '-I', ppc, '-I', ROOT / 'runtime',
               '-I', ROOT / 'tools/XenonRecomp/thirdparty/simde']
    if platform.machine() in ('x86_64', 'AMD64'):
        options.append('-march=x86-64-v3')
    objects = []

    def compile_one(source):
        object_file = work / 'src' / (source.stem + '.o')
        call(a.compiler, *options, '-c', source, '-o', object_file)
        return object_file
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        objects = list(pool.map(compile_one, [*sorted((work / 'src').glob('*.cpp')), HERE / 'registers_test.cpp']))
    call(a.compiler, *objects, '-o', work / 'registers_test')

    step('running')
    parts = a.jobs * 4

    def run_part(part):
        places = work / f'places.{part}'
        r = subprocess.run([str(work / 'registers_test'), str(part), str(parts), str(a.seeds), str(a.first), str(places)],
                           capture_output=True, text=True, errors='replace')
        lines = r.stdout.strip().split('\n')
        if not lines[-1].startswith('SUM '):
            return [f'DIFFERS part {part} did not finish: exit {r.returncode} {r.stderr[-300:]}'], {}, set()
        return lines[:-1], json.loads(lines[-1][4:]), set(places.read_text().split())
    lines, sums, places = [], collections.Counter(), set()
    with concurrent.futures.ThreadPoolExecutor(a.jobs) as pool:
        for some, sum_, seen in pool.map(run_part, range(parts)):
            lines += some
            sums.update(sum_)
            places |= seen
    lines.sort()
    (work / 'result.txt').write_text(''.join(l + '\n' for l in lines))
    differ = [l for l in lines if l.startswith('DIFFERS')]
    step('done')
    print('  ', ', '.join(f'{k} {v}' for k, v in sums.items()), f'(passed {len(places)} of the places)')
    if a.damage:
        damaged = {l.split('\t')[0] for l in (work / 'src' / 'damaged.txt').read_text().splitlines()}
        found = {l.split()[1] for l in differ}
        differ = [l for l in differ if l.split()[1] not in damaged]
        print(f'   {len(damaged & found)} of {len(damaged)} damaged functions found')
    for l in differ[:40]:
        print(l[:300])
    print('FAILED' if differ else 'PASS: no function differs' if not a.damage else 'PASS: no other function differs')
    return 1 if differ else 0


if __name__ == '__main__':
    sys.exit(main())
