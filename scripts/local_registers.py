#!/usr/bin/env python3
# SpeedBreaker. GPL-3.0-or-later (see COPYING).
"""Keep the guest's registers in C++ variables inside each recompiled function.

    local_registers.py replaced <list to write> <runtime folder> [<another folder> ...]
    local_registers.py rewrite <ppc folder> <output folder> --replaced <list>
                       [--names <region's names.h> --addresses <region's addresses.inc>]
                       [--jobs N] [--report <file>] [--facts <file>] [--poison]

XenonRecomp turns every PowerPC instruction into statements on the guest's
registers in PPCContext, which is memory: each result is stored, each operand
loaded again, and after each call the compiler has to assume that every
register changed. This rewrites its output so that a function works on
variables of its own, which the compiler keeps in the processor's registers.
recomp/CMakeLists.txt runs it as part of the build (SB_LOCAL_REGISTERS); ppc/
itself stays as it is.

The guest sees no difference:
  - Before a call, the registers the called function may read are stored in the
    context; after it, those it may have changed and that are still needed are
    loaded again; at a return, the results are stored.
  - What a function reads, what it surely writes and what its callers read
    after it comes from the whole program: every function, every direct call.
    So code that breaks the usual calling rules (a film decoder's hand-written
    parts, exception handlers, functions the linker tuned to each other) keeps
    working, and a register nobody can account for stays in the context.
  - A call through a pointer, into the kernel or to a function the runtime
    replaces gets all argument registers and returns r3, f1 and v1.
  - r14-r31 and f14-f31 become variables only where a function saves them on
    its stack first and restores them on every way out. The saving and
    restoring itself is left out then: the caller's own value never leaves the
    caller's variable, or the context.
  - r1, r2, r13, the link register, the MSR and the FPSCR, v14-v31 and
    v64-v127 always stay in the context, and functions with setjmp and the
    save/restore helpers stay as they are.
  - A direct call goes straight to the recompiled body (__imp__sub_X) unless
    the runtime replaces the function. Every other sub_X becomes a strong
    symbol, so a replacement missing from the list is a duplicate symbol when
    the program is linked, not a hook that silently never runs.

The floating point mode needs care (runtime/cpu/local_registers.h): the
compiler doesn't know that a calculation depends on it, so values in variables
are tied to every switch of the mode, and to calls, by empty instructions.

`replaced` writes that list from the runtime's sources: the functions defined
with SB_HOOK, PPC_FUNC or a macro made of them, and the registers of a caller
that the runtime's code reads (SB_CALLER_REGISTER). It only touches the file if
something changed. `rewrite` writes the ppc_recomp.*.cpp of the output folder
and only touches the files whose text changed. With --names and --addresses the
folder is another region's, namespaced by region_ppc.py, and the list's USA
names and addresses are translated.

Its proof is the side-by-side test (tests/registers/): every function of the
game run as XenonRecomp wrote it and as rewritten here, from the same random
registers and memory, with every store, call and result compared.
"""
import argparse
import collections
import concurrent.futures
import glob
import os
import pathlib
import pickle
import re
import sys

# --- Registers as bits of a number -------------------------------------------

NAMES = [f'r{i}' for i in range(32)] + [f'f{i}' for i in range(32)] + [f'v{i}' for i in range(128)] + \
    [f'cr{i}' for i in range(8)] + ['ctr', 'xer', 'reserved']
BIT = {n: 1 << i for i, n in enumerate(NAMES)}


def mask(names_):
    m = 0
    for n in names_:
        m |= BIT[n]
    return m


def names(m):
    out = []
    while m:
        low = m & -m
        out.append(NAMES[low.bit_length() - 1])
        m ^= low
    return out


ALL = mask(NAMES)
FIXED = mask(['r1', 'r2', 'r13'])                                   # always in the context
SAVED_R = mask(f'r{i}' for i in range(14, 32))                      # what a function has to give back unchanged
SAVED_F = mask(f'f{i}' for i in range(14, 32))
SAVED_V = mask(f'v{i}' for i in [*range(14, 32), *range(64, 128)])
SAVED_CR = mask(['cr2', 'cr3', 'cr4'])
SAVED = SAVED_R | SAVED_F
VOLATILE = ALL & ~(SAVED | SAVED_V | SAVED_CR | FIXED)              # what a call may change
ARGUMENTS = mask([f'r{i}' for i in range(3, 11)] + [f'f{i}' for i in range(1, 14)] + [f'v{i}' for i in range(1, 14)])
HOOK_ARGUMENTS = mask([f'r{i}' for i in range(3, 11)] + [f'f{i}' for i in range(1, 14)])
RESULTS = mask(['r3', 'f1', 'v1'])
FLOATS = mask(n for n in NAMES if n[0] in 'fv')
CONDITIONS = mask(f'cr{i}' for i in range(8))

# --- Reading the recompiled code ----------------------------------------------


class Unknown(Exception):
    """Code this script can't rewrite."""


REGISTER = r'(?:r\d+|f\d+|v\d+|cr\d|ctr|xer|reserved)'
RE_REGISTER = re.compile(r'\bctx\.(%s)\b' % REGISTER)
RE_READ = re.compile(r'\bctx\.(%s)\b(\.ca\b)?' % REGISTER)
RE_FUNCTION = re.compile(r'^PPC_FUNC(?:_IMPL)?\(__imp__(\w+)\) \{$')
RE_CALL = re.compile(r'^([A-Za-z_]\w*)\(ctx, base\);$')
RE_POINTER_CALL = re.compile(r'^PPC_CALL_INDIRECT_FUNC\((.*)\);$')
RE_GOTO = re.compile(r'^goto loc_([0-9A-F]{8});$')
RE_BRANCH = re.compile(r'^if \((!?ctx\.\w+\.\w+(?: != 0| == 0)?(?: && .*)?)\) goto loc_([0-9A-F]{8});$')
RE_RETURN_IF = re.compile(r'^if \((.*)\) return;$')
RE_OPEN = re.compile(r'^if \((.*)\) \{$')
RE_ASSIGN = re.compile(r'^ctx\.(%s)(?:\.(\w+))?(\[\d+\])?\s*=(?!=)\s*(.*)$' % REGISTER)
RE_COMPARE = re.compile(r'^ctx\.(cr\d)\.(?:compare|setFromMask)\b')
RE_STORE_VECTOR = re.compile(r'^simde_mm_store_(?:si128|ps)\((?:\(simde__m128i\*\))?ctx\.(v\d+)\.\w+, (.*)$')
RE_HOOK = re.compile(r'^(if \()?([A-Z]\w*)\(((?:ctx\.\w+(?:, )?)*)\)(\) \{|;)$')
RE_HOME = re.compile(r'^PPC_STORE_U64\(ctx\.r1\.u32 \+ (\d+), ctx\.r(\d+)\.u64\);$')
RE_MODE = re.compile(r'^(\s*)ctx\.fpscr\.(?:(enable|disable)FlushMode(Unconditional)?\(\)|storeFromGuest\((.*)\));$')
RE_COPY = re.compile(r'^ctx\.(r\d+)\.[su]64 = ctx\.(r\d+)\.[su]64(?: \+ (-?\d+))?;$')
RE_CALCULATION = re.compile(r'\bdouble\(|\bfloat\(|_ps\(|_pd\(|_ss\(|_sd\(|cvt')
# Statements that write no register (what they read is found by RE_READ).
KNOWN = ('temp.', 'ea = ', 'vTemp', 'PPC_STORE_U', 'PPC_MM_STORE_U', 'ctx.lr = ', 'ctx.fpscr.', 'ctx.msr = ', 'memset(',
         '__atomic_thread_fence', 'longjmp(', 'for (size_t', 'if (temp.', '*(', 'simde_mm_store_si128((simde__m128i*)(base',
         'simde__m128 ', 'simde_mm_store_ps(vTemp', 'simde_mm_store_si128((simde__m128i*)vTemp', 'simde_mm_storeu',
         '__builtin_debugtrap', 'simde_mm_store_ps((float', 'env = ctx', 'ctx.fpscr')
