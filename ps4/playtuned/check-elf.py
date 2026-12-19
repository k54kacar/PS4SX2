#!/usr/bin/env python3
# (AI-assisted) Check a PlayTuned record build (ps4/playtuned/README.md): LLVM's per-function
# profile records (__llvm_prf_data) and counters must lie inside the file image of the OELF's
# data segment. create-fself ends that image at the end of .data; whatever lies past it is loaded
# as zeros on the console, and the recorded counts then cannot be matched to functions (PKG-28).
#   check-elf.py <vm_boot ELF> <vm_boot.oelf>
import struct
import sys

PT_LOAD, SHT_SYMTAB = 1, 2


def program_headers(data):
    phoff, = struct.unpack_from('<Q', data, 0x20)
    phentsize, phnum = struct.unpack_from('<HH', data, 0x36)
    for i in range(phnum):
        yield struct.unpack_from('<IIQQQQQQ', data, phoff + i * phentsize)


def symbols(data, wanted):
    shoff, = struct.unpack_from('<Q', data, 0x28)
    shentsize, shnum = struct.unpack_from('<HH', data, 0x3a)
    sections = [struct.unpack_from('<IIQQQQIIQQ', data, shoff + i * shentsize) for i in range(shnum)]
    found = {}
    for sh in sections:
        if sh[1] != SHT_SYMTAB:
            continue
        strtab = sections[sh[6]]
        for off in range(sh[4], sh[4] + sh[5], 24):
            st_name, _info, _other, _shndx, st_value, _size = struct.unpack_from('<IBBHQQ', data, off)
            name = data[strtab[4] + st_name:data.index(b'\0', strtab[4] + st_name)].decode(errors='replace')
            if name in wanted:
                found[name] = st_value
    return found


def main(elf_path, oelf_path):
    elf = open(elf_path, 'rb').read()
    oelf = open(oelf_path, 'rb').read()
    names = [f'__{edge}___llvm_prf_{kind}' for kind in ('data', 'cnts') for edge in ('start', 'stop')]
    syms = symbols(elf, set(names))
    missing = [n for n in names if n not in syms]
    if missing:
        sys.exit(f'PlayTuned: symbols missing from {elf_path}: {", ".join(missing)}')
    ok = True
    for kind in ('data', 'cnts'):
        lo, hi = syms[f'__start___llvm_prf_{kind}'], syms[f'__stop___llvm_prf_{kind}']
        load = next((p for p in program_headers(oelf) if p[0] == PT_LOAD and p[3] <= lo < p[3] + p[6]), None)
        inside = load is not None and hi <= load[3] + load[5]
        line = f'__llvm_prf_{kind}: {lo:#x}..{hi:#x} ({hi - lo} bytes) '
        if load is None:
            line += 'in no PT_LOAD of the OELF'
        else:
            line += f'{"inside" if inside else "OUTSIDE"} the OELF segment file image (va {load[3]:#x}, filesz {load[5]:#x})'
        print(line)
        ok = ok and inside and hi > lo
        if inside and kind == 'data':
            start = load[2] + (lo - load[3])
            if not any(oelf[start:start + (hi - lo)]):
                print('__llvm_prf_data: all zeros in the OELF')
                ok = False
    if not ok:
        sys.exit('PlayTuned: the profile records would not load on the console')
    print('PlayTuned: profile records and counters are inside the loaded file image')


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
