#!/usr/bin/env python3
"""Check RP-6 approved source changes against the RP-4 Git baseline."""
import argparse
import difflib
from pathlib import Path
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parent.parent
# Preserve literals, preprocessing numbers, and multi-character punctuators.
LEX = re.compile(r'''(?P<comment>/\*.*?\*/|//[^\n]*)|(?P<literal>(?:u8|[uUL])?"(?:\\.|[^"\\\n])*"|(?:u8|[uUL])?'(?:\\.|[^'\\\n])*')|(?P<newline>\n)|(?P<space>[^\S\n]+)|(?P<token>[A-Za-z_]\w*|(?:\d|\.\d)(?:[eEpP][+-]|[\w.]|')*|>>=|<<=|\.\.\.|##|->|\+\+|--|<<|>>|<=|>=|==|!=|&&|\|\||[+*/%&|^\-=!<>]=|[^\s])''', re.S)


def tokenize(source):
    """Apply line splicing before lexing; retain directive boundaries."""
    source = source.replace('\r\n', '\n').replace('\r', '\n')
    source = source.replace('\\\n', '')
    out = []
    bol, directive = True, False
    for m in LEX.finditer(source):
        kind, value = m.lastgroup, m.group()
        if kind in ('comment', 'space'):
            continue
        if kind == 'newline':
            if directive:
                out.append('<PP-END>')
            bol, directive = True, False
            continue
        if bol and value == '#':
            directive = True
            out.append('<PP-START>')
        # Function-like macro definitions require adjacency of name and '('.
        if directive and value == '(' and len(out) >= 4 and out[-4:-1] == ['<PP-START>', '#', 'define']:
            out.append('<ADJACENT>' if m.start() and not source[m.start()-1].isspace() and source[m.start()-1] != '/' else '<SEPARATED>')
        out.append(value)
        bol = False
    if directive:
        out.append('<PP-END>')
    return out


def replace_checked(tokens, old, new, count):
    a, b = tokenize(old), tokenize(new)
    hits = [i for i in range(len(tokens)-len(a)+1) if tokens[i:i+len(a)] == a]
    if len(hits) != count:
        raise ValueError(f'Expected {count}, found {len(hits)}: {old}')
    for i in reversed(hits):
        tokens[i:i+len(a)] = b
    return tokens


MODE = 'Z80_TEST_8_3_MODE'
RAW_RANGE = ' || '.join(f'{MODE} == {n}' for n in (29,30,31,34,35))
FLP_GUARD = f'{MODE} == 34 || {MODE} == 35'
RULES = {
    'boot_monitor.c': [(f'#if {MODE} == 35', '#if BOOT_MONITOR_TEST_ENABLE_XS', 1)],
    'boot_monitor.h': [(f'#if {MODE} == 35', '#if BOOT_MONITOR_TEST_ENABLE_XS', 1)],
    'pt_qmi_floppy.c': [
        (f'#if {FLP_GUARD}', '#if FLP_TEST_METADATA_GUARD', 4),
        (f'#if {MODE} == 34 && RAW34_SUBTEST == 3', '#if FLP_TEST_ALLOW_LAST_SECTOR', 1),
        (f'#if {MODE} == 24', '#if FLP_TEST_LIMIT_WRITE_LBA2001', 1),
        (f'#if {MODE} == 31', '#if FLP_TEST_BLOCK_DESTRUCTIVE', 2),
    ],
    'raw_service.c': [
        (f'#if {RAW_RANGE}', '#if RAW_TEST_LIMIT_WRITE_LAST_BLOCK', 1),
        (f'#elif {RAW_RANGE}', '#elif RAW_TEST_LIMIT_WRITE_LAST_BLOCK', 1),
        (f'#if ({MODE} == 34 && RAW34_SUBTEST == 1) || ({MODE} == 35 && (XS35_SUBTEST <= 2 || XS35_SUBTEST >= 5))', '#if RAW_TEST_WRITE_INHIBITED', 1),
        (f'#if {MODE} == 28', '#if RAW_TEST_REJECT_WRITE_COMMAND', 1),
        (f'#if {MODE} == 31 && RAW31_SUBTEST <= 2', '#if RAW_TEST_BLOCK_DESTRUCTIVE', 2),
        ('#include "test/raw_test.h"', '#if Z80_BUILD_TEST\n#include "test/raw_test.h"\n#endif', 1),
    ],
    'test/raw_test.h': [('#include "z80_test_config.h"', '#include "z80_build_config.h"', 1)],
    'z80_pio_core0.c': [('#include "test/z80_test.h"', '#include "z80_test_hooks.h"', 1)],
}


def git_show(baseline, path):
    return subprocess.check_output(['git', 'show', f'{baseline}:{path}'], cwd=ROOT).decode('utf-8-sig')


def expected_source(baseline, path):
    tokens = tokenize(git_show(baseline, path))
    for old, new, count in RULES[path]:
        replace_checked(tokens, old, new, count)
    return tokens


def compare_source(baseline, path):
    expected = expected_source(baseline, path)
    actual = tokenize((ROOT / path).read_text(encoding='utf-8-sig'))
    if expected == actual:
        print(f'PASS: {path} ({len(actual)} tokens)')
        return True
    print(f'FAIL: {path}')
    # Limit diagnostic output, but never suppress the failure verdict.
    for i, line in enumerate(difflib.unified_diff(expected, actual, fromfile='expected', tofile=path, n=8)):
        if i >= 160:
            print('... diff truncated ...')
            break
        print(line.rstrip('\n'))
    return False


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--baseline', default='ccb3244')
    args = parser.parse_args()
    passed = 0
    for path in RULES:
        try:
            passed += compare_source(args.baseline, path)
        except (OSError, ValueError, subprocess.CalledProcessError) as exc:
            print(f'FAIL: {path}: {exc}')
    print(f'Files: {passed}/{len(RULES)} PASS')
    print('Overall: ' + ('PASS' if passed == len(RULES) else 'FAIL'))
    return int(passed != len(RULES))


if __name__ == '__main__':
    sys.exit(main())