DECLARATIONS = ('PPC_FUNC_PROLOGUE', 'PPCRegister ', 'PPCVRegister ', 'PPCContext ', 'PPCXERRegister', 'PPCCRRegister', 'uint32_t ea')
LANES = {'s8': 16, 'u8': 16, 's16': 8, 'u16': 8, 's32': 4, 'u32': 4, 'f32': 4, 's64': 2, 'u64': 2, 'f64': 2}
PARTS = ('lt', 'gt', 'eq', 'so')                                    # of a condition register


def registers_read(s):
    m = 0
    for t in RE_READ.finditer(s):
        if t[1] == 'xer' and not t[2]:
            continue                                                # the summary overflow bit: nothing in the games sets it
        m |= BIT[t[1]]
    return m


# The kinds of nodes a function is made of.
PLAIN = 'S'        # the statements of one instruction; extra: argument registers it only saves for a variable argument list
CALL = 'C'         # of a function of the game; extra: its name
OUTSIDE = 'I'      # a call through a pointer, or into the runtime's kernel
HOOK = 'K'         # a mid-asm hook of the runtime
LABEL = 'L'        # extra: its address
JUMP = 'G'         # extra: the label
BRANCH = 'J'       # a conditional jump; extra: the label
RETURN = 'R'
RETURN_IF = 'Q'    # a conditional return
SWITCH = 'W'       # extra: the labels, and 'return'
OPEN = 'T'         # `if (...) {`; extra: the index of its CLOSE
CLOSE = 'E'        # `}` with extra ('}', the index of what it closes), or `else {` with extra ('else', None)


class Node:
    __slots__ = ('kind', 'reads', 'writes', 'extra', 'lines')

    def __init__(self, kind, reads=0, writes=0, extra=None, lines=()):
        self.kind, self.reads, self.writes, self.extra, self.lines = kind, reads, writes, extra, list(lines)


class Function:
    __slots__ = ('name', 'nodes', 'head', 'setjmp', 'unknown')


def statement(s, lanes, conditions, f):
    """What one statement does -> (registers read, registers written whole)."""
    written, rest = 0, s
    m = RE_ASSIGN.match(s)
    if m:
        r, field, element, rest = m[1], m[2], m[3], m[4]
        if r[0] == 'v':
            if element is None:
                f.unknown.append(s)
            n = LANES.get(field, 99)
            lanes[(r, n)].add(element)
            if len(lanes[(r, n)]) == n:
                written = BIT[r]
                del lanes[(r, n)]
        elif r[:2] == 'cr':
            conditions[r].add(field)
            if len(conditions[r]) == 4:
                written = BIT[r]
                del conditions[r]
        else:
            if r == 'xer' and field != 'ca':
                f.unknown.append(s)
            written = BIT[r]
    elif re.match(r'^ctx\.r\d+\.u64 \|= ', s):
        written = BIT[RE_READ.search(s)[1]]
    elif s.startswith('--ctx.ctr'):
        written = BIT['ctr']
    elif RE_COMPARE.match(s):
        written = BIT[RE_COMPARE.match(s)[1]]
        rest = s[s.index('('):]
    elif RE_STORE_VECTOR.match(s):
        m = RE_STORE_VECTOR.match(s)
        written, rest = BIT[m[1]], m[2]
    elif s.startswith('ppc_vupkd3d128('):
        r = RE_READ.findall(s)
        written, rest = BIT[r[0][0]], f'ctx.{r[1][0]}'
    elif s.startswith('ppc_vpkd3d128('):
        written = BIT[RE_READ.findall(s)[0][0]]
    elif s in ('{', '}'):
        rest = ''
    elif not s.startswith(KNOWN):
        f.unknown.append(s)
    return registers_read(rest), written


def parse(name, body):
    f = Function()
    f.name, f.nodes, f.head, f.setjmp, f.unknown = name, [], [], False, []
    nodes = f.nodes
    i, n = 0, len(body)
    while i < n and body[i].strip().startswith(DECLARATIONS):
        f.head.append(body[i])
        i += 1
    unit = []                                                       # the lines of the instruction being read

    def flush():
        if not unit:
            return
        reads = writes = 0
        lanes, conditions = collections.defaultdict(set), collections.defaultdict(set)
        for line in unit:
            s = line.strip()
            if not s or s.startswith('//'):
                continue
            if 'setjmp(' in s and not s.startswith('longjmp') or s.startswith(('env = ctx', 'if (temp.s64 != 0) ctx = env')):
                f.setjmp = True
            m = RE_COPY.match(s)
            if m and m[1] == m[2] and not m[3]:
                continue                                            # mr r8,r8: a mark, no work
            r, w = statement(s, lanes, conditions, f)
            reads |= r & ~writes
            writes |= w
        for r, _ in lanes:                                          # only some of its parts written: the others stay
            reads |= BIT[r] & ~writes
            writes |= BIT[r]
        for r in conditions:
            reads |= BIT[r] & ~writes
            writes |= BIT[r]
        nodes.append(Node(PLAIN, reads, writes, None, unit))
        unit.clear()

    opened = []
    while i < n:
        line = body[i]
        s = line.strip()
        i += 1
        if not s:
            continue
        if s.startswith('//'):                                      # the instruction's text begins its statements
            flush()
            unit.append(line)
            continue
        if s.startswith('loc_'):
            flush()
            nodes.append(Node(LABEL, extra=s[4:12], lines=[line]))
            continue
        m = RE_GOTO.match(s)
        if m:
            flush()
            nodes.append(Node(JUMP, extra=m[1], lines=[line]))
            continue
        m = RE_BRANCH.match(s)
        if m:
            flush()
            nodes.append(Node(BRANCH, registers_read(s), extra=m[2], lines=[line]))
            continue
        if s == 'return;':
            flush()
            nodes.append(Node(RETURN, lines=[line]))
            continue
        if s.startswith('switch ('):
            flush()
            block, labels = [line], []
            while True:
                line = body[i]
                i += 1
                block.append(line)
                g = re.search(r'goto loc_([0-9A-F]{8});', line)
                if g:
                    labels.append(g[1])
                if line.strip() == 'return;':
                    labels.append('return')
                if line.strip() == '}':
                    break
            nodes.append(Node(SWITCH, registers_read(block[0]), extra=labels, lines=block))
            continue
        m = RE_HOOK.match(s)
        if m and not s.startswith('PPC_'):                          # it may change what it is given, never the stack pointer
            flush()
            r = registers_read(m[3])
            nodes.append(Node(HOOK, r, r & ~FIXED, lines=[] if m[1] else [line]))
            if m[1]:
                nodes.append(Node(OPEN, lines=[line]))
                opened.append(len(nodes) - 1)
            continue
        if RE_RETURN_IF.match(s):
            flush()
            nodes.append(Node(RETURN_IF, registers_read(s), lines=[line]))
            continue
        if RE_OPEN.match(s):
            flush()
            nodes.append(Node(OPEN, registers_read(s), lines=[line]))
            opened.append(len(nodes) - 1)
            continue
        if s == 'else {' and not unit and nodes and nodes[-1].kind == CLOSE and nodes[-1].extra[0] == '}':
            nodes.append(Node(CLOSE, extra=('else', None), lines=[line]))
            opened.append(len(nodes) - 1)
            continue
        if s == '}' and opened and not any(x.strip() == '{' for x in unit):
            flush()
            k = opened.pop()
            nodes.append(Node(CLOSE, extra=('}', k), lines=[line]))
            if nodes[k].kind == OPEN:
                nodes[k].extra = len(nodes) - 1
            continue
        m = RE_CALL.match(s)
        if m:
            flush()
            game = m[1].startswith(('sub_', '__save', '__rest', '_')) and not re.match(r'__imp__(?!sub_|_)', m[1])
            nodes.append(Node(CALL if game else OUTSIDE, extra=m[1], lines=[line]))
            continue
        m = RE_POINTER_CALL.match(s)
        if m:
            flush()
            nodes.append(Node(OUTSIDE, registers_read(m[1]), lines=[line]))
            continue
        unit.append(line)
    flush()
    # Behind its last instruction the function returns: a piece that the recompiler has cut off too early runs out of its
    # end. (Not behind a call there: nobody comes back from those.)
    if nodes and nodes[-1].kind in (PLAIN, HOOK, LABEL, RETURN_IF, CLOSE):
        nodes.append(Node(RETURN, lines=['\treturn;']))
    # A function with variable arguments stores r4 to r10 above its frame, whatever its caller passed: possible
    # arguments, but no real reading of them.
    for x in nodes:
        if x.kind == CALL and x.extra.startswith('__save'):
            continue
        if x.kind != PLAIN or x.writes & BIT['r1']:
            break
        for line in x.lines:
            m = RE_HOME.match(line.strip())
            if m and 4 <= int(m[2]) <= 10 and int(m[1]) == 16 + 8 * (int(m[2]) - 3):
                x.extra = (x.extra or 0) | BIT['r' + m[2]]
    return f


