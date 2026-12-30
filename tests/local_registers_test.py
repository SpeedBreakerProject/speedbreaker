#!/usr/bin/env python3
"""scripts/local_registers.py on a made-up recompiler output, and what the runtime's sources promise it.

    local_registers_test.py <the repository's folder>
        1. Six small functions as XenonRecomp writes them (a leaf, two with a
           stack frame, one with setjmp, two that the runtime replaces, one cut
           off too early), in the wrapper form (XenonRecomp built on a Mac or with MSVC), in the alias
           form (clang elsewhere; LF and CRLF) and namespaced for another
           region: the rewritten code must hold the registers in variables,
           hand over what a call needs, call directly what it may, and leave
           the rest alone, the same in every form. A second run must change
           nothing, a new replacement only its callers, and a statement the
           script doesn't know must stop it.
        2. No file of runtime/ reads r14-r31 or f14-f31 of the function that
           called it but through SB_CALLER_REGISTER (cpu/caller_register.h):
           those may live in a variable of that function.

What the rewritten code does is another matter: tests/registers/ runs every
function of the game both ways, from the same registers and memory.
"""
import pathlib
import re
import subprocess
import sys
import tempfile

NS = 'pal_es'
FRAME = '''\tPPC_FUNC_PROLOGUE();
\tPPCRegister temp{};
\tuint32_t ea{};
\t// mflr r12
\tctx.r12.u64 = ctx.lr;
\t// stw r12,-8(r1)
\tPPC_STORE_U32(ctx.r1.u32 + -8, ctx.r12.u32);
\t// std r31,-16(r1)
\tPPC_STORE_U64(ctx.r1.u32 + -16, ctx.r31.u64);
\t// stwu r1,-112(r1)
\tea = -112 + ctx.r1.u32;
\tPPC_STORE_U32(ea, ctx.r1.u32);
\tctx.r1.u32 = ea;
'''
END = '''\t// addi r1,r1,112
\tctx.r1.s64 = ctx.r1.s64 + 112;
\t// lwz r12,-8(r1)
\tctx.r12.u64 = PPC_LOAD_U32(ctx.r1.u32 + -8);
\t// mtlr r12
\tctx.lr = ctx.r12.u64;
\t// ld r31,-16(r1)
\tctx.r31.u64 = PPC_LOAD_U64(ctx.r1.u32 + -16);
\t// blr 
\treturn;
'''
FUNCTIONS = {
    # r3 = r3 + r4, by way of r11
    'sub_82000010': '''\tPPC_FUNC_PROLOGUE();
\t// add r11,r3,r4
\tctx.r11.u64 = ctx.r3.u64 + ctx.r4.u64;
\t// mr r3,r11
\tctx.r3.u64 = ctx.r11.u64;
\t// blr 
\treturn;
''',
    # keeps its argument in r31 over a direct call, one through a pointer and one that the runtime replaces
    'sub_82000040': FRAME + '''\t// mr r31,r3
\tctx.r31.u64 = ctx.r3.u64;
\t// li r4,1
\tctx.r4.s64 = 1;
\t// bl 0x82000010
\tctx.lr = 0x82000060;
\tsub_82000010(ctx, base);
\t// lwz r10,0(r31)
\tctx.r10.u64 = PPC_LOAD_U32(ctx.r31.u32 + 0);
\t// mtctr r10
\tctx.ctr.u64 = ctx.r10.u64;
\t// bctrl 
\tctx.lr = 0x8200006C;
\tPPC_CALL_INDIRECT_FUNC(ctx.ctr.u32);
\t// mr r3,r31
\tctx.r3.u64 = ctx.r31.u64;
\t// bl 0x820000c0
\tctx.lr = 0x82000074;
\tsub_820000C0(ctx, base);
''' + END,
    # a comparison of floats and a loaded one kept over a switch of the mode
    'sub_82000090': FRAME + '''\t// mr r31,r3
\tctx.r31.u64 = ctx.r3.u64;
\t// lfs f0,0(r3)
\tctx.fpscr.disableFlushMode();
\ttemp.u32 = PPC_LOAD_U32(ctx.r3.u32 + 0);
\tctx.f0.f64 = double(temp.f32);
\t// fcmpu cr6,f1,f0
\tctx.cr6.compare(ctx.f1.f64, ctx.f0.f64);
\t// ble cr6,0x820000b4
\tif (!ctx.cr6.gt) goto loc_820000B4;
\t// vaddfp v0,v0,v0
\tctx.fpscr.enableFlushMode();
\tsimde_mm_store_ps(ctx.v0.f32, simde_mm_add_ps(simde_mm_load_ps(ctx.v0.f32), simde_mm_load_ps(ctx.v0.f32)));
\t// stfs f0,4(r31)
\tctx.fpscr.disableFlushMode();
\ttemp.f32 = float(ctx.f0.f64);
\tPPC_STORE_U32(ctx.r31.u32 + 4, temp.u32);
loc_820000B4:
\t// mr r3,r31
\tctx.r3.u64 = ctx.r31.u64;
''' + END,
    # the one the runtime replaces
    'sub_820000C0': '''\tPPC_FUNC_PROLOGUE();
\t// blr 
\treturn;
''',
    # cut off too early: behind the braces it runs out of its end
    'sub_820000D0': '''\tPPC_FUNC_PROLOGUE();
\t// li r3,1
\tctx.r3.s64 = 1;
\t// cmpwi cr6,r4,0
\tctx.cr6.compare<int32_t>(ctx.r4.s32, 0, ctx.xer);
\t// beq cr6,0x82000010
\tif (ctx.cr6.eq) {
\t\tsub_82000010(ctx, base);
\t\treturn;
\t}
''',
    'sub_820000E0': '''\tPPC_FUNC_PROLOGUE();
\tPPCContext env{};
\tPPCRegister temp{};
\t// bl 0x826bf180
\tctx.lr = 0x820000E8;
\tenv = ctx;
\ttemp.s64 = setjmp(*reinterpret_cast<jmp_buf*>(base + ctx.r3.u32));
\tif (temp.s64 != 0) ctx = env;
\tctx.r3 = temp;
\t// blr 
\treturn;
''',
}
RUNTIME = '''// SB_HOOK(sub_82000010) in a comment is none.
#define SB_HOOK(name) \\
    PPC_FUNC(name)
#define COUNTED(sub, what) \\
    int s_##what; \\
    SB_HOOK(sub) { s_##what++; __imp__##sub(ctx, base); }
COUNTED(sub_82000090, floats)
SB_HOOK(sub_820000C0)
{
    if (ctx.lr == 0x82000074)
        Use(SB_CALLER_REGISTER(0x82000074, r31).u32);
}
'''
failures = []


