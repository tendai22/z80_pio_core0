"""Build selected regression configurations without flashing hardware."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
import time
from datetime import datetime

from test_config_common import ROOT, test_matrix, configure_header, get_compiler

MODE = 'Z80_TEST_8_3_MODE'


def select_cases(suite):
    cases = list(test_matrix())
    if len(cases) != 59:
        raise ValueError('Unexpected matrix size; review the test suite')
    if suite == 'all':
        return cases
    selected = []
    for c in cases:
        m = c[MODE]
        if (m in (0, 1, 5, 9, 24, 26, 28, 29, 31)
                or (m == 34 and c['RAW34_SUBTEST'] in (1, 3, 4))
                or (m == 35 and (c['XS35_SUBTEST'] == 1 or
                    (c['XS35_SUBTEST'] == 6 and c['M356_DOUBLE_FAULT'] == 1)))):
            selected.append(c)
    if len(selected) != 17:
        raise ValueError('Unexpected RP-6 suite size')
    return selected


def cache_values(path):
    values = {}
    for line in path.read_text(encoding='utf-8-sig').splitlines():
        if line.startswith(('#', '//')) or '=' not in line:
            continue
        key, value = line.split('=', 1)
        if ':' in key:
            values[key.split(':', 1)[0]] = value
    return values


def digest(data):
    return hashlib.sha256(data).hexdigest()


def atomic_write(path, data):
    # Replace only after a complete write; preserve the recovery backup.
    fd, name = tempfile.mkstemp(dir=path.parent, prefix=path.name + '.')
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(data)
            f.flush()
            os.fsync(f.fileno())
        os.replace(name, path)
    finally:
        if os.path.exists(name):
            os.unlink(name)


def run(command, log):
    with log.open('w', encoding='utf-8') as f:
        f.write(json.dumps(command, ensure_ascii=False) + '\n')
        f.flush()
        # Wait for the child to exit before the next header replacement.
        return subprocess.run(command, cwd=ROOT, stdout=f,
                              stderr=subprocess.STDOUT).returncode


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--suite', choices=('rp6', 'all'), default='rp6')
    p.add_argument('--cache', type=Path, default=ROOT/'build'/'CMakeCache.txt')
    p.add_argument('--jobs', type=int, default=4)
    p.add_argument('--list', action='store_true', help='List cases without building')
    a = p.parse_args()
    cases = select_cases(a.suite)
    for i, c in enumerate(cases, 1):
        print(f'[{i:02d}] ' + ' '.join(f'{k}={v}' for k,v in c.items()))
    if a.list:
        return 0
    if a.jobs < 1:
        p.error('--jobs must be positive')
    cache = cache_values(a.cache)
    compiler = get_compiler(a.cache)
    # Reuse the exact CMake executable from the known-good build.
    # VSCode may supply a private PATH that ordinary PowerShell lacks.
    cmake_path = cache.get('CMAKE_COMMAND')
    if not cmake_path:
        raise RuntimeError('CMAKE_COMMAND not found in reference cache')
    cmake_file = Path(cmake_path)
    if not cmake_file.is_absolute() or not cmake_file.is_file():
        raise RuntimeError(f'Invalid CMAKE_COMMAND: {cmake_path}')
    cmake = str(cmake_file)
    print(f'CMake: {cmake}', flush=True)
    keys = ('CMAKE_BUILD_TYPE', 'CMAKE_MAKE_PROGRAM', 'PICO_BOARD',
            'PICO_SDK_PATH', 'PICO_TOOLCHAIN_PATH')
    for key in (*keys, 'CMAKE_GENERATOR'):
        if not cache.get(key):
            raise RuntimeError(f'Missing cache value: {key}')
    if cache['CMAKE_GENERATOR'] != 'Ninja':
        raise RuntimeError('Expected Ninja generator')
    header = ROOT/'test'/'z80_test_config.h'
    parent = ROOT/'build_validation'
    parent.mkdir(exist_ok=True)
    work = Path(tempfile.mkdtemp(prefix=datetime.now().strftime('%Y%m%d_%H%M%S_'), dir=parent))
    lock = parent/'active.lock'
    # Exclusive lock also survives a forced termination. Never overwrite it.
    with lock.open('x', encoding='utf-8') as f:
        f.write(str(work) + '\n')
    original = None
    restored = False
    results = []
    error = None
    try:
        original = header.read_bytes()
        backup = work/'z80_test_config.original.h'
        backup.write_bytes(original)
        if backup.read_bytes() != original:
            raise RuntimeError('Backup verification failed')
        (work/'original.sha256').write_text(digest(original)+'\n', encoding='ascii')
        source = original.decode('utf-8-sig').replace('\r\n','\n')
        # Validate all requested substitutions before touching the live header.
        configs = [configure_header(source, c).encode('utf-8') for c in cases]
        build = work/'build'
        cmd = [cmake, '-S', str(ROOT), '-B', str(build), '-G', 'Ninja']
        cmd += [f'-D{k}={cache[k]}' for k in keys]
        for k in ('PICO_COMPILER', 'PICO_PLATFORM', 'picotool_DIR', 'PICO_USB_BACKGROUND_TASK'):
            if cache.get(k) and not cache[k].endswith('-NOTFOUND'):
                cmd.append(f'-D{k}={cache[k]}')
        # RP-6 hardcodes this definition; RP-8 will use the CMake option.
        if 'Z80_BUILD_TEST' in cache or 'option(Z80_BUILD_TEST' in (ROOT/'CMakeLists.txt').read_text(encoding='utf-8-sig'):
            cmd.append('-DZ80_BUILD_TEST=ON')
        cmd.append('-DCMAKE_EXPORT_COMPILE_COMMANDS=ON')
        print(f'Run directory: {work}', flush=True)
        print(f'Original SHA256: {digest(original)}', flush=True)
        if run(cmd, work/'configure.log'):
            raise RuntimeError('Configure failed; see configure.log')
        if not get_compiler(build/'CMakeCache.txt').samefile(compiler):
            raise RuntimeError('Configured compiler differs from reference')
        commands = json.loads((build/'compile_commands.json').read_text(encoding='utf-8'))
        core = [x for x in commands if Path(x['file']).name == 'z80_pio_core0.c']
        if len(core) != 1 or '-DZ80_BUILD_TEST=1' not in core[0].get('command', ' '.join(core[0].get('arguments', []))).split():
            raise RuntimeError('Test build definition not verified')
        for i, (c, data) in enumerate(zip(cases, configs), 1):
            label = ' '.join(f'{k}={v}' for k,v in c.items())
            log = work/f'{i:02d}_mode{c[MODE]:02d}.log'
            atomic_write(header, data)
            start = time.monotonic()
            # Clean each case to prevent stale objects masking build failures.
            rc = run([cmake, '--build', str(build), '--clean-first', '--parallel', str(a.jobs)], log)
            result = dict(config=c, returncode=rc, seconds=round(time.monotonic()-start, 2), log=log.name)
            results.append(result)
            print(f'[{i:02d}] {"PASS" if rc == 0 else "FAIL"}: {label} ({result["seconds"]} s)', flush=True)
            (work/'results.json').write_text(json.dumps(results, indent=2), encoding='utf-8')
    except (Exception, KeyboardInterrupt) as exc:
        error = f'{type(exc).__name__}: {exc}'
        print(error, flush=True)
    finally:
        try:
            if original is not None and header.read_bytes() != original:
                atomic_write(header, original)
            restored = original is None or header.read_bytes() == original
            if restored:
                lock.unlink()
        except Exception as exc:
            print(f'RESTORE FAILED: {exc}; backup: {work}', flush=True)
    passed = sum(r['returncode'] == 0 for r in results)
    success = passed == len(cases) and restored and error is None
    summary = (f'Test cases: {len(cases)}\nPassed: {passed}\n'
               f'Failed: {len(results)-passed}\nNot run: {len(cases)-len(results)}\n'
               f'Original header: {"UNCHANGED" if restored else "RESTORE FAILED"}\n'
               f'Overall: {"PASS" if success else "FAIL"}\n')
    print(summary, end='')
    (work/'summary.txt').write_text(summary + (error+'\n' if error else ''), encoding='utf-8')
    return 0 if success else 1


if __name__ == '__main__':
    raise SystemExit(main())