def read_text(path):
    with open(path, encoding='utf-8', newline=None) as f:           # LF or CRLF
        return f.read()


def read_source(path):
    """-> [('text', [lines]) or ('function', its first line, name, [lines of its body])]"""
    out, text, body, name, first = [], [], None, None, None
    for line in read_text(path).split('\n'):
        if body is not None:
            if line == '}':
                out.append(('function', first, name, body))
                body = None
            else:
                body.append(line)
            continue
        m = RE_FUNCTION.match(line)
        if m:
            out.append(('text', text))
            text, name, first, body = [], m[1], line, []
            continue
        text.append(line)
    out.append(('text', text))
    return out


# --- The ways through a function ----------------------------------------------


def successors(f):
    nodes = f.nodes
    n = len(nodes)
    label = {x.extra: k for k, x in enumerate(nodes) if x.kind == LABEL}

    def is_else(k):
        return k < n and nodes[k].kind == CLOSE and nodes[k].extra[0] == 'else'
    out = []
    for k, x in enumerate(nodes):
        after = [k + 1] if k + 1 < n else []
        if x.kind == JUMP:
            out.append([label[x.extra]])
        elif x.kind == BRANCH:
            out.append(after + [label[x.extra]])
        elif x.kind == RETURN:
            out.append([])
        elif x.kind == SWITCH:                                      # (beyond its last case nothing comes: the recompiler says so)
            out.append([label[a] for a in dict.fromkeys(x.extra) if a != 'return'])
        elif x.kind == OPEN:                                        # into the braces, or past them, into an `else {` if there is one
            past = x.extra + 1
            if is_else(past):
                past += 1
            out.append(after + [past] if past < n else after)
        elif x.kind == CLOSE and x.extra[0] == '}' and is_else(k + 1):   # out of the braces: past the `else { ... }`
            end = next(j for j in range(k + 2, n) if nodes[j].kind == CLOSE and nodes[j].extra == ('}', k + 1))
            out.append([end + 1] if end + 1 < n else [])
        else:
            out.append(after)
    return out


def reachable(succ):
    """(What stands behind a switch and is never reached is its table, not code.)"""
    seen, work = set(), [0] if succ else []
    while work:
        k = work.pop()
        if k not in seen:
            seen.add(k)
            work += succ[k]
    return seen


def returns(x, succ):
    """Can the function return at this node?"""
    return x.kind in (RETURN, RETURN_IF) or x.kind == SWITCH and 'return' in x.extra or not succ


# --- r14-r31 and f14-f31: saved, restored ---------------------------------------

RE_SAVE = re.compile(r'^PPC_STORE_U64\(ctx\.(r\d+)\.u32 \+ (-?\d+), ctx\.([rf]\d+)\.u64\);$')
RE_RESTORE = re.compile(r'^ctx\.([rf]\d+)\.u64 = PPC_LOAD_U64\(ctx\.(r\d+)\.u32 \+ (-?\d+)\);$')
RE_SLOT = re.compile(r'\(ctx\.(r\d+)\.u32 \+ (-?\d+)\b')
RE_HELPER = re.compile(r'^__(save|rest)(gprlr|fpr|vmx)_(\d+)$')
RE_ADDRESS = re.compile(r'^ea = (-?\d+) \+ ctx\.(r\d+)\.u32;$')
RE_UPDATE = re.compile(r'^ctx\.(r\d+)\.u32 = ea;$')
RE_BACK_CHAIN = re.compile(r'^ctx\.r1\.\w+ = PPC_LOAD_U32\(ctx\.r1\.u32 \+ 0\);$')


def helper_registers(name):
    """The registers a call of __savegprlr_N and so on stores or loads (none for the vectors')."""
    h = RE_HELPER.match(name)
    if not h or h[2] == 'vmx':
        return 0
    return mask(('r' if h[2] == 'gprlr' else 'f') + str(i) for i in range(int(h[3]), 32))


def frames(f, succ):
    """Before each node: {register: its distance from the stack pointer at the function's entry}, for r1 and the
    registers that hold an address of the frame (missing: unknown)."""
    nodes, at = f.nodes, {}
    if not nodes:
        return at
    at[0] = {'r1': 0}
    work = [0]
    while work:
        k = work.pop()
        state, x = at[k], nodes[k]
        tracked = mask(state)
        if x.kind == PLAIN and ((x.reads | x.writes) & tracked or x.writes & BIT['r1']):
            state = dict(state)
            address, done = None, 0
            for line in x.lines:
                s = line.strip()
                if s.startswith('//'):
                    continue
                m = RE_ADDRESS.match(s)
                if m:
                    address = state[m[2]] + int(m[1]) if m[2] in state else None
                    continue
                if s.startswith('ea = '):
                    address = None
                    continue
                r = value = None
                m = RE_UPDATE.match(s)
                if m:
                    r, value = m[1], address
                else:
                    m = RE_COPY.match(s)
                    if m:
                        r, value = m[1], state[m[2]] + int(m[3] or 0) if m[2] in state else None
                    elif RE_BACK_CHAIN.match(s):                    # the caller's frame
                        r, value = 'r1', 0
                if r:
                    done |= BIT[r]
                    if value is None:
                        state.pop(r, None)
                    else:
                        state[r] = value
            for r in names(x.writes & tracked & ~done):
                state.pop(r, None)
        elif x.kind in (CALL, OUTSIDE):
            h = RE_HELPER.match(x.extra) if x.kind == CALL else None
            if not h:
                lost = VOLATILE
            elif h[1] == 'rest' and h[2] == 'gprlr':
                lost = helper_registers(x.extra) | BIT['r12']
            else:
                lost = BIT['r11'] if h[2] == 'vmx' else 0
            if lost & tracked:
                state = {r: v for r, v in state.items() if not BIT[r] & lost}
        elif x.writes & tracked:
            state = {r: v for r, v in state.items() if not BIT[r] & x.writes}
        for q in succ[k]:
            old = at.get(q)
            if old is None:
                at[q] = state
                work.append(q)
            elif old is not state and old != state:
                both = {r: v for r, v in old.items() if state.get(r) == v}
                if both != old:
                    at[q] = both
                    work.append(q)
    return at


