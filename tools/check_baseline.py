"""Offline stock-template snapshot check; does not run or attest builds."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import subprocess

PIN = '6772f104dd79aa068268abe07b79e10f2d6bede4'


def git(root, *args):
    # Avoid index refresh, external monitors, replacement objects and lazy fetches.
    env = dict(PATH=os.environ['PATH'], GIT_CONFIG_NOSYSTEM='1', GIT_CONFIG_GLOBAL=os.devnull,
               GIT_ALLOW_PROTOCOL='', GIT_NO_LAZY_FETCH='1', GIT_OPTIONAL_LOCKS='0')
    return subprocess.check_output(
        ['git', '--no-replace-objects', '-c', 'core.fsmonitor=false', *args],
        cwd=root, env=env, stderr=subprocess.PIPE, text=True, timeout=15)


def verify_files(root, tree, index):
    # Compare raw worktree bytes even for assume-unchanged files, without
    # invoking Git clean filters. This pin contains only ordinary files.
    tracked = set()
    expected = []
    for entry in tree.rstrip('\0').split('\0'):
        info, name = entry.split('\t', 1)
        mode, kind, oid = info.split()
        tracked.add(name)
        expected.append(f'{mode} {oid} 0\t{name}\0')
        path = regular(root, name)
        data = path.read_bytes()
        if name.endswith('.ps1'):  # upstream .gitattributes: text eol=crlf
            data = data.replace(b'\r\n', b'\n')
        digest = hashlib.sha1(f'blob {len(data)}\0'.encode() + data).hexdigest()
        if kind != 'blob' or digest != oid or bool(path.stat().st_mode & 0o100) != (mode == '100755'):
            raise ValueError(f'modified: {name}')
    if ''.join(expected) != index:
        raise ValueError('index differs from pinned tree')

    def visit(folder):
        for path in folder.iterdir():
            name = path.relative_to(root).as_posix()
            if name in {'.git', '.deps', 'build', 'dist', 'runtime/libc.prx'}:
                continue
            if not path.is_symlink() and path.is_dir():
                visit(path)
            elif name not in tracked:
                raise ValueError(f'untracked: {name}')
    visit(root)


def regular(root, name):
    path = root / name
    if path.resolve(strict=True) != path or not path.is_file():
        raise ValueError(f'not a regular local file: {name}')
    return path


def check_source(root):
    if not (root / '.git').exists() or git(root, 'rev-parse', '--show-toplevel').strip() != str(root):
        raise ValueError('expected a Git checkout root')
    head = git(root, 'rev-parse', '--verify', 'HEAD').strip()
    if head != PIN:
        raise ValueError(f'wrong checkout pin: {head}; expected {PIN}')
    verify_files(root, git(root, 'ls-tree', '-rz', PIN), git(root, 'ls-files', '-sz'))


def missing_tools(which=shutil.which):
    # Stock defaults (no .env or overrides). doctor accepts generic clang,
    # but tools/build.sh selects clang-18 for the target.
    tools = ('bash make ninja ccache python3 git wget unzip tar sha256sum clang clang++ '
             'clang-18 clang-format-18|clang-format clang-tidy-18|clang-tidy '
             'llvm-ar-18|llvm-ar|ar llvm-ranlib-18|llvm-ranlib|ranlib ld.lld-18|ld.lld')
    return [group for group in tools.split() if not any(which(n) for n in group.split('|'))]


RUNTIME = 'e6ff45d16adf687855cc3b33b0c8a4132b6504360b221e0a34c7e99fb3ba0036'
APP = 'dist/PPSA99999/'
COPIES = ('assets/banner.txt', 'sce_sys/param.json', 'sce_sys/icon0.png',
          'sce_sys/pic0.dds', 'sce_sys/pic1.dds', 'sce_sys/snd0.at9')


def inspect_file(root, name, expected=None):
    path = regular(root, name)
    with path.open('rb') as stream:
        header = stream.read(64)
        if not header:
            raise ValueError('empty file')
        if name == 'build/eboot.elf' and not (
            len(header) == 64 and header[:7] == b'\x7fELF\x02\x01\x01'
            and header[16:20] == b'\x10\xfe\x3e\x00'
        ):
            raise ValueError('expected FE10 x86-64 ELF')
        if name.endswith('/eboot.bin') and (len(header) < 64 or header[:4] != b'O\x15=\x1d'):
            raise ValueError('expected stock FSELF magic')
        digest = hashlib.sha256(header)
        for chunk in iter(lambda: stream.read(65536), b''):
            digest.update(chunk)
    if expected and digest.hexdigest() != expected:
        raise ValueError('digest mismatch: ' + digest.hexdigest())
    return digest.hexdigest()


def check_artifacts(root):
    files = {
        '.deps/native/zlib/zlib-1.3.2.tar.gz': 'bb329a0a2cd0274d05519d61c667c062e06990d72e125ee2dfa8de64f0119d16',
        '.deps/test/googletest/googletest-1.17.0.tar.gz': '65fab701d9829d38cb77c14acdc431d2108bfdbf8979e40eb8ae567edf10b27c',
        '.deps/native/ps5-payload-sdk.zip': '8cfbc7cd5811e719eb4f0c47eea668d3dc7b40bc8ab11c4a5031d40c23ec02da',
        'runtime/libc.prx': RUNTIME,
        'build/eboot.elf': None,
        APP + 'eboot.bin': None,
        APP + 'sce_module/libc.prx': RUNTIME,
        'dist/PPSA99999.zip': None,
    }
    files.update({APP + name: inspect_file(root, name) for name in COPIES})
    ok = True
    for name, expected in files.items():
        try:
            digest = inspect_file(root, name, expected)
            print('MATCH' if expected else 'OBSERVED', name, digest)
        except (OSError, ValueError) as error:
            print('FAIL', name, error.strerror if isinstance(error, OSError) else error)
            ok = False
    return ok


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('path', type=Path)
    root = parser.parse_args().path.resolve()
    try:
        check_source(root)
    except (ValueError, OSError, subprocess.SubprocessError) as error:
        print('FAIL checkout:', error)
        return 1
    print('PASS checkout:', PIN)
    missing = missing_tools()
    print('Missing default tools:', ', '.join(missing) or 'none')
    print('SHA-256 snapshot only; not build/test evidence, SDK extraction or FSELF integrity proof.')
    artifacts_ok = check_artifacts(root)
    return int(not artifacts_ok or bool(missing))


if __name__ == '__main__':
    raise SystemExit(main())
