#!/usr/bin/env python3
"""Makes src/runtime/recompiled_out.cpp, the program of the game translated to C++, from
your own copy of the disc. Run it once, before build.ps1:

    python tools/generate.py "D:/Chocobo Racing (USA).bin"

It downloads ps1-recomp (https://github.com/PS1Recomp/ps1-recomp) at a fixed version,
compiles it with the same llvm-mingw as the port, translates SLUS_008.44 and adds the
changes of the port (hooks.txt). Everything it makes is git-ignored: do not publish it.

After changing recompiled_out.cpp by hand, --save-hooks brings hooks.txt up to date.
"""
import argparse
import glob
import hashlib
import os
import shutil
import subprocess
import sys

import hooks

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
WORK = os.path.join(ROOT, 'build', 'recomp')
OUTPUT = os.path.join(ROOT, 'src', 'runtime', 'recompiled_out.cpp')
HOOKS = os.path.join(ROOT, 'tools', 'hooks.txt')

RECOMP_URL = 'https://github.com/PS1Recomp/ps1-recomp.git'
RECOMP_COMMIT = '49c4a5164149a0b0eeaf1299f7cffa56d5ee1df1'
PROGRAM = 'SLUS_008.44'
PROGRAM_MD5 = 'dbddd86cda9d33ad59ac62955d1b7871'      # name + contents, as in src/launcher/disc_check.h
TRANSLATION_SHA256 = 'aefaacec93f5d81dd7e66e4758e277f0fe91431ef9e0d9ad519eb1031fc77b32'

SECTOR, DATA, SIZE = 2352, 24, 2048                     # MODE2/2352