def saves(f, succ):
    """-> ({register: ([(node, line, or None for a helper) saving it], [... restoring it])}, the helper calls), for those
    of r14-r31 and f14-f31 that the function saves before it first writes them, in a place of its frame nothing else
    touches, and has put back wherever it returns."""
    nodes = f.nodes
    at = frames(f, succ)
    saving, restoring = collections.defaultdict(list), collections.defaultdict(list)
    touched, helpers = collections.Counter(), []
    for k, x in enumerate(nodes):
        if k not in at:
            continue
        state = at[k]
        if x.kind == PLAIN:
            for j, line in enumerate(x.lines):
                if 'ctx.r' not in line or '// ' in line:
                    continue
                s = line.strip()
                m = RE_SAVE.match(s)
                if m and BIT[m[3]] & SAVED and m[1] in state:
                    saving[m[3]].append((k, j, state[m[1]] + int(m[2])))
                    continue
                m = RE_RESTORE.match(s)
                if m and BIT[m[1]] & SAVED and m[2] in state:
                    restoring[m[1]].append((k, j, state[m[2]] + int(m[3])))
                    continue
                for m in RE_SLOT.finditer(s):
                    if m[1] in state:
                        touched[state[m[1]] + int(m[2])] += 1
        elif x.kind == CALL:
            h = RE_HELPER.match(x.extra)
            if not h:
                continue
            helpers.append(k)
            if h[2] == 'vmx':
                continue
            general = h[2] == 'gprlr'
            origin = state.get('r1' if general else 'r12')
            for i in range(int(h[3]), 32):
                place = None if origin is None else origin - 8 * (33 - i if general else 32 - i)
                (saving if h[1] == 'save' else restoring)[('r' if general else 'f') + str(i)].append((k, None, place))
    out = {}
    if not saving:
        return out, helpers
    # The end of the entry's straight line.
    border = next((k for k, x in enumerate(nodes)
                   if x.kind not in (PLAIN, HOOK) and not (x.kind == CALL and RE_HELPER.match(x.extra))), len(nodes))
    for r in saving:
        b = BIT[r]
        early = [z for z in saving[r] if z[0] < border]
        if early and not any(nodes[q].writes & b for q in range(early[0][0])):
            first = [z for z in early if not any(nodes[q].writes & b for q in range(z[0]))]
        else:                                                       # saved later: on every way from the entry to its first writing
            seen, work = {0}, [0]
            while work:
                k = work.pop()
                if nodes[k].writes & b:
                    continue
                for q in succ[k]:
                    if q not in seen:
                        seen.add(q)
                        work.append(q)
            changed = set()
            work = [q for k in at if nodes[k].writes & b and not any(k == z[0] for z in restoring[r]) for q in succ[k]]
            while work:
                k = work.pop()
                if k not in changed:
                    changed.add(k)
                    work += succ[k]
            first = [z for z in saving[r] if z[0] in seen]
            if any(z[0] in changed for z in first):
                continue
        places = {z[2] for z in first}
        if len(places) != 1 or None in places:
            continue
        place = places.pop()
        others = [z for z in saving[r] if z not in first] + [z for z in restoring[r] if z[2] != place]
        if place >= 0 or touched[place] or any(z[2] == place or z[2] is None or z[1] is None for z in others):
            continue
        out[r] = ([z[:2] for z in first], [z[:2] for z in restoring[r] if z[2] == place])
    # No two registers in one place, and nobody else stores there.
    by_place = collections.defaultdict(list)
    for r, (first, _) in out.items():
        by_place[next(z[2] for z in saving[r] if z[:2] == first[0])].append(r)
    foreign = {z[2] for r in set(saving) | set(restoring) for z in saving[r] + restoring[r]
               if r not in out or (z[:2] not in out[r][0] and z[:2] not in out[r][1])}
    for place, l in by_place.items():
        if len(l) > 1 or place in foreign:
            for r in l:
                out.pop(r, None)
    # Returned with it changed (the pieces the recompiler cuts off at a catch block end like that): its callers see it.
    if out:
        back, wanted = collections.defaultdict(int), mask(out)
        for r, (_, l) in out.items():
            for k, _ in l:
                back[k] |= BIT[r]
        changed, lost, work = {0: 0}, 0, [0]
        while work:
            k = work.pop()
            x = nodes[k]
            if x.kind in (RETURN, RETURN_IF) or x.kind == SWITCH and 'return' in x.extra:
                lost |= changed[k]
            now = (changed[k] | (x.writes & wanted if x.kind in (PLAIN, HOOK) else 0)) & ~back.get(k, 0)
            for q in succ[k]:
                old = changed.get(q)
                if old is None or now & ~old:
                    changed[q] = (old or 0) | now
                    work.append(q)
        for r in names(lost):
            out.pop(r, None)
    return out, helpers


def stays_as_it_is(f):
    return RE_HELPER.match(f.name) is not None or f.setjmp


class Kept:
    """Which of r14-r31 and f14-f31 a function can keep to itself (registers), and what falls away with them."""

    def __init__(self, f, succ):
        self.f = f
        nodes = f.nodes
        self.saved, self.helpers = saves(f, succ)
        self.registers = 0 if stays_as_it_is(f) else mask(self.saved)
        self.lines = collections.defaultdict(dict)                  # {node: {line: register}} saving or restoring
        self.calls = {}                                             # {helper call: its registers}
        for k in self.helpers:
            m = helper_registers(nodes[k].extra)
            if m:
                self.calls[k] = m
        for r, (first, last) in self.saved.items():
            for k, j in first + last:
                if j is not None:
                    self.lines[k][j] = r
        order = sorted(reachable(succ), reverse=True)
        while self.registers:
            # A helper's call goes as a whole or stays.
            partly = [m for m in self.calls.values() if m & self.registers and m & self.registers != m]
            if partly:
                for m in partly:
                    self.registers &= ~m
                continue
            live, again = {}, True
            while again:
                again = False
                for k in order:
                    after = 0
                    for q in succ[k]:
                        after |= live.get(q, 0)
                    reads, writes = self.effect(k) or (0, 0)
                    v = (reads | (after & ~writes)) & self.registers
                    if v != live.get(k, 0):
                        live[k] = v
                        again = True
            bad = live.get(0, 0) & self.registers                   # read before it is written: the caller's value is meant
            for r, (_, last) in self.saved.items():                 # still read behind its restoring: the same
                if BIT[r] & self.registers and any(live.get(q, 0) & BIT[r] for k, _ in last for q in succ[k]):
                    bad |= BIT[r]
            if not bad:
                break
            self.registers &= ~bad

    def effect(self, k, registers=None):
        """What a node reads and writes once those registers are variables; None for a call."""
        x = self.f.nodes[k]
        kept = self.registers if registers is None else registers
        if x.kind == CALL:
            m = self.calls.get(k, 0)
            if m and m & kept == m:
                h = RE_HELPER.match(x.extra)
                if h[2] != 'gprlr':
                    return 0, 0
                return (BIT['r12'], 0) if h[1] == 'save' else (0, BIT['r12'])
            return None
        lines = self.lines.get(k)
        if lines:
            m = mask(lines.values()) & kept
            if m:
                reads = writes = 0
                for j, line in enumerate(x.lines):
                    if not (j in lines and BIT[lines[j]] & kept):
                        reads |= registers_read(line.split('//')[0]) & ~writes
                return (x.reads & ~m) | (reads & m), x.writes & ~m
        return x.reads, x.writes


# --- The whole program ----------------------------------------------------------


class Facts:
    """What the whole program says about each function, as register masks by name.
    blocks    its basic blocks: ([events], [successors], ends), an event being a called function's name, None (a call
              outside) or (read, written, really read); ends: True, False or 'maybe'
    kept      those of r14-r31, f14-f31 it keeps to itself; leaked: those it changes without giving them back
    surely    what it surely writes before it returns, may: what it may write (of what a call may change)
    own       what it reads of its caller besides the arguments; needs: the argument registers it may read, itself or
              passed on; reads: those an instruction really reads
    expected  what its callers read after it besides the results
    saved     those of r14-r31, f14-f31 it reads of its caller's or changes, with all it calls; changed: only the latter
    """