def check(good, what):
    if not good:
        failures.append(what)


def output(form):
    """The one source file of a made-up XenonRecomp output."""
    lines = ['#include "ppc_recomp_shared.h"', '']
    if form == 'region':
        lines = [f'// Namespaced by scripts/region_ppc.py: {NS}', *lines, f'namespace {NS}', '{', '']
    for name, body in FUNCTIONS.items():
        if form.startswith('alias'):
            lines.append(f'__attribute__((alias("__imp__{name}"))) PPC_WEAK_FUNC({name});')
        kind = 'PPC_FUNC' if form == 'region' else 'PPC_FUNC_IMPL'
        lines += [f'{kind}(__imp__{name}) {{', *body.rstrip('\n').split('\n'), '}', '']
        if not form.startswith('alias'):
            lines += [f'PPC_WEAK_FUNC({name}) {{', f'\t__imp__{name}(ctx, base);', '}', '']
    if form == 'region':
        lines += ['}', '']
    text = '\n'.join(lines)
    return text.replace('\n', '\r\n') if form == 'alias-crlf' else text


def run(script, *arguments):
    try:
        return subprocess.run([sys.executable, '-I', str(script), *map(str, arguments)], capture_output=True, text=True, timeout=60)
    except subprocess.TimeoutExpired:
        return subprocess.CompletedProcess(arguments, 1, '', 'it never ended')


def bodies(text):
    return dict(re.findall(r'^PPC_FUNC(?:_IMPL)?\(__imp__(\w+)\) \{\n(.*?)^\}$', text, re.M | re.S))


