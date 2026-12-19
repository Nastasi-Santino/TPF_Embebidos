#!/usr/bin/env python3
"""
seal_image.py - "Seals" the firmware image for the self-test (TPF G2, iteration 6).

Writes the length and the CRC-32 of the program into the `image_seal`
structure of post.c, inside the .axf (ELF) that the debugger flashes. At
start-up the firmware recomputes the CRC with the CRC module and compares.

    python seal_image.py TPF.axf              (the .axf of the Debug folder)
    python seal_image.py TPF.axf --check      (only says whether it is sealed and OK)
    python seal_image.py TPF.bin              (a binary, if you flash .bin files)

MCUXpresso: Properties > C/C++ Build > Settings > Build steps > Post-build steps,
add at the beginning (Python 3 must be in the PATH):
    python "${ProjDirPath}/tools/seal_image.py" "${BuildArtifactFileName}";

The CRC is the one of zlib (CRC-32, polynomial 0x04C11DB7, reflected), computed
over the flash from address 0 up to the end of the image, without the 16 bytes
of the seal itself. Gaps between sections count as 0xFF (erased flash).
No modules beyond the standard library.
"""
import struct
import sys
import zlib

MAGIC = struct.pack('<II', 0x4C414553, 0x32475054)     # "SEAL", "TPG2"
SEAL_SIZE = 16
FLASH_END = 0x100000


def parse_elf(data):
    if data[:4] != b'\x7fELF' or data[4] != 1 or data[5] != 1:
        raise ValueError('not a 32-bit little-endian ELF')
    e_phoff, e_shoff = struct.unpack_from('<II', data, 28)
    e_phentsize, e_phnum, e_shentsize, e_shnum, e_shstrndx = struct.unpack_from('<HHHHH', data, 42)

    segments = []                                        # (load address, file offset, size)
    for i in range(e_phnum):
        p_type, p_offset, p_vaddr, p_paddr, p_filesz = struct.unpack_from('<5I', data, e_phoff + i * e_phentsize)
        if p_type == 1 and p_filesz and p_paddr < FLASH_END:
            segments.append((p_paddr, p_offset, p_filesz))

    sections = []
    for i in range(e_shnum):
        sections.append(struct.unpack_from('<10I', data, e_shoff + i * e_shentsize))
    symtab = next((s for s in sections if s[1] == 2), None)
    if symtab is None:
        raise ValueError('the ELF has no symbol table')
    strtab = sections[symtab[6]]
    seal = None
    for k in range(symtab[5] // 16):
        st_name, st_value, st_size, st_info = struct.unpack_from('<IIIB', data, symtab[4] + 16 * k)
        name_off = strtab[4] + st_name
        name = data[name_off:data.index(b'\0', name_off)].decode('latin-1')
        if name == 'image_seal':
            seal = st_value
            break
    if seal is None:
        raise ValueError('symbol image_seal not found (is post.c in the project?)')
    return segments, seal


def flash_image(data, segments):
    end = max(addr + size for addr, _, size in segments)
    img = bytearray(b'\xff' * end)
    for addr, off, size in segments:
        img[addr:addr + size] = data[off:off + size]
    return img


def file_offset(segments, address):
    for addr, off, size in segments:
        if addr <= address < addr + size:
            return off + (address - addr)
    raise ValueError('address 0x%X is not in a flash segment' % address)


def seal_crc(img, seal, length):
    return zlib.crc32(bytes(img[:seal]) + bytes(img[seal + SEAL_SIZE:length])) & 0xFFFFFFFF


def process_elf(path, check_only):
    data = bytearray(open(path, 'rb').read())
    segments, seal = parse_elf(data)
    img = flash_image(data, segments)
    if img[seal:seal + 8] != MAGIC:
        raise ValueError('the seal at 0x%X does not have its magic number' % seal)
    length = len(img)
    crc = seal_crc(img, seal, length)
    old_len, old_crc = struct.unpack_from('<II', img, seal + 8)
    if check_only:
        ok = (old_len == length and old_crc == crc)
        print('%s: %s (image 0x%X bytes, CRC-32 0x%08X, seal: length 0x%X CRC 0x%08X)'
              % (path, 'SEALED OK' if ok else 'NOT SEALED / OUTDATED', length, crc, old_len, old_crc))
        return ok
    off = file_offset(segments, seal + 8)
    data[off:off + 8] = struct.pack('<II', length, crc)
    open(path, 'wb').write(data)
    print('%s: sealed, %d bytes, CRC-32 0x%08X (seal at 0x%X)' % (path, length, crc, seal))
    return True


def process_bin(path, check_only):
    data = bytearray(open(path, 'rb').read())
    pos = data.find(MAGIC)
    if pos < 0 or data.find(MAGIC, pos + 1) >= 0:
        raise ValueError('the seal magic number must appear exactly once in the binary')
    length = len(data)
    crc = seal_crc(data, pos, length)
    if check_only:
        old_len, old_crc = struct.unpack_from('<II', data, pos + 8)
        ok = (old_len == length and old_crc == crc)
        print('%s: %s' % (path, 'SEALED OK' if ok else 'NOT SEALED / OUTDATED'))
        return ok
    data[pos + 8:pos + 16] = struct.pack('<II', length, crc)
    open(path, 'wb').write(data)
    print('%s: sealed, %d bytes, CRC-32 0x%08X (generate the .bin with --gap-fill 0xff)' % (path, length, crc))
    return True


def main(argv):
    files = [a for a in argv if not a.startswith('--')]
    check_only = '--check' in argv
    if not files:
        print(__doc__)
        return 2
    ok = True
    for f in files:
        try:
            if f.lower().endswith('.bin'):
                ok = process_bin(f, check_only) and ok
            else:
                ok = process_elf(f, check_only) and ok
        except (OSError, ValueError) as e:
            print('%s: ERROR: %s' % (f, e))
            ok = False
    return 0 if ok else 1


if __name__ == '__main__':
    sys.exit(main(sys.argv[1:]))