def summarize(path):
    """One file's functions -> [(name, blocks, kept, leaked, setjmp, not understood)]"""
    out = []
    for e in read_source(path):
        if e[0] != 'function':
            continue
        f = parse(e[2], e[3])
        nodes = f.nodes
        n = len(nodes)
        succ = successors(f)
        reach = reachable(succ)
        kept = Kept(f, succ)

        def effect(k):
            x = nodes[k]
            if x.kind in (PLAIN, HOOK, CALL):
                return kept.effect(k)
            return x.reads, 0
        # Written here without being kept: the callers see it change, unless it is saved and restored where it stands.
        leaked = 0
        if not stays_as_it_is(f):
            written = 0
            for k in reach:
                e2 = effect(k)
                if e2:
                    written |= e2[1]
            leaked = written & SAVED & ~kept.registers
            for k in kept.helpers:                                  # a piece behind a catch block puts back what another function saved
                if k in reach and nodes[k].extra.startswith('__rest'):
                    leaked |= helper_registers(nodes[k].extra) & ~kept.registers
            leaked &= ~mask(kept.saved)
        # Basic blocks. (A conditional return ends one: what stands behind it isn't done yet there.)
        starts = {0}
        for k in range(n):
            if len(succ[k]) != 1 or succ[k][0] != k + 1 or nodes[k].kind == RETURN_IF:
                starts.add(k + 1)
                starts.update(succ[k])
        first = sorted(k for k in starts if k in reach)
        index = {k: b for b, k in enumerate(first)}
        blocks = []
        for k0 in first:
            k1 = k0 + 1
            while k1 < n and k1 in reach and k1 not in starts:
                k1 += 1
            events, reads, writes, really, ends = [], 0, 0, 0, False
            for k in range(k0, k1):
                x = nodes[k]
                e2 = effect(k)
                if x.kind == CALL and e2 is None or x.kind == OUTSIDE:
                    if x.kind == OUTSIDE:
                        reads |= x.reads & ~writes
                        really |= x.reads & ~writes
                    if reads or writes:
                        events.append((reads, writes, really))
                        reads = writes = really = 0
                    events.append(x.extra if x.kind == CALL else None)
                    continue
                r, w = e2
                reads |= r & ~writes
                really |= r & ~writes & ~((x.extra or 0) if x.kind == PLAIN else 0)
                writes |= w
                if x.kind == RETURN:
                    ends = True
                if x.kind == RETURN_IF or x.kind == SWITCH and 'return' in x.extra:
                    ends = 'maybe'
            if reads or writes:
                events.append((reads, writes, really))
            last = k1 - 1
            if n and not succ[last] and nodes[last].kind != RETURN:
                ends = True                                         # a call at its very end
            blocks.append((events, [index[q] for q in succ[last]] if n else [], ends))
        out.append((f.name, blocks, kept.registers, leaked, f.setjmp, f.unknown[:3]))
    return out


def solve(blocks, kept, leaked, replaced):
    """The facts of every function, each found by going round until nothing changes."""
    every = list(blocks)
    facts = Facts()
    facts.blocks, facts.kept, facts.leaked = blocks, kept, leaked
    callers = collections.defaultdict(set)
    for n in every:
        for events, _, _ in blocks[n]:
            for e in events:
                if isinstance(e, str) and e in blocks:
                    callers[e].add(n)

    def settle(work, step):
        """step(function) for all in `work`, again for the callers of each one it returns True for (or for those it names)."""
        work = collections.deque(work)
        waiting = set(work)
        while work:
            n = work.popleft()
            waiting.discard(n)
            changed = step(n)
            for c in callers[n] if changed is True else changed or ():
                if c not in waiting:
                    waiting.add(c)
                    work.append(c)

    def backward(n, state, ending, event):
        """The state before each block, from the states behind it: `event` takes one event and the state behind it."""
        bl = blocks[n]
        again = True
        while again:
            again = False
            for b in range(len(bl) - 1, -1, -1):
                events, succ, ends = bl[b]
                s = ending(ends)
                for q in succ:
                    s = [x | y for x, y in zip(s, state[q])]
                for e in reversed(events):
                    s = event(e, s)
                if s != state[b]:
                    state[b] = s
                    again = True
        return state

    # What a function surely writes before it returns.
    facts.surely = surely = {n: 0 if n in replaced else VOLATILE for n in every}

    def step(n):
        bl = blocks[n]
        if not bl or n in replaced:
            return False
        entry, work, result = [None] * len(bl), [0], VOLATILE
        entry[0] = 0
        while work:
            b = work.pop()
            d = entry[b]
            events, succ, ends = bl[b]
            for e in events:
                d |= VOLATILE if e is None else surely.get(e, VOLATILE) if isinstance(e, str) else e[1]
            if ends:
                result &= d
            for q in succ:
                v = d if entry[q] is None else entry[q] & d
                if v != entry[q]:
                    entry[q] = v
                    work.append(q)
        if result == surely[n]:
            return False
        surely[n] = result
        return True
    settle(every, step)

    # What it may write.
    facts.may = may = {n: VOLATILE if n in replaced else 0 for n in every}

    def step(n):
        m = may[n]
        for events, _, _ in blocks[n]:
            for e in events:
                m |= VOLATILE if e is None else may.get(e, VOLATILE) if isinstance(e, str) else e[1] & VOLATILE
        if m == may[n]:
            return False
        may[n] = m
        return True
    settle(every, step)

    # Registers that are no arguments, read before they are written: the frame pointer an exception handler gets in r12,
    # what the linker's tuning left in f0 or r11 ... The direct callers hand them over.
    facts.own = own = {}
    for n in every:
        state = backward(n, [[0]] * len(blocks[n]), lambda ends: [0], lambda e, s: [s[0] & ~VOLATILE] if e is None or isinstance(e, str)
                         else [e[0] | (s[0] & ~e[1])]) if blocks[n] else [[0]]
        own[n] = state[0][0] & ~ARGUMENTS & ~kept[n] & ~FIXED

    # r14-r31, f14-f31 that it, or something it calls without keeping them to itself, reads of its caller's or changes:
    # the caller puts its own value into the context and takes it back.
    facts.saved = saved = {n: own[n] & SAVED | leaked[n] for n in every}
    facts.changed = changed = dict(leaked)
    for table in (saved, changed):
        def spread(n):
            out = []
            for c in callers[n]:
                v = table[n] & ~kept[c] & ~table[c]
                if v:
                    table[c] |= v
                    out.append(c)
            return out
        settle([n for n in every if table[n]], spread)
    for n in every:
        own[n] &= ~SAVED

    # A function that only passes such a register on (it calls one that reads it and hasn't set it on every way there)
    # needs it of its own callers too. (Only r and f registers: the helpers of a film decoder that save everything would
    # drag cr1 and v32-v63 through the whole program, and nothing depends on those.)
    general = mask([f'r{i}' for i in range(32)] + [f'f{i}' for i in range(32)])

    def spread(e0):
        out = []
        for n in callers[e0]:
            def event(e, s):
                if e is None:
                    return [0]
                if isinstance(e, str):
                    return [(own[e] & general if e in blocks and not RE_HELPER.match(e) else 0) | (s[0] & ~may.get(e, VOLATILE))]
                return [s[0] & ~e[1]]
            state = backward(n, [[0]] * len(blocks[n]), lambda ends: [0], event)
            v = state[0][0] & VOLATILE & ~ARGUMENTS & ~own[n]
            if v:
                own[n] |= v
                out.append(n)
        return out
    settle([n for n in every if own[n] & general and not RE_HELPER.match(n)], spread)

    # The argument registers it really reads: an instruction does, here or in a function it calls, before anybody sets
    # them. (What one called function leaves and the next one reads is handed on as on the console.)
    facts.reads = reads = {n: 0 for n in every}
    states = {}

    def step(n):
        if not blocks[n]:
            return False

        def event(e, s):
            if e is None:
                return [0]
            if isinstance(e, str):
                return [reads[e] | (s[0] & ~surely[e]) if e in blocks else 0]
            return [e[2] | (s[0] & ~e[1])]
        states[n] = backward(n, states.get(n) or [[0]] * len(blocks[n]), lambda ends: [0], event)
        v = states[n][0][0] & ARGUMENTS
        if not v & ~reads[n]:
            return False
        reads[n] |= v
        return True
    settle(every, step)

    # The argument registers it may read, itself or by a call before which it hasn't set them (needs), and the registers
    # besides the results that a caller reads after it although it may write them (expected). A value in a register that a
    # call may change survives the call only if the called function, with all it calls, never writes that register: the
    # linker's tuning relies on that, nothing else may.
    facts.needs = needs = {n: 0 for n in every}
    facts.expected = expected = {n: 0 for n in every}
    states = {}

    def step(n):
        if not blocks[n]:
            return []
        out = set()

        def event(e, s):
            live, possible = s
            if e is None:
                return [live & ~VOLATILE, ARGUMENTS]
            if isinstance(e, str):
                if e not in blocks:
                    return [live & ~VOLATILE, ARGUMENTS]
                v = live & VOLATILE & may[e] & ~expected[e] & ~RESULTS
                if v:
                    expected[e] |= v
                    out.add(e)
                return [own[e] | reads[e] | (live & ~surely[e]),
                        needs[e] | (possible & ~may[e]) | (HOOK_ARGUMENTS if e in replaced else 0)]
            return [e[2] | (live & ~e[1]), possible & ~e[1] | e[0] & ~e[2]]
        states[n] = backward(n, states.get(n) or [[0, 0]] * len(blocks[n]),
                             lambda ends: [expected[n] if ends else 0, 0], event)
        live, possible = states[n][0]
        v = (live | possible) & ARGUMENTS
        if v & ~needs[n]:
            needs[n] |= v
            out |= callers[n]
        return out
    settle(every, step)
    return facts