def rewritten(script, folder, form):
    ppc = folder / form
    ppc.mkdir()
    (ppc / 'ppc_recomp.0.cpp').write_bytes(output(form).encode())
    runtime = folder / 'runtime'
    runtime.mkdir(exist_ok=True)
    (runtime / 'hook.cpp').write_text(RUNTIME)
    replaced = folder / 'replaced.txt'
    r = run(script, 'replaced', replaced, runtime)
    check(r.returncode == 0 and replaced.read_text() == '82000074 r31\nsub_82000090\nsub_820000C0\n', f'the list: {r.stderr}{replaced.read_text()!r}')
    out = folder / f'{form}-out'
    more = []
    if form == 'region':  # (this made-up region's functions lie where the USA's do)
        (folder / 'names.h').write_text('#define SB_PAL_ES_sub_82000090 sub_82000090\n#define SB_PAL_ES_sub_820000C0 sub_820000C0\n')
        (folder / 'addresses.inc').write_text('SB_PAL_ES_ADDRESS(0x82000074, 0x82000074)\n')
        more = ['--names', folder / 'names.h', '--addresses', folder / 'addresses.inc']
    command = [script, 'rewrite', ppc, out, '--replaced', replaced, '--jobs', 1, *more]
    r = run(*command)
    check(r.returncode == 0, f'{form}: exit {r.returncode}: {r.stderr[-400:]}')
    if r.returncode:
        return ''
    file = out / 'ppc_recomp.0.cpp'
    before = file.stat().st_mtime_ns
    r = run(*command)
    check(r.returncode == 0 and file.stat().st_mtime_ns == before, f'{form}: a second run writes again')
    text = file.read_bytes().decode()
    check('\r' not in text, f'{form}: a CR is left')
    return text


def check_code(form, text):
    b = bodies(text)
    check(sorted(b) == sorted(FUNCTIONS), f'{form}: other functions: {sorted(b)}')
    if failures:
        return
    leaf, calls, floats = b['sub_82000010'], b['sub_82000040'], b['sub_82000090']
    # The leaf: r11 a variable that never reaches the context, the result at the end.
    check('PPCRegister r3 = ctx.r3;' in leaf and 'PPCRegister r4 = ctx.r4;' in leaf and 'PPCRegister r11{};' in leaf, f'{form}: leaf: {leaf}')
    check('r11.u64 = r3.u64 + r4.u64;' in leaf and 'ctx.r11' not in leaf and re.search(r'ctx\.r3 = r3;\n\treturn;', leaf), f'{form}: leaf: {leaf}')
    # r31 kept to itself: neither saved on the stack nor restored, and not in the context ...
    check('ctx.r31.u64' not in calls and 'PPC_STORE_U64(ctx.r1.u32 + -16' not in calls and 'PPC_LOAD_U64(ctx.r1.u32 + -16' not in calls,
          f'{form}: r31 still goes over the stack: {calls}')
    # ... but at the one call whose replacement asks for it, the caller's own put back after it.
    at = calls.index('sub_820000C0(ctx, base);')
    check('__imp__sub_820000C0' not in calls, f'{form}: the replaced function is called directly')
    check('const PPCRegister kept_r31 = ctx.r31; ctx.r31 = r31;' in calls[:at] and calls.count('kept_r31 = ctx.r31') == 1, f'{form}: no r31 for the hook: {calls}')
    check('ctx.r31 = kept_r31;' in calls[at:], f'{form}: the r31 of the caller further up is lost: {calls}')
    # A direct call goes to the body, with both arguments in the context; the pointer's too.
    check(re.search(r'ctx\.r4 = r4;.*\t__imp__sub_82000010\(ctx, base\);', calls, re.S) and 'PPC_CALL_INDIRECT_FUNC(ctr.u32);' in calls, f'{form}: calls: {calls}')
    check(re.search(r'__imp__sub_82000010\(ctx, base\);\n(?!\tr31)', calls), f'{form}: r31 taken back after a call: {calls}')
    # The mode: switched with what is alive tied to it, the comparison's answer held at once.
    check(re.search(r'ppc_scalar\(ctx, (?:\w+, )*f1\b', floats) and re.search(r'ppc_vector\(ctx, (?:\w+, )*f0\b', floats), f'{form}: the mode: {floats}')
    check(re.search(r'cr6\.compare\(f1\.f64, f0\.f64\);\n\tppc_holds\(cr6\.gt\);', floats), f'{form}: the comparison: {floats}')
    check('fpscr' not in floats, f'{form}: a switch without the values: {floats}')
    # Out of its end with the result too.
    check(re.search(r'\n\t\}\n\tctx\.r3 = r3;\n\treturn;\n$', b['sub_820000D0']), f"{form}: out of the end: {b['sub_820000D0']}")
    # setjmp's function as it was.
    check(b['sub_820000E0'] == FUNCTIONS['sub_820000E0'], f"{form}: setjmp: {b['sub_820000E0']}")
    # Weak only where the runtime replaces: a hook that is missing from the list is a duplicate symbol.
    weak = re.findall(r'PPC_WEAK_FUNC\((\w+)\)', text)
    check(weak == ['sub_82000090', 'sub_820000C0'], f'{form}: weak: {weak}')
    check(all(f'PPC_FUNC({n})' in text for n in FUNCTIONS if n not in weak), f'{form}: a sub_X is missing')
    declared = 'PPC_FUNC(__imp__sub_82000010);' if form == 'region' else 'extern "C" PPC_FUNC(__imp__sub_82000010);'
    check(text.count('#include <cpu/local_registers.h>') == 1 and text.index(declared) < text.index('PPC_FUNC_PROLOGUE'), f'{form}: the declaration')


