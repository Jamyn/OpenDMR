"""The symbols of an ELF file (the firmware's src/build/opendmr.elf), read here: no toolchain needed, so the debug tools
give addresses by name on Windows, macOS and Linux alike.

    import elf
    address = elf.symbols('src/build/opendmr.elf')['nxdn_tap']

What `nm` lists with an address: the defined symbols, not sections, file names or mapping symbols ($d). A name
defined more than once is the global one if there is one; a name only defined as statics in several files is left out
(ambiguous()) rather than one of them picked. Every static can also be named with its file: 'framebuffer.c:palette'.
"""
import struct

SHT_SYMTAB = 2
STT_SECTION, STT_FILE = 3, 4
STB_GLOBAL = 1


def symbols(path):
    """{name: address} of the ELF file at path (32 or 64 bit, either byte order)"""
    return table(path)[0]


def ambiguous(path):
    """the names only defined as statics, in more than one place: left out of symbols()"""
    return table(path)[1]


def table(path):
    """({name: address}, {names left out}): see symbols() and ambiguous()"""
    found, unclear, _sizes = read(path)
    return found, unclear


def read(path):
    """({name: address}, {names left out}, {name: size in bytes, as nm -S gives it})"""
    with open(path, 'rb') as f:
        data = f.read()
    if data[:4] != b'\x7fELF' or data[4] not in (1, 2) or data[5] not in (1, 2):
        raise ValueError('%s is not an ELF file' % path)
    wide, end = data[4] == 2, '<' if data[5] == 1 else '>'
    if wide:
        shoff, = struct.unpack_from(end + 'Q', data, 0x28)
        shentsize, shnum = struct.unpack_from(end + 'HH', data, 0x3A)
        section, entry, entry_size = end + 'IIQQQQIIQQ', end + 'IBBHQQ', 24
    else:
        shoff, = struct.unpack_from(end + 'I', data, 0x20)
        shentsize, shnum = struct.unpack_from(end + 'HH', data, 0x2E)
        section, entry, entry_size = end + 'IIIIIIIIII', end + 'IIIBBH', 16
    sections = [struct.unpack_from(section, data, shoff + i * shentsize) for i in range(shnum)]
    defined = {}  # name: [(is_global, address, size)]
    for s in sections:
        current = None  # the file the statics that follow come from (its STT_FILE entry)
        if s[1] != SHT_SYMTAB:
            continue
        strings = sections[s[6]]  # sh_link: the string table of the names
        for at in range(s[4], s[4] + s[5], entry_size):
            if wide:
                name, info, _other, shndx, value, size = struct.unpack_from(entry, data, at)
            else:
                name, value, size, info, _other, shndx = struct.unpack_from(entry, data, at)
            start = strings[4] + name
            text = data[start:data.index(b'\0', start)].decode('ascii', 'replace')
            if (info & 0xF) == STT_FILE:
                current = text.replace('\\', '/').rsplit('/', 1)[-1]
                continue
            if shndx == 0 or name == 0 or (info & 0xF) == STT_SECTION or text.startswith('$'):
                continue
            is_global = (info >> 4) == STB_GLOBAL
            defined.setdefault(text, []).append((is_global, value, size))
            if not is_global and current:
                defined.setdefault('%s:%s' % (current, text), []).append((False, value, size))
    found, unclear, sizes = {}, set(), {}
    for text, places in defined.items():
        globals_ = [place for place in places if place[0]]
        if len({value for _, value, _ in globals_}) == 1:
            chosen = globals_
        elif len({value for _, value, _ in places}) == 1:
            chosen = places
        else:
            unclear.add(text)
            continue
        found[text] = chosen[0][1]
        sizes[text] = max(size for _, _, size in chosen)
    return found, unclear, sizes