# --- Writing --------------------------------------------------------------------

G = {}                                                              # what every worker needs
RE_CONDITION = re.compile(r'\bctx\.cr(\d)(?:\.(\w+))?')


def start_worker(d):
    G.update(d)


def type_of(r):
    return 'PPCVRegister' if r[0] == 'v' else 'PPCCRRegister' if r[:2] == 'cr' else 'PPCXERRegister' if r == 'xer' else 'PPCRegister'


def condition_parts(x):
    """Which parts of the condition registers (4 bits each) a node reads, and which it sets."""
    def bits(register, part):
        return (1 << PARTS.index(part.replace('un', 'so')) if part else 15) << 4 * int(register)
    reads = writes = 0
    for line in x.lines:
        s = line.strip()
        if s.startswith('//') or 'ctx.cr' not in s:
            continue
        m = RE_CONDITION.match(s)
        now = 0
        if m and m[2] in ('compare', 'setFromMask'):
            now = 15 << 4 * int(m[1])
            s = s[m.end():]
        elif m and re.match(r'\s*=(?!=)', s[m.end():]):
            now = bits(m[1], m[2])
            s = s[m.end():]
        for m in RE_CONDITION.finditer(s):
            reads |= bits(m[1], m[2]) & ~writes
        writes |= now
    return reads, writes


def mode_line(line, tied, local):
    """A switch of the floating point mode with the values tied to it (runtime/cpu/local_registers.h)."""
    m = RE_MODE.match(line)
    if not m:
        return line
    values = ''.join(', ' + r for r in tied)
    if m[4] is not None:
        return f'{m[1]}ppc_rounding(ctx, {local(m[4])}{values});'
    return f"{m[1]}ppc_{'vector' if m[2] == 'enable' else 'scalar'}{'_now' if m[3] else ''}(ctx{values});"


