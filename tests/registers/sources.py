#!/usr/bin/env python3
"""The sources of the side-by-side test (run.sh), from a folder of recompiled code and its rewritten copy.

    sources.py <ppc folder> <rewritten folder> <facts> <replaced> <output folder>
               [--names <region's names.h> --addresses <region's addresses.inc>]
               [--only <n>[,<n> ...]] [--damage <functions>:<seed>]

<facts> is what local_registers.py --facts wrote with the rewritten folder,
<replaced> the list it took. Written are, for each ppc_recomp.<n>.cpp, o_<n>.cpp
(every function as XenonRecomp wrote it) and n_<n>.cpp (as rewritten), both with
their calls, loads and stores going to the test (guest.h); help.cpp, the
save/restore helpers; table.cpp, what the script says each function reads,
writes and hands back.

--damage breaks the rewritten code of that many functions, chosen at random, in
one place each (a value not handed over, not taken back, a result left out ...)
and lists them in damaged.txt: the test has to find them.
"""
import argparse
import concurrent.futures
import glob
import importlib.util
import os
import pathlib
import pickle
import random
import re
import zlib

SCRIPT = pathlib.Path(__file__).resolve().parents[2] / 'scripts' / 'local_registers.py'
spec = importlib.util.spec_from_file_location('local_registers', SCRIPT)
lr = importlib.util.module_from_spec(spec)
spec.loader.exec_module(lr)

RE_CALL = re.compile(r'^(\s*)(?:__imp__)?([A-Za-z_]\w*)\(ctx, base\);$')
RE_LABEL = re.compile(r'^(\s*loc_([0-9A-F]{8}):)\s*$')
RE_DIVISION = re.compile(r'^(\s*(?:ctx\.)?r\d+\.[su](?:32|64) = )((?:ctx\.)?r\d+\.[su](?:32|64)) / ((?:ctx\.)?r\d+\.[su](?:32|64));$')
RE_MODE = re.compile(r'^(\s*)(ctx\.fpscr\.(?:enable|disable|storeFromGuest)\w*\(.*\);)\s*$')
RE_HOOK = re.compile(r'^(\s*)(if \()?([A-Z][A-Za-z]\w*)\(')
RE_COMPARISON = re.compile(r'// cmpl?[wd]i (?:cr\d,)?r\d+,(-?\d+)')


def number(name):
    """An import's or a hook's number in the traces."""
    return zlib.crc32(name.encode()) & 0xFFFFFF


def functions(path):
    return [(e[2], e[3]) for e in lr.read_source(path) if e[0] == 'function']


def held(line):
    """In the code as XenonRecomp wrote it no calculation may move across a switch of the floating point mode either."""
    m = RE_MODE.match(line)
    return f'{m[1]}ppc_hold(ctx); {m[2]} ppc_hold(ctx);' if m else line


def used_next(body, i, name):
    """Whether what this line puts into the variable is read before the next label or branch."""
    variable = re.compile(rf'(?<![.\w]){name}\b')
    for line in body[i + 1:]:
        s = line.strip()
        if s.startswith('//'):
            continue
        if s.startswith(('loc_', 'goto', 'return')) or 'goto ' in s:
            return False
        if variable.search(s):
            return not re.match(rf'{name}(?:\.\w+)? = (?!.*(?<![.\w]){name}\b)', s)
    return False


def damage(body, seed):
    """-> the body with one place broken, what was done, the line; or nothing if there is no such place."""
    places = []
    for i, line in enumerate(body):
        s = line.strip()
        if re.match(r'^ctx\.(\w+) = \1;$', s):
            places.append((i, 'a store before a call or at the end left out'))
        elif re.match(r'^(\w+) = ctx\.\1;$', s) and used_next(body, i, s.split()[0]):
            places.append((i, 'a value not taken back after a call'))
        elif re.match(r'^PPCRegister (\w+) = ctx\.\1;$', s):
            places.append((i, 'an argument not taken over'))
        elif s.startswith('const PPCRegister kept_'):
            places.append((i, "a caller's register not kept"))
        elif re.match(r'^(ctx\.\w+ = \w+; )+return;$', s) or re.match(r'^(ctx\.(\w+) = \2;\s*)+$', s):
            places.append((i, 'results left out'))
    if not places:
        return None
    i, what = random.Random(seed).choice(places)
    line = body[i]
    m = re.match(r'^(\s*)PPCRegister (\w+) = ctx\.\w+;$', line)
    if m:
        new = f'{m[1]}PPCRegister {m[2]}{{}};'
    elif line.strip().startswith('const PPCRegister kept_'):
        new = re.sub(r'ctx\.(\w+) = \1;$', '', line)
    else:
        new = '\treturn;' if 'return;' in line else ''
    return body[:i] + [new] + body[i + 1:], what, line.strip()