def check_runtime(root):
    """No r14-r31, f14-f31 of a caller without its name."""
    places = 0
    for path in sorted((root / 'runtime').rglob('*')):
        if path.suffix not in ('.cpp', '.h', '.inc', '.mm') or 'thirdparty' in path.parts:
            continue
        name = path.relative_to(root).as_posix()
        text = re.sub(r'/\*.*?\*/', lambda m: '\n' * m[0].count('\n'), path.read_text(encoding='utf-8', errors='replace'), flags=re.S)
        for i, line in enumerate(text.split('\n'), 1):
            line = re.sub(r'//.*', '', line)
            places += len(re.findall(r'\bSB_CALLER_REGISTER\(0x[0-9A-F]{8}, [rf]\d+\)', line))
            if re.search(r'\b(?:ctx|context|c)(?:\.|->)[rf](?:1[4-9]|2\d|3[01])\b', line) and name != 'runtime/report/crash.cpp':
                check(False, f'{name}:{i}: a register of the caller without SB_CALLER_REGISTER: {line.strip()}')
    check(places > 0, 'no SB_CALLER_REGISTER found in runtime/: has it another name now?')
    return places


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    root = pathlib.Path(sys.argv[1])
    script = root / 'scripts' / 'local_registers.py'
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        texts = {}
        for form in ('wrapper', 'alias', 'alias-crlf', 'region'):
            texts[form] = rewritten(script, tmp, form)
            if texts[form]:
                check_code(form, texts[form])
        if not failures:
            for form in ('alias', 'alias-crlf', 'region'):
                check(bodies(texts[form]) == bodies(texts['wrapper']), f'{form}: other code than from the wrapper form')
            check(texts['alias'] == texts['alias-crlf'], 'the alias form comes out otherwise with CRLF')
            # One more replacement: its callers go through the weak name now.
            (tmp / 'more.txt').write_text('82000074 r31\nsub_82000010\nsub_820000C0\n')
            r = run(script, 'rewrite', tmp / 'wrapper', tmp / 'more', '--replaced', tmp / 'more.txt', '--jobs', 1)
            more = (tmp / 'more' / 'ppc_recomp.0.cpp').read_text() if r.returncode == 0 else ''
            check('PPC_WEAK_FUNC(sub_82000010)' in more and '\tsub_82000010(ctx, base);' in more, f'a new replacement: {r.stderr}')
            # A statement of another recompiler.
            (tmp / 'new').mkdir()
            (tmp / 'new' / 'ppc_recomp.0.cpp').write_text(output('wrapper').replace('\tctx.r11.u64 = ctx.r3.u64 + ctx.r4.u64;', '\tNEW(ctx.r3) <- ctx.r4;'))
            r = run(script, 'rewrite', tmp / 'new', tmp / 'new-out', '--replaced', tmp / 'replaced.txt', '--jobs', 1)
            check(r.returncode != 0 and 'does not know' in r.stderr and not (tmp / 'new-out').exists(), f'an unknown statement: exit {r.returncode} {r.stderr[-300:]}')
            # Something wrong that only the second round sees, in a process of its own: a message too, not an endless wait.
            (tmp / 'odd').mkdir()
            (tmp / 'odd' / 'ppc_recomp.0.cpp').write_text(output('wrapper').replace('#include "ppc_recomp_shared.h"', '#include "ppc_shared.h"'))
            r = run(script, 'rewrite', tmp / 'odd', tmp / 'odd-out', '--replaced', tmp / 'replaced.txt', '--jobs', 1)
            check(r.returncode != 0 and 'ppc_recomp_shared.h' in r.stderr and 'Traceback' not in r.stderr, f'no shared header: exit {r.returncode} {r.stderr[-300:]}')
    places = check_runtime(root)
    if failures:
        sys.exit('FAIL: ' + '\nFAIL: '.join(failures[:12]))
    print(f'PASS: {len(FUNCTIONS)} functions in 4 forms; {places} registers of a caller named in runtime/')


if __name__ == '__main__':
    main()
