#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""List members of a static library (.a) and the symbols each defines or needs.

Usage: ar_symbols.py <lib.a> [--member <name>] [--find <regex>] [--summary]

Written for libfm1_engine.a (PI32v2 ELF objects). Needs no third-party modules.
Only 32-bit little-endian ELF symbol tables are read.
"""
import re
import struct
import sys


def read_ar(path):
    data = open(path, 'rb').read()
    if data[:8] != b'!<arch>\n':
        raise SystemExit('not an ar archive')
    pos = 8
    members = []
    longnames = b''
    while pos + 60 <= len(data):
        hdr = data[pos:pos + 60]
        name = hdr[:16].decode('latin1').strip()
        size = int(hdr[48:58].decode('latin1').strip())
        body = data[pos + 60:pos + 60 + size]
        pos += 60 + size + (size & 1)
        if name == '//':
            longnames = body
            continue
        if name in ('/', '/SYM64/', '__.SYMDEF', '__.SYMDEF SORTED'):
            continue
        if name.startswith('/') and name[1:].isdigit():
            off = int(name[1:])
            end = longnames.index(b'\n', off)
            name = longnames[off:end].decode('latin1').rstrip('/')
        elif name.startswith('#1/'):
            n = int(name[3:])
            name = body[:n].decode('latin1').rstrip('\0')
            body = body[n:]
        else:
            name = name.rstrip('/')
        members.append((name, body))
    return members


def elf_symbols(obj):
    """Return list of (name, bind, type, section_index, size) for a 32-bit LE ELF."""
    if obj[:4] != b'\x7fELF' or obj[4] != 1 or obj[5] != 1:
        return None
    e_shoff, = struct.unpack_from('<I', obj, 0x20)
    e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHH', obj, 0x2E)
    sections = []
    for i in range(e_shnum):
        sh = struct.unpack_from('<10I', obj, e_shoff + i * e_shentsize)
        sections.append(sh)
    result = []
    for sh in sections:
        sh_name, sh_type, sh_flags, sh_addr, sh_off, sh_size, sh_link, sh_info, sh_align, sh_entsize = sh
        if sh_type != 2:  # SHT_SYMTAB
            continue
        strtab = sections[sh_link]
        stroff, strsize = strtab[4], strtab[5]
        strdata = obj[stroff:stroff + strsize]
        for k in range(sh_size // 16):
            st_name, st_value, st_size, st_info, st_other, st_shndx = struct.unpack_from('<IIIBBH', obj, sh_off + k * 16)
            if st_name == 0:
                continue
            name = strdata[st_name:strdata.index(b'\0', st_name)].decode('latin1')
            result.append((name, st_info >> 4, st_info & 15, st_shndx, st_size))
    return result


BIND = {0: 'LOCAL', 1: 'GLOBAL', 2: 'WEAK'}


def main():
    args = sys.argv[1:]
    if not args:
        raise SystemExit(__doc__)
    lib = args[0]
    only = None
    find = None
    summary = '--summary' in args
    if '--member' in args:
        only = args[args.index('--member') + 1]
    if '--find' in args:
        find = re.compile(args[args.index('--find') + 1], re.I)
    members = read_ar(lib)
    print(f'{len(members)} members')
    for name, body in members:
        if only and name != only:
            continue
        syms = elf_symbols(body)
        if syms is None:
            print(f'{name}: not a 32-bit LE ELF ({len(body)} bytes)')
            continue
        defined = [s for s in syms if s[3] != 0 and s[1] in (1, 2) and s[2] in (0, 1, 2)]
        undefined = [s for s in syms if s[3] == 0 and s[1] in (1, 2)]
        if find and not any(find.search(s[0]) for s in syms):
            continue
        if summary:
            print(f'{name}: {len(body)} bytes, {len(defined)} defined, {len(undefined)} undefined')
            continue
        print(f'== {name} ({len(body)} bytes)')
        for s in defined:
            if find and not find.search(s[0]):
                continue
            print(f'   def {BIND[s[1]]:6} {s[0]} size={s[4]}')
        for s in undefined:
            if find and not find.search(s[0]):
                continue
            print(f'   und {BIND[s[1]]:6} {s[0]}')


if __name__ == '__main__':
    main()