def write_functions(job):
    """One o_<n>.cpp or n_<n>.cpp. -> the names in it, the damaged ones, {name: (numbers compared with, places)}"""
    n, path, kind, index, damaged, output = job
    out = ['#include "guest.h"']
    out += [f'void help{h}(PPCContext& __restrict ctx, uint8_t* base);' for h in index if lr.RE_HELPER.match(h)]
    hooks, code, done, facts = set(), [], [], {}
    for name, body in functions(path):
        if name in damaged:
            broken = damage(body, damaged[name])
            if broken:
                body = broken[0]
                done.append((name, broken[1], broken[2]))
        lines, compared, places = [], set(), 0
        for line in body:
            m = RE_COMPARISON.search(line)
            if m:
                compared.add(int(m[1]))
            places += 'ctx.lr = 0x' in line or bool(RE_LABEL.match(line))
            line = line.replace('__builtin_unreachable()', 'h_trap(TRAP)')      # a jump table beyond its end
            m = RE_DIVISION.match(line)
            if m:                                                               # C++ has no answer to a division by zero
                line = f'{m[1]}h_div({m[2]}, {m[3]});'
            m = RE_CALL.match(line)
            if m:
                called = m[2]
                if lr.RE_HELPER.match(called):
                    lines.append(f'{m[1]}help{called}(ctx, base);')
                else:
                    lines.append(f'{m[1]}h_call(ctx, base, {index.get(called, -2 - number(called))});')
                continue
            m = RE_LABEL.match(line)
            if m:
                lines.append(f'{m[1]} h_step(0x{m[2]}u);')
                continue
            m = RE_HOOK.match(line)
            if m and not m[3].startswith('PPC'):
                hooks.add(m[3])
            lines.append(held(line) if kind == 'o' else line)
        last = next((l.strip() for l in reversed(lines) if l.strip() and not l.strip().startswith('//')), '')
        if last != '}' and not last.endswith('return;'):
            lines.append('\th_trap(TRAP);  // (it ends in a call that never comes back)')
        restrict = '__restrict ' if kind == 'n' else ''                         # (as the build has it; the reference without)
        code += [f'void F_{name}(PPCContext& {restrict}ctx, uint8_t* base)', '{', *lines, '}']
        facts[name] = (sorted(compared), places)
    out += [f'#define {h}(...) h_hooks({number(h)}u __VA_OPT__(,) __VA_ARGS__)' for h in sorted(hooks)]
    table = f'Fn* const {kind}_{n}[]'
    out += ['namespace', '{', *code, '}', f'extern {table};', f"{table} = {{ {', '.join('F_' + x for x in facts)} }};"]
    (output / f'{kind}_{n}.cpp').write_text('\n'.join(out) + '\n')
    return n, list(facts), done, facts if kind == 'o' else {}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ('ppc', 'rewritten', 'facts', 'replaced', 'output'):
        p.add_argument(name)
    p.add_argument('--names')
    p.add_argument('--addresses')
    p.add_argument('--only', default='')
    p.add_argument('--damage', default='')
    a = p.parse_args()
    output = pathlib.Path(a.output)
    output.mkdir(parents=True)
    with open(a.facts, 'rb') as f:
        own, needs, surely, may, expected, saved, changed, about = pickle.load(f)
    replaced = lr.read_list(a.replaced, a.names, a.addresses)[0]
    files = sorted(glob.glob(os.path.join(a.ppc, 'ppc_recomp.*.cpp')), key=lambda f: int(f.split('.')[-2]))
    only = {int(x) for x in a.only.split(',') if x}

    with concurrent.futures.ProcessPoolExecutor() as pool:
        inside = {f: [name for name, _ in l] for f, l in zip(files, pool.map(functions, files))}
        # (A file of Carbon's holds five functions once more. The linker takes one of each.)
        index, again = {}, 0
        for f in list(files):
            if all(x in index for x in inside[f]):
                files.remove(f)
                again += len(inside[f])
            else:
                index.update({x: i for i, x in enumerate(inside[f], len(index))})
        if len(index) != sum(len(inside[f]) for f in files):
            raise SystemExit('a function is defined twice')
        damaged = {}
        if a.damage:
            count, seed = map(int, a.damage.split(':'))
            r = random.Random(seed)
            whole = [x for x in index if not lr.RE_HELPER.match(x) and not about[x][2]]
            damaged = {x: r.randrange(1 << 30) for x in r.sample(whole, count)}
        jobs, first = [], {}
        for f in files:
            n = int(f.split('.')[-2])
            if only and n not in only:
                continue
            first[n] = (index[inside[f][0]], len(inside[f]))
            jobs.append((n, f, 'o', index, {}, output))
            jobs.append((n, os.path.join(a.rewritten, os.path.basename(f)), 'n', index, damaged, output))
        facts, done, order = {}, [], {}
        for n, names, broken, more in pool.map(write_functions, jobs):
            if order.setdefault(n, names) != names:
                raise SystemExit(f'ppc_recomp.{n}.cpp: other functions in the rewritten copy')
            done += broken
            facts.update(more)
    if damaged:
        (output / 'damaged.txt').write_text(''.join('\t'.join(d) + '\n' for d in done))

    out = ['#include "guest.h"']                                                # the helpers as they are
    for f in files:
        for name, body in functions(f):
            if lr.RE_HELPER.match(name):
                out += [f'void help{name}(PPCContext& __restrict ctx, uint8_t* base)', '{',
                        *(held(RE_LABEL.sub(r'\1;', line)) for line in body), '}']
    (output / 'help.cpp').write_text('\n'.join(out) + '\n')

    def words(m):
        return '{ ' + ', '.join(f'0x{m >> 64 * i & 0xFFFFFFFFFFFFFFFF:X}ull' for i in range(4)) + ' }'
    out = ['#include "table.h"']
    out += [f'extern Fn* const o_{n}[], * const n_{n}[];' for n in first]
    out.append('const File files[] = { ' + ', '.join(f'{{ o_{n}, n_{n}, {count}, {at} }}' for n, (at, count) in first.items()) + ' };')
    out.append(f'const int fileCount = {len(first)}, functionCount = {len(index)};')
    numbers, where = [], {}
    for name in index:                                                          # what it compares with, and next to it
        near = sorted({v for c in facts.get(name, ([], 0))[0] for v in (c - 1, c, c + 1)} | {0, 1, 2})
        where[name] = (len(numbers), len(near))
        numbers += [(v + 2**31) % 2**32 - 2**31 for v in near]
    out.append('const int compared[] = { ' + ', '.join('INT_MIN' if v == -2**31 else str(v) for v in numbers) + ' };')
    out.append('const Facts facts[] = {')
    for name in index:
        hook = name in replaced
        flags = (1 if hook else 0) | (2 if about[name][2] or lr.RE_HELPER.match(name) else 0)
        masks = (own[name] | saved[name], needs[name] | (lr.HOOK_ARGUMENTS if hook else 0), surely[name], may[name], expected[name], saved[name], changed[name])
        at, count = where[name]
        out.append(f'''    {{ "{name}", {', '.join(map(words, masks))}, {flags}, {at}, {count}, {facts.get(name, (0, 0))[1]} }},''')
    out.append('};')
    (output / 'table.cpp').write_text('\n'.join(out) + '\n')
    print(f'{len(index)} functions in {len(first)} files' + (f', {again} more are there twice' if again else '') +
          (f', {len(done)} damaged' if damaged else ''))


if __name__ == '__main__':
    main()