def rewrite_function(name, body, count):
    facts, replaced, caller_reads = G['facts'], G['replaced'], G['caller_reads']
    f = parse(name, body)
    nodes = f.nodes
    n = len(nodes)
    succ = successors(f)
    reach = reachable(succ)
    order = sorted(reach, reverse=True)
    untouched = stays_as_it_is(f)
    kept = Kept(f, succ)
    if kept.registers != facts.kept[name]:
        raise Unknown(f'{name}: two answers')

    # What each node does. For a call: what the called function needs, may need (possible arguments), surely writes, may write.
    reads, writes = [0] * n, [0] * n
    need, may_need, surely, may = [0] * n, [0] * n, [0] * n, [VOLATILE] * n
    instead = {}                                                    # a helper's call that falls away: only the link register is left
    for k, x in enumerate(nodes):
        if x.kind == CALL:
            m = kept.calls.get(k, 0)
            if m and m & kept.registers == m:
                h = RE_HELPER.match(x.extra)
                if h[2] != 'gprlr':
                    instead[k] = []
                elif h[1] == 'save':
                    reads[k] = BIT['r12']
                    instead[k] = ['\tPPC_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);']
                else:
                    writes[k] = BIT['r12']
                    instead[k] = ['\tctx.r12.u64 = PPC_LOAD_U32(ctx.r1.u32 + -8);', '\tctx.lr = ctx.r12.u64;']
            elif x.extra in facts.needs:
                need[k] = facts.own[x.extra] | facts.saved[x.extra]
                may_need[k] = facts.needs[x.extra] | (HOOK_ARGUMENTS if x.extra in replaced else 0)
                surely[k], may[k] = facts.surely[x.extra], facts.may[x.extra]
            else:
                may_need[k], surely[k] = ARGUMENTS, VOLATILE
        elif x.kind == OUTSIDE:
            reads[k], may_need[k], surely[k] = x.reads, ARGUMENTS, VOLATILE
        elif x.kind in (PLAIN, HOOK):
            reads[k], writes[k] = kept.effect(k)
        else:
            reads[k] = x.reads
    is_call = [x.kind in (CALL, OUTSIDE) and k not in instead for k, x in enumerate(nodes)]
    local = 0                                                       # the registers that become variables: only those it touches
    if not untouched:
        for k in reach:
            local |= reads[k] | writes[k]
        local &= VOLATILE | SAVED_CR | kept.registers
    expected = facts.expected[name] | RESULTS

    # What is still needed before and after each node: really read (live), or a possible argument of a later call.
    live, possible = [0] * (n + 1), [0] * (n + 1)
    live_after, possible_after = [0] * n, [0] * n
    again = True
    while again:
        again = False
        for k in order:
            o = p = 0
            for q in succ[k]:
                o |= live[q]
                p |= possible[q]
            if returns(nodes[k], succ[k]):
                o |= expected
            live_after[k], possible_after[k] = o, p
            if is_call[k]:                                          # (a possible argument the called function never writes stays in our variable)
                o, p = reads[k] | need[k] | (o & ~surely[k]), may_need[k] | (p & ~may[k])
            else:
                o, p = reads[k] | (o & ~writes[k]), p & ~writes[k]
            if o != live[k] or p != possible[k]:
                live[k], possible[k] = o, p
                again = True

    def handed_over(k):
        """What has to be in the context at a call."""
        return need[k] | may_need[k] | (live_after[k] & VOLATILE & may[k] & ~surely[k])

    # Where is the context's copy the right one, whichever way led there?
    in_context = [None] * n
    if n:
        in_context[0] = ALL

    def context_after(k, v):
        return v | handed_over(k) | may[k] if is_call[k] else v & ~writes[k]
    work = [0] if n else []
    while work:
        k = work.pop()
        v = context_after(k, in_context[k])
        for q in succ[k]:
            x = v if in_context[q] is None else in_context[q] & v
            if x != in_context[q]:
                in_context[q] = x
                work.append(q)

    # Which float values come from a calculation that the compiler could still move behind the next call? (Loose: not held
    # since it was made. A plain load calculates nothing.)
    loose = [None] * n

    def calculates(k):
        x = nodes[k]
        if x.kind != PLAIN or reads[k] & FLOATS or any(RE_CALCULATION.search(line) for line in x.lines):
            return writes[k] & FLOATS
        return 0
    if n:
        loose[0] = FLOATS
    work = [0] if n and not untouched else []
    while work:
        k = work.pop()
        v = loose[k]
        if is_call[k]:
            v = may[k] & FLOATS
        elif nodes[k].kind == HOOK:
            v = writes[k] & FLOATS
        else:
            if any('Unconditional' in line and 'fpscr' in line for line in nodes[k].lines):
                v = 0
            v = v & ~writes[k] | calculates(k)
        for q in succ[k]:
            x = v if loose[q] is None else loose[q] | v
            if x != loose[q]:
                loose[q] = x
                work.append(q)

    # What a comparison of floats said is fixed at once: a compiler that knows which way a branch went may replace a later
    # question by the comparison itself, by then in another mode. (Only where a call or a switch of the mode can follow.)
    fixed = {}
    comparisons = [] if untouched else [
        k for k in reach if nodes[k].kind == PLAIN and writes[k] & CONDITIONS & local
        and (reads[k] & FLOATS or any(RE_CALCULATION.search(line) for line in nodes[k].lines))]
    if comparisons:
        def switches(k):
            return nodes[k].kind == PLAIN and any('fpscr' in line for line in nodes[k].lines)
        modes = {('enable' in line, 'storeFromGuest' in line) for k in reach if nodes[k].kind == PLAIN
                 for line in nodes[k].lines if 'fpscr' in line and RE_MODE.match(line)}
        border = [k in reach and (is_call[k] or nodes[k].kind == HOOK or len(modes) > 1 and switches(k)) for k in range(n)]
        follows, again = [False] * n, True
        while again:
            again = False
            for k in order:
                if not follows[k] and any(border[q] or follows[q] for q in succ[k]):
                    follows[k] = again = True
        comparisons = [k for k in comparisons if follows[k]]
    if comparisons:
        def whole(m):
            return sum(15 << 4 * i for i in range(8) if m & BIT[f'cr{i}'])
        part_reads, part_writes, part_live = [0] * n, [0] * n, [0] * n
        for k in reach:
            if is_call[k]:
                part_reads[k], part_writes[k] = whole(handed_over(k)), whole(surely[k])
            elif returns(nodes[k], succ[k]):
                part_reads[k] = condition_parts(nodes[k])[0] | whole(expected)
            else:
                part_reads[k], part_writes[k] = condition_parts(nodes[k])
        again = True
        while again:
            again = False
            for k in order:
                o = 0
                for q in succ[k]:
                    o |= part_live[q]
                v = part_reads[k] | (o & ~part_writes[k])
                if v != part_live[k]:
                    part_live[k] = v
                    again = True
        for k in comparisons:
            o = 0
            for q in succ[k]:
                o |= part_live[q]
            fixed[k] = [f'{r}.{PARTS[i]}' for r in names(writes[k] & CONDITIONS & local) for i in range(4)
                        if o >> 4 * int(r[2]) + i & 1]

    used = 0

    def to_local(s):
        def one(m):
            nonlocal used
            if not BIT[m[1]] & local:
                return m[0]
            used |= BIT[m[1]]
            return m[1]
        return RE_REGISTER.sub(one, s)

    def use(m):
        nonlocal used
        used |= m
        return names(m)

    out = []
    for k, x in enumerate(nodes):
        if k not in reach:
            out += x.lines
            continue
        lines = instead.get(k, x.lines)
        gone = kept.lines.get(k)
        if gone:
            lines = [line for j, line in enumerate(x.lines) if not (j in gone and BIT[gone[j]] & kept.registers)]
        indent = re.match(r'\t*', lines[0])[0] if lines else '\t'
        have = in_context[k] if in_context[k] is not None else ALL
        if x.kind == PLAIN and any('fpscr' in line for line in lines):
            tied = use((live[k] | possible[k]) & local & (FLOATS | (loose[k] or 0)))
            lines = [mode_line(line, tied, to_local) for line in lines]
            count['switches of the mode'] += 1
            count['values tied to them'] += len(tied)
        if (is_call[k] or x.kind == HOOK) and not untouched:        # what is called may switch the mode
            hold = use((live_after[k] | possible_after[k]) & local & (loose[k] or 0) & ~(VOLATILE & may[k] if is_call[k] else writes[k]))
            if hold:
                out.append(f"{indent}ppc_holds({', '.join(hold)});")
                count['values held over calls'] += len(hold)
        if is_call[k]:
            address = None
            if k and nodes[k - 1].kind == PLAIN:
                for line in nodes[k - 1].lines:
                    m = re.match(r'^\s*ctx\.lr = 0x([0-9A-F]+);', line)
                    if m:
                        address = int(m[1], 16)
            # One of r14-r31, f14-f31 for the called function: a caller's caller may still have its own in the context.
            lent = (need[k] & SAVED | caller_reads.get(address, 0)) & local
            before = [f'{indent}ctx.{r} = {r};' for r in use(handed_over(k) & local & ~have & ~lent)]
            behind = []
            if G['poison'] and not RE_HELPER.match(x.extra or ''):
                # (What it never changes has to stay as it is: the callers' callers may still rely on it.
                # And the pointer itself, in a function whose registers stay in the context.)
                p = VOLATILE & may[k] & ~handed_over(k) & ~(ARGUMENTS if x.kind == OUTSIDE else 0) & ~(x.reads & ~local)
                before.append(f'{indent}ppc_poison(ctx, 0x{p & 0xFFFFFFFF:X}u, 0x{p >> 32 & 0xFFFFFFFF:X}u, '
                              f'0x{p >> 64 & 0xFFFFFFFFFFFFFFFF:X}ull, 0x{p >> 192 & 0x7FF:X}u);')
            count['stores before calls'] += len(before)
            if lent:
                before.insert(0, indent + '{')
                for r in use(lent):
                    before.append(f'{indent}const PPCRegister kept_{r} = ctx.{r}; ctx.{r} = {r};')
                    behind.append(f'{indent}{r} = ctx.{r}; ctx.{r} = kept_{r};')
                behind.append(indent + '}')
            # (Possible arguments of a later call too: that call stores our variable, so it has to hold what this one left.)
            for r in use((live_after[k] | possible_after[k]) & VOLATILE & local & may[k]):
                behind.append(f'{indent}{r} = ctx.{r};')
                count['loads after calls'] += 1
            line = lines[-1]
            if x.kind == CALL and goes_direct(x.extra, replaced, facts.kept):
                line = line.replace(x.extra + '(', '__imp__' + x.extra + '(')
                count['direct calls'] += 1
            out += before + [to_local(z) for z in lines[:-1]] + [to_local(line)] + behind
            count['calls'] += 1
            continue
        if x.kind in (RETURN, RETURN_IF) or x.kind == SWITCH and 'return' in x.extra:
            results = use(expected & local & ~have)
            if results:
                put = ' '.join(f'ctx.{r} = {r};' for r in results)
                count['results'] += len(results)
                if x.kind == RETURN:
                    out.append(indent + put)
                    out += lines
                elif x.kind == RETURN_IF:
                    out.append(to_local(lines[0]).replace(') return;', f') {{ {put} return; }}'))
                else:
                    out += [to_local(z).replace('return;', put + ' return;') for z in lines]
                continue
        out += [to_local(z) for z in lines]
        if fixed.get(k):
            out.append(f"{indent}ppc_holds({', '.join(fixed[k])});")
            count['comparisons fixed'] += 1
    head = list(f.head)
    entry = live[0] | possible[0] if n else 0
    for r in names(used & ~FIXED):
        head.append(f"\t{type_of(r)} {r}{f' = ctx.{r}' if entry & BIT[r] else '{}'};")
    return head + out


RE_NAMESPACE = re.compile(r'^// Namespaced by scripts/region_ppc\.py: (\w+)$', re.M)


def goes_direct(name, replaced, known):
    """May a call of this function go straight to its recompiled body?"""
    return name.startswith('sub_') and name in known and name not in replaced