def read_program(disc):
    with open(disc, 'rb') as file:
        def read(lba, length=SIZE):
            data = b''
            for i in range((length + SIZE - 1) // SIZE):
                file.seek((lba + i) * SECTOR + DATA)
                data += file.read(SIZE)
            return data[:length]

        def number(data, at):
            return int.from_bytes(data[at:at + 4], 'little')

        volume = read(16)
        if volume[:6] != b'\x01CD001':
            sys.exit('%s: not a PlayStation disc image (raw .bin, 2352 bytes per sector)' % disc)
        folder = read(number(volume, 158), number(volume, 166))
        at = folder.find((PROGRAM + ';1').encode())
        if at < 0:
            sys.exit('%s: %s is not there. The USA version of Chocobo Racing is needed.' % (disc, PROGRAM))
        entry = folder[at - 33:at]
        program = read(number(entry, 2), number(entry, 10))
    found = hashlib.md5(PROGRAM.encode() + program).hexdigest()
    if found != PROGRAM_MD5:
        sys.exit('%s: %s is not the original one\n  MD5 found:    %s\n  MD5 expected: %s' % (disc, PROGRAM, found, PROGRAM_MD5))
    return program


def find_compiler(hint):
    folders = [hint, os.path.join(hint, 'bin')] if hint else sorted(glob.glob(r'C:\llvm-mingw\*\bin'), reverse=True)
    for name in ('clang++', 'g++'):
        for folder in folders:
            found = shutil.which(name, path=folder)
            if found:
                return found
        found = None if hint else shutil.which(name)
        if found:
            return found
    sys.exit('llvm-mingw not found: use --toolchain <folder> or set LLVM_MINGW')


def run(*command, cwd=WORK):
    result = subprocess.run(command, cwd=cwd)
    if result.returncode:
        sys.exit('Failed: ' + ' '.join(command))


def build_recomp(compiler):
    """ps1Analyzer and ps1Recomp. Compiled here, without CMake: they are a few files."""
    source = os.path.join(WORK, 'ps1-recomp')
    if not os.path.isdir(os.path.join(source, '.git')):
        run('git', 'clone', '--quiet', '--no-checkout', RECOMP_URL, source)
    run('git', 'checkout', '--quiet', RECOMP_COMMIT, cwd=source)
    run('git', 'submodule', '--quiet', 'update', '--init', 'third_party/ELFIO', 'third_party/toml11', 'third_party/fmt', cwd=source)

    flags = ['-std=c++20', '-O1', '-w', '-DFMT_HEADER_ONLY']
    flags += ['-I' + os.path.join(source, *p.split('/')) for p in (
        'ps1Analyzer/include', 'ps1Analyzer/src', 'ps1Recomp/include', 'ps1Recomp/src',
        'third_party/ELFIO', 'third_party/toml11/include', 'third_party/fmt/include')]
    objects = {}
    for part in ('ps1Analyzer', 'ps1Recomp'):
        for file in sorted(glob.glob(os.path.join(source, part, 'src', '*.cpp'))):
            name = part + '_' + os.path.basename(file)[:-4]
            objects[name] = os.path.join(WORK, name + '.o')
            if not os.path.exists(objects[name]):
                print('  ' + part + '/' + os.path.basename(file), flush=True)
                run(compiler, *flags, '-c', file, '-o', objects[name])
    shared = [o for name, o in objects.items() if not name.endswith('_main')]
    tools = []
    for part in ('ps1Analyzer', 'ps1Recomp'):
        tools.append(os.path.join(WORK, part + '.exe'))
        run(compiler, '-static', objects[part + '_main'], *shared, '-o', tools[-1])
    return tools


def translate(program, tools, runner):
    """The output of ps1-recomp, before the changes of the port."""
    with open(os.path.join(WORK, PROGRAM), 'wb') as file:
        file.write(program)
    signatures = dict(os.environ, PS1RECOMP_DATA_DIR=os.path.join(WORK, 'ps1-recomp', 'ps1Analyzer', 'data'))
    with open(os.path.join(WORK, 'ps1-recomp.log'), 'w') as log:
        for command in ([tools[0], PROGRAM, 'config.toml'], [tools[1], 'config.toml', 'translation.cpp']):
            if subprocess.run(runner + command, cwd=WORK, env=signatures, stdout=log, stderr=log).returncode:
                sys.exit('ps1-recomp failed: see ' + log.name)
    with open(os.path.join(WORK, 'translation.cpp'), encoding='utf-8', newline='') as file:
        text = file.read().replace('\r\n', '\n')
    if hashlib.sha256(text.encode()).hexdigest() != TRANSLATION_SHA256:
        sys.exit('ps1-recomp gave a translation different from the expected one: the hooks do not fit it')
    return hooks.lines_of(text)


def main():
    parser = argparse.ArgumentParser(description='Translates the program of your own Chocobo Racing disc (USA, SLUS-008.44).')
    parser.add_argument('disc', help='the .bin file')
    parser.add_argument('--toolchain', default=os.environ.get('LLVM_MINGW'), help='llvm-mingw folder (default: as build.ps1)')
    parser.add_argument('--runner', default='', help='program that starts the tools, such as wine')
    parser.add_argument('--save-hooks', action='store_true', help='write hooks.txt from recompiled_out.cpp, instead of the opposite')
    options = parser.parse_args()

    program = read_program(options.disc)
    print('Disc: OK')
    os.makedirs(WORK, exist_ok=True)
    print('Compiling ps1-recomp...', flush=True)
    lines = translate(program, build_recomp(find_compiler(options.toolchain)), options.runner.split())

    if options.save_hooks:
        with open(OUTPUT, encoding='utf-8', newline='') as file:
            edited = file.read().replace('\r\n', '\n').split('\n')
        found = hooks.make(lines, edited)
        if hooks.apply(lines, found) != edited:
            sys.exit('The hooks do not give recompiled_out.cpp back: hooks.txt was not changed')
        hooks.write(HOOKS, ['Changes of the port to the code that ps1-recomp generates.',
                            'Written by generate.py --save-hooks; the format is described in hooks.py.'], found)
        print('Written: %s (%d places)' % (HOOKS, len(found)))
        return
    with open(OUTPUT, 'w', encoding='utf-8', newline='\n') as file:
        file.write('\n'.join(hooks.apply(lines, hooks.read(HOOKS))))
    print('Written: ' + OUTPUT)


if __name__ == '__main__':
    main()
