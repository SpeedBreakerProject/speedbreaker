#!/usr/bin/env python3
"""Functions of the game that XenonRecomp cut off too early:

    python3 tests/cut_functions_check.py <repo> <ppc folder> mw|carbon

A recompiled function whose last instruction isn't a way out has lost what
follows it in the game: XenonRecomp takes a return that depends on the counter
(bdzlr) for the function's end, and drops the pieces it still has to look at
when a jump leads out of the section. Such a function returns where the game
goes on. Another sign is "// ERROR <address>", a jump to a place that no
function has.

Each one in ppc/ must be replaced by the runtime (an SB_HOOK or a PPC_FUNC of
its name) or stand on a list below with the reason why it doesn't matter, so
that a new ppc/ can't bring one unnoticed. Functions that end with a call count
as whole: all of those call something that never comes back (exit, abort, a
thread's endless loop; looked at one by one).
"""
import glob
import os
import re
import sys

# The rest of a cut function that the runtime replaces: nobody else gets there.
PIECES = {
    'mw': {'sub_826BE4B0': 'sub_826BE420'},
    'carbon': {'sub_8279C5B0': 'sub_8279C520'},
}
# Not functions: a function with an exception handler has two words before it,
# the handler's address and its table's. XenonRecomp took them for the start of
# one, which then runs into the real one, 8 bytes on and whole. The rest are
# places inside such a function that only its table names. No call, no jump and
# no other pointer in the game leads to any of them (searched in the images).
BOGUS = {
    'mw': '''82630178 826302D4 82631D80 82632C18 826338D8 82633B98 8263421C 82634254 826C6FD0 826D2538 826D90E8 826D91E0
        826D93F8 826D9950 826D9C00 826DA290 826DA620 826DA668 826DA710 826DABF8 826F9050 826F91D8 828505D8''',
    'carbon': '''827A56C8 827B9F58 827BA058 827BA340 827BA3E8 827BA910 827BAC00 827BB2E0 827BB680 827BB6CC 827BB778 827BB830
        827BBD98 827DA6B8 827DA840 82944D00 82944E5C 82946908 829477A0 82948460 82948720 82948DA8 82948DE0''',
}
WAY_OUT = {'b', 'blr', 'blr+', 'bctr', 'bctr+', 'rfid'}
CALL = {'bl', 'bctrl', 'blrl', 'twi', 'tdi', 'trap', 'sc'}


def functions(folder):
    """(name, its last instruction, the places without a function it jumps to) of every function."""
    for path in sorted(glob.glob(os.path.join(folder, 'ppc_recomp.*.cpp'))):
        with open(path, encoding='utf-8', errors='replace') as f:
            text = f.read().replace('\r\n', '\n')
        for m in re.finditer(r'(?:PPC_FUNC_IMPL|PPC_WEAK_FUNC|__attribute__\(\(alias[^\n]*PPC_FUNC)\((\w+)\)[^\n]*\{\n(.*?)\n\}\n', text, re.S):
            body = m[2]
            at = body.rfind('\n\t// ')
            last = body[at + 5:body.find('\n', at + 5)] if at >= 0 else body[4:body.find('\n', 4)] if body.startswith('\t// ') else ''
            if last or '// ERROR' in body:
                yield m[1].replace('__imp__', ''), last.strip(), re.findall(r'// ERROR (\w+)', body)


def replaced(folder):
    """The game's functions that the runtime replaces."""
    found = set()
    for root, _, files in os.walk(folder):
        for name in files:
            if name.endswith(('.cpp', '.h')):
                with open(os.path.join(root, name), encoding='utf-8', errors='replace') as f:
                    found.update(re.findall(r'^\s*(?:SB_HOOK|PPC_FUNC)\((sub_[0-9A-F]{8})\)\s*(?:\{|$)', f.read(), re.M))
    return found


def main():
    repo, ppc, game = sys.argv[1:4]
    pieces, bogus = PIECES[game], {'sub_' + a for a in BOGUS[game].split()}
    hooks = replaced(os.path.join(repo, 'runtime'))
    count, cut, faults = 0, {}, []
    for name, last, errors in functions(ppc):
        count += 1
        op = last.split()[0] if last else ''
        if errors:
            cut[name] = 'jumps to %s, where no function is' % ', '.join(sorted(set(errors)))
        elif op not in WAY_OUT and op not in CALL:
            cut[name] = 'ends with "%s"' % last
    if count < 50000:
        faults.append('only %d functions in %s' % (count, ppc))
    for name, why in sorted(cut.items()):
        if name not in hooks and name not in bogus and not (name in pieces and pieces[name] in hooks):
            faults.append('%s %s: cut off too early? The runtime must do its work (as game/memory_fill.cpp does), or it goes on '
                          'the list in %s with the reason why it doesn\'t matter' % (name, why, os.path.basename(__file__)))
    for name in sorted(bogus | set(pieces)):
        if name not in cut:
            faults.append('%s is whole, but stands on the list in %s' % (name, os.path.basename(__file__)))
    for f in faults:
        print('  FAIL', f)
    print('cut_functions_check: %d functions, %d cut off too early or with a jump to nowhere: %d replaced by the runtime, %d no functions at all: %s' % (
        count, len(cut), sum(n in hooks or n in pieces for n in cut), sum(n in bogus for n in cut), 'FAILED' if faults else 'ok'))
    return 1 if faults else 0


if __name__ == '__main__':
    sys.exit(main())