def write_if_changed(path, text):
    path = pathlib.Path(path)
    try:
        if read_text(path) == text:
            return 0
    except (OSError, UnicodeDecodeError):
        pass
    new = path.with_name(path.name + '.new')
    with open(new, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    os.replace(new, path)
    return 1


def rewrite_file(job):
    source, target = job
    count = collections.Counter()
    out = []
    replaced, known = G['replaced'], G['facts'].kept

    def strong(m):
        return f'PPC_FUNC({m[1]})' if goes_direct(m[1], replaced, known) else m[0]
    for e in read_source(source):
        if e[0] == 'text':
            out.append(re.sub(r'\bPPC_WEAK_FUNC\((\w+)\)', strong, '\n'.join(e[1])))
        else:
            out.append('\n'.join([e[1]] + rewrite_function(e[2], e[3], count) + ['}']))
    text = '\n'.join(out)
    include = '#include "ppc_recomp_shared.h"\n'
    if text.count(include) != 1:
        raise Unknown(f'{source}: no {include.strip()}')
    # The bodies that are called from here, declared (in the region's namespace, if there is one). In each file, not in a
    # header for all: a new hook changes only the files that call its function then.
    called = sorted({x for x in re.findall(r'\b__imp__(sub_\w+)\(ctx, base\);', text) if goes_direct(x, replaced, known)})
    namespace = RE_NAMESPACE.search(text)
    linkage = '' if namespace else 'extern "C" '
    declared = [f'{linkage}PPC_FUNC(__imp__{x});' for x in called]
    if namespace:
        declared = [f'namespace {namespace[1]}', '{', *declared, '}']
    text = text.replace(include, include + '#include <cpu/local_registers.h>\n\n' + '\n'.join(declared) + '\n')
    count['files changed'] += write_if_changed(target, text)
    return count


# --- What the runtime replaces and reads ------------------------------------------


def write_list(target, folders):
    """The functions the runtime's sources define (sub_X), and the registers of a caller they read (its return address)."""
    texts = [re.sub(r'//[^\n]*|/\*.*?\*/', '', path.read_text(encoding='utf-8', errors='replace'), flags=re.S)
             for folder in folders for path in sorted(pathlib.Path(folder).rglob('*')) if path.suffix in ('.cpp', '.h', '.inc', '.mm')]
    # PPC_FUNC, and every macro that defines the function its first argument names: SB_HOOK, or a file's own.
    define = re.compile(r'^[ \t]*#[ \t]*define[ \t]+(\w+)\((\w+)[^()\n]*\)((?:[^\\\n]|\\\n|\\)*)', re.M)
    macros = [m.groups() for text in texts for m in define.finditer(text)]
    makers = {'PPC_FUNC'}
    while True:
        more = {name for name, argument, body in macros if re.search(rf"\b(?:{'|'.join(makers)})\({argument}\b", body)}
        if more <= makers:
            break
        makers |= more
    found = set()
    for text in texts:
        found.update(re.findall(rf"\b(?:{'|'.join(makers)})\((sub_[0-9A-F]{{8}})\b", text))
        found.update(f'{a} {r}' for a, r in re.findall(r'\bSB_CALLER_REGISTER\(0x([0-9A-F]{8}), ([rf]\d+)\)', text))
    if not found:
        sys.exit(f'nothing found in {folders}')
    write_if_changed(target, '\n'.join(sorted(found)) + '\n')


def read_list(path, names_header, addresses):
    lines = read_text(path).split('\n')
    replaced = {l for l in lines if l.startswith('sub_')}
    caller_reads = collections.defaultdict(int)
    pairs = [(int(l.split()[0], 16), l.split()[1]) for l in lines if l and not l.startswith('sub_')]
    if names_header:                                                # another region's: a function without a row isn't hooked there
        rows = dict(re.findall(r'^#define SB_\w+?_(sub_[0-9A-F]{8}) (sub_[0-9A-F]{8})$', read_text(names_header), re.M))
        replaced = {rows[x] for x in replaced if x in rows}
        rows = {int(a, 16): int(b, 16) for a, b in
                re.findall(r'^SB_\w+_ADDRESS\(0x([0-9A-F]{8}), 0x([0-9A-F]{8})\)', read_text(addresses), re.M)}
        pairs = [(rows[a], r) for a, r in pairs if a in rows]
    for a, r in pairs:
        if not BIT[r] & SAVED:
            sys.exit(f'{path}: {r}: SB_CALLER_REGISTER is for r14-r31 and f14-f31')
        caller_reads[a] |= BIT[r]
    return replaced, dict(caller_reads)


def default_jobs():
    """Up to 8 processes, but no more than this one may use: a build held to some processors (taskset, a container)
    or to fewer jobs (CMAKE_BUILD_PARALLEL_LEVEL) stays within that."""
    try:
        n = len(os.sched_getaffinity(0))    # (Linux)
    except AttributeError:
        n = os.cpu_count() or 1
    level = os.environ.get('CMAKE_BUILD_PARALLEL_LEVEL', '')
    if level.isdigit() and int(level) > 0:
        n = min(n, int(level))
    return max(1, min(n, 8))


def rewrite(a):
    replaced, caller_reads = read_list(a.replaced, a.names, a.addresses)
    files = sorted(glob.glob(os.path.join(a.ppc, 'ppc_recomp.*.cpp')))
    if not files:
        sys.exit(f'{a.ppc}: no ppc_recomp.*.cpp')
    jobs = a.jobs or default_jobs()
    with concurrent.futures.ProcessPoolExecutor(jobs) as pool:
        functions = [f for l in pool.map(summarize, files, chunksize=2) for f in l]
    unknown = [(f[0], f[5]) for f in functions if f[5]]
    if unknown:
        raise Unknown(f'{a.ppc}: statements this script does not know in {len(unknown)} functions, e.g. {unknown[:3]}.')
    facts = solve({f[0]: f[1] for f in functions}, {f[0]: f[2] for f in functions}, {f[0]: f[3] for f in functions}, replaced)
    facts.setjmp = {f[0] for f in functions if f[4]}
    if a.facts:
        with open(a.facts, 'wb') as f:
            pickle.dump((facts.own, facts.needs, facts.surely, facts.may, facts.expected, facts.saved, facts.changed,
                         {f[0]: (f[2], f[3], f[4]) for f in functions}), f)
    del facts.blocks                                                # (only solve() needs them)
    os.makedirs(a.output, exist_ok=True)
    targets = [os.path.join(a.output, os.path.basename(f)) for f in files]
    total = collections.Counter()
    with concurrent.futures.ProcessPoolExecutor(jobs, initializer=start_worker, initargs=(
            {'facts': facts, 'replaced': replaced, 'caller_reads': caller_reads, 'poison': a.poison},)) as pool:
        for c in pool.map(rewrite_file, list(zip(files, targets)), chunksize=2):
            total.update(c)
    text = f'{a.ppc}: {len(functions)} functions in {len(files)} files, {len(replaced)} replaced by the runtime; ' + \
        ', '.join(f'{v} {k}' for k, v in total.items())
    print(text)
    if a.report:
        with open(a.report, 'w', encoding='utf-8') as f:
            f.write(text + '\n')
            for title, table in (('setjmp', {x: 0 for x in facts.setjmp}),
                                 ('changes r14-r31 or f14-f31 without giving them back', {x: m for x, m in facts.leaked.items() if m}),
                                 ('reads registers of its caller that are no arguments', {x: m for x, m in facts.own.items() if m}),
                                 ('its callers read more than the results', {x: m for x, m in facts.expected.items() if m})):
                f.write(f'\n{title}: {len(table)} functions\n')
                f.writelines(f"  {x} {' '.join(names(m))}\n" for x, m in sorted(table.items()))


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest='command', required=True)
    c = sub.add_parser('replaced')
    c.add_argument('list')
    c.add_argument('folders', nargs='+')
    c = sub.add_parser('rewrite')
    c.add_argument('ppc')
    c.add_argument('output')
    c.add_argument('--replaced', required=True)
    c.add_argument('--names')
    c.add_argument('--addresses')
    c.add_argument('--jobs', type=int, default=0)
    c.add_argument('--report')
    c.add_argument('--facts')
    c.add_argument('--poison', action='store_true')
    a = p.parse_args()
    try:
        if a.command == 'replaced':
            write_list(a.list, a.folders)
        else:
            rewrite(a)
    except Unknown as e:
        sys.exit(f'{e}\nIs the code from another version of XenonRecomp? -DSB_LOCAL_REGISTERS=OFF builds it as it is.')


if __name__ == '__main__':
    main()
