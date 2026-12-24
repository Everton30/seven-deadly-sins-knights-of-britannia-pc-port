"""Link the eboot with the game's bundled system modules into one probe image.

Successor of link_libc.py for several modules (default: libc.prx, then
libSceFios2.prx). Every module is placed after the previous one; imports of
all modules share one import table, so the C runtime can override any
function (host contracts first) and otherwise binds the native export.

Exports are matched by (NID, library identity, module identity). Imports of
libSceLibcInternal are served by libc.prx's same-NID exports: the internal
library is not shipped with the game and exposes the same functions.
Output: out/boot-linked.bin (format G3PROBE5) and out/link.json.

Format G3PROBE6 (version=6) adds what a game that loads modules itself needs
(Knights of Britannia: Mono opens its plugins with sceKernelLoadStartModule):
per module its path in the game folder, whether it starts on demand (lazy), the
modules it imports from (started first) and its unwind tables, the eboot's
unwind tables, and every export with its NID for sceKernelDlsym. A module name
with a "/" is a path in the game folder; a bare name is in sce_module/.
"""
import collections
import hashlib
import json
from pathlib import Path
import re
import struct
from prepare import parse_self, read_self, span, unpack
from link_libc import encode_id

DEFAULT_MODULES = ('libc.prx', 'libSceFios2.prx')


def canonical(identity, fallback=None):
    """NID#library for an import identity (NID, (library, version), module)."""
    return f'{identity[0]}#{identity[1][0]}' if identity else fallback


def module(path):
    source = read_self(path)
    elf, header, ph, _, missing = parse_self(source)
    dp = next(p for p in ph if p['type'] == 2)
    dynamic = []
    for pos in range(dp['offset'], dp['offset'] + dp['filesz'], 16):
        tag, value = unpack('<QQ', elf, pos)
        if not tag:
            break
        dynamic.append((tag, value))
    tags = dict(dynamic)
    lp = next(p for p in ph if p['type'] == 0x61000000)
    blob = span(elf, lp['offset'], lp['filesz'])
    strings = span(blob, tags[0x61000035], tags[0x61000037])

    def string(offset):
        span(strings, offset, 1)
        return strings[offset:strings.index(0, offset)].decode('ascii')
    libraries, modules = {}, {}
    for tag, value in dynamic:
        if tag in (0x61000013, 0x61000015, 0x6100000d, 0x6100000f):
            table = libraries if tag in (0x61000013, 0x61000015) else modules
            key = encode_id(value >> 48)
            identity = (string(value & 0xffffffff), (value >> 32) & 65535)
            if key in table and table[key] != identity:
                raise ValueError('conflicting module/library IDs')
            table[key] = identity

    def identity(name):
        parts = name.split('#')
        if len(parts) != 3:
            return None  # plain names such as module_start are not linkable
        n, lib, mod = parts
        return (n, libraries[lib], modules[mod])
    symbols = []
    table = span(blob, tags[0x61000039], tags[0x6100003f])
    for pos in range(0, len(table), 24):
        n, info, other, section, value, size = unpack('<IBBHQQ', table, pos)
        name = string(n)
        symbols.append(dict(name=name, type=info & 15, binding=info >> 4, section=section,
                            value=value, size=size, identity=identity(name) if name else None))
    relocations = []
    for ot, st in ((0x61000029, 0x6100002d), (0x6100002f, 0x61000031)):
        table = span(blob, tags[ot], tags[st])
        for pos in range(0, len(table), 24):
            target, info, addend = unpack('<QQq', table, pos)
            relocations.append((target, info & 0xffffffff, info >> 32, addend))
    return dict(elf=elf, header=header, ph=ph, tags=tags, symbols=symbols, relocs=relocations,
                identity=identity, libraries=libraries, modules=modules,
                sha256=hashlib.sha256(source).hexdigest(), missing=missing)


def local_tls(symbol, addend, has_tls):
    """A DTPMOD64 relocation this linker can resolve: the module's own TLS block (unnamed
    STT_TLS symbol, no addend). The libc.prx of older SDKs (inFAMOUS base 1.00) also points at
    other modules' thread-local symbols, which needs the console's dynamic linker."""
    return not symbol['name'] and symbol['type'] == 3 and not addend and has_tls


def external_tls_relocations(m):
    """How many TLS relocations of module m are not local_tls (0 = linkable)."""
    has_tls = any(p['type'] == 7 for p in m['ph'])
    return sum(1 for _, kind, symid, addend in m['relocs']
               if kind == 16 and not local_tls(m['symbols'][symid], addend, has_tls))


class ExternalTlsError(ValueError):
    """The module is from an SDK this linker does not support (see local_tls)."""


# `mov r64, fs:[0]` for any register: 64, REX.W (48/4c), 8b, ModRM mod=00 rm=100 (SIB), SIB 25, disp32 0.
FS_LOAD_ANY = re.compile(rb'\x64[\x48\x4c]\x8b[\x04\x0c\x14\x1c\x24\x2c\x34\x3c]\x25\x00\x00\x00\x00')


def patch_fs_loads(image, ph, base):
    """Rewrite initial-exec `mov reg, fs:[0]` to GS: glibc owns FS on Linux. Games load the
    thread pointer into any register (inFAMOUS uses rcx/rbx/r14/... besides rax)."""
    patched = 0
    for p in ph:
        if p['type'] != 1 or not p['flags'] & 1:
            continue
        start, end = base + p['vaddr'], base + p['vaddr'] + p['filesz']
        for match in FS_LOAD_ANY.finditer(image, start, end):
            image[match.start()] = 0x65
            patched += 1
    return patched


def module_path(game, filename):
    return game / filename if '/' in filename else game / 'sce_module' / filename


def eh_frame_info(image, base, ph, modsize):
    """(eh_frame_hdr, eh_frame, eh_frame size) as image offsets, (0, 0, 0) without PT_GNU_EH_FRAME."""
    hdr = next((p for p in ph if p['type'] == 0x6474e550), None)
    if not hdr or hdr['memsz'] < 8:
        return (0, 0, 0)
    at = base + hdr['vaddr']
    if image[at] != 1:
        return (at, 0, 0)
    encoding = image[at + 1]
    kind, application = encoding & 0x0f, encoding & 0x70
    pointer = at + 4
    fmt = {0x0b: '<i', 0x03: '<I', 0x0c: '<q', 0x04: '<Q', 0x00: '<Q'}.get(kind)
    if not fmt:
        return (at, 0, 0)
    value = struct.unpack_from(fmt, image, pointer)[0]
    if application == 0x10:      # pcrel
        frame = pointer + value
    elif application == 0x30:    # datarel: from the header
        frame = at + value
    elif application == 0x00:    # absptr: a module address, before relocation
        frame = base + value
    else:
        return (at, 0, 0)
    size = at - frame if frame < at else base + modsize - at
    return (at, frame, size)


def link(game, out, module_names=DEFAULT_MODULES, lazy=(), version=5):
    main = module(game / 'eboot.bin')
    raw = (out / 'boot.bin').read_bytes()
    magic, size, entry, ns, nr, ni, flags = unpack('<8s6Q', raw, 0)
    if magic != b'G3PROBE2':
        raise ValueError('linker expects freshly prepared G3PROBE2')
    pos = 56
    segments = [unpack('<3Q', raw, pos + i * 24) for i in range(ns)]
    pos += ns * 24
    names = [span(raw, pos + i * 128, 128).split(b'\0', 1)[0].decode() for i in range(ni)]
    pos += ni * 128
    relocs = [unpack('<QQqq', raw, pos + i * 32) for i in range(nr)]
    pos += nr * 32
    image = bytearray(span(raw, pos, size))
    if pos + size != len(raw):
        raise ValueError('unexpected boot trailer')

    identities = {main['identity'](name): i for i, name in enumerate(names)}
    # Host tables key imports as NID#library: the eboot's own letters (#c#C) differ per game.
    names = [canonical(main['identity'](name), name) for name in names]

    def imported(symbol):
        key = symbol['identity']
        if key not in identities:
            identities[key] = len(names)
            names.append(canonical(key))
        return identities[key]

    exports, by_nid = {}, collections.defaultdict(list)
    table = []
    base = (size + 65535) & ~65535
    fs_patched = patch_fs_loads(image, main['ph'], 0)
    tls_module = 2
    registry = {filename: i + 1 for i, filename in enumerate(module_names)}
    used_imports = collections.defaultdict(set)  # module -> import indexes its relocations use
    for filename in lazy:
        if filename not in registry:
            raise ValueError(f'lazy module {filename} is not linked')
    for filename in module_names:
        m = module(module_path(game, filename))
        loads = [p for p in m['ph'] if p['type'] in (1, 0x61000010)]
        modsize = max(p['vaddr'] + p['memsz'] for p in loads)
        if base + modsize > 512 * 1024 * 1024:
            raise ValueError('linked image exceeds probe limit')
        image.extend(bytes(base + modsize - len(image)))

        def mapped(address, length=8, loads=loads):
            return any(p['vaddr'] <= address and address + length <= p['vaddr'] + p['memsz'] for p in loads)
        for p in loads:
            if p['filesz'] > p['memsz']:
                raise ValueError(f'{filename}: invalid segment size')
            image[base + p['vaddr']:base + p['vaddr'] + p['filesz']] = span(m['elf'], p['offset'], p['filesz'])
            segments.append((base + p['vaddr'], p['memsz'], p['flags']))
        tls = next((p for p in m['ph'] if p['type'] == 7), None)
        if tls and not tls['memsz'] and not any(kind == 16 for _, kind, _, _ in m['relocs']):
            tls = None  # an empty PT_TLS (Unity's plugins) needs no module id: ids 2..7 are few
        module_id = 0
        if tls:
            if tls['filesz'] > tls['memsz'] or not mapped(tls['vaddr'], tls['memsz']):
                raise ValueError(f'{filename}: unsupported TLS layout')
            module_id = tls_module
            tls_module += 1
        tls_relocations = 0
        for target, kind, symid, addend in m['relocs']:
            if not mapped(target):
                raise ValueError(f'{filename}: relocation outside image {target:#x}')
            target += base
            if kind == 8:
                relocs.append((target, 0, base + addend, 0))
            elif kind == 16:
                if not local_tls(m['symbols'][symid], addend, bool(module_id)):
                    raise ExternalTlsError(f'{filename}: unsupported external TLS relocation '
                                           f'(module from an older SDK: use the one from the game update)')
                struct.pack_into('<Q', image, target, module_id)
                tls_relocations += 1
            elif kind in (1, 6, 7):
                symbol = m['symbols'][symid]
                if symbol['section']:
                    if symbol['section'] == 0xfff1:
                        struct.pack_into('<Q', image, target, symbol['value'] + addend)
                    else:
                        relocs.append((target, 0, base + symbol['value'] + addend, 0))
                elif not symbol['identity'] and symbol['binding'] == 2:
                    struct.pack_into('<Q', image, target, 0)  # weak undefined (module_start/stop)
                else:
                    rk = 2 if symbol['type'] == 1 else 1
                    if (rk == 1 and addend) or not 0 <= addend < 4096:
                        raise ValueError(f'{filename}: unsupported import addend')
                    index = imported(symbol)
                    used_imports[filename].add(index)
                    relocs.append((target, rk, index, addend))
            else:
                raise ValueError(f'{filename}: unsupported relocation type {kind}')
        count = 0
        for s in m['symbols']:
            if s['section'] and s['binding'] in (1, 2) and s['identity'] and s['type'] in (1, 2):
                if not mapped(s['value'], max(1, s['size'])):
                    raise ValueError(f'{filename}: export outside load segments')
                if s['identity'] in exports:
                    raise ValueError(f'{filename}: ambiguous export')
                entry_value = (base + s['value'], 2 if s['type'] == 1 else 1, filename)
                exports[s['identity']] = entry_value
                by_nid[(s['identity'][0], s['identity'][1][0])].append(entry_value)
                count += 1
        fs_patched += patch_fs_loads(image, m['ph'], base)
        hdr, frame, frame_size = eh_frame_info(image, base, m['ph'], modsize)
        first = next((p for p in m['ph'] if p['type'] == 1), loads[0])
        table.append(dict(file=filename, base=base, size=modsize, init=base + m['tags'].get(12, 0),
                          tls_address=base + tls['vaddr'] if tls else 0, tls_memsz=tls['memsz'] if tls else 0,
                          tls_filesz=tls['filesz'] if tls else 0, tls_module=module_id,
                          tls_relocations=tls_relocations, exports=count, sha256=m['sha256'],
                          fini=base + m['tags'][13] if 13 in m['tags'] else 0, lazy=int(filename in lazy),
                          eh_frame_hdr=hdr, eh_frame=frame, eh_frame_size=frame_size,
                          seg0=base + first['vaddr'], seg0_size=first['memsz']))
        base = (base + modsize + 65535) & ~65535

    bindings, unresolved = [], []
    bound_by = {}  # import index -> module that exports it
    for identity, index in identities.items():
        found = exports.get(identity)
        if not found and identity and identity[1][0] == 'libSceLibcInternal':
            candidates = by_nid.get((identity[0], 'libc'), [])
            found = candidates[0] if len(candidates) == 1 else None
        if not found and identity:
            # tlg: system modules from the console firmware (libSceNgs2.sprx) export newer library
            # versions than the game imports; same NID and library name is the same function.
            candidates = by_nid.get((identity[0], identity[1][0]), [])
            found = candidates[0] if len(candidates) == 1 else None
        if found:
            bindings.append((index, found[0], found[1]))
            bound_by[index] = found[2]
        else:
            unresolved.append(names[index])

    main_tls = next((p for p in main['ph'] if p['type'] == 7), None)
    main_tls_values = (main_tls['vaddr'], main_tls['filesz'], main_tls['memsz'], main_tls['align']) if main_tls else (0, 0, 0, 0)
    if main_tls and (main_tls['filesz'] > main_tls['memsz'] or main_tls['memsz'] > 1024 * 1024
                     or main_tls['vaddr'] + main_tls['filesz'] > size):
        raise ValueError('unsupported eboot TLS layout')
    procparam = next(p for p in main['ph'] if p['type'] == 0x61000001)
    for t in table:
        deps = {bound_by[i] for i in used_imports[t['file']] if i in bound_by} - {t['file']}
        t['deps'] = sorted(deps, key=registry.get)
        t['deps_mask'] = sum(1 << registry[d] for d in deps)
    eboot_first = next(p for p in main['ph'] if p['type'] == 1)
    eboot_info = (size,) + eh_frame_info(image, 0, main['ph'], size) + (eboot_first['vaddr'], eboot_first['memsz'])
    module_exports = sorted((address, registry[filename], kind, identity[0])
                            for identity, (address, kind, filename) in exports.items())
    if version not in (5, 6):
        raise ValueError('format version is 5 or 6')
    with (out / 'boot-linked.bin').open('wb') as f:
        f.write(struct.pack('<8s6Q', b'G3PROBE6' if version == 6 else b'G3PROBE5', len(image), entry, len(segments),
                            len(relocs), len(names), flags))
        f.write(struct.pack('<Q', procparam['vaddr']))
        f.write(struct.pack('<4Q', *main_tls_values))
        if version == 6:
            f.write(struct.pack('<6Q', *eboot_info))
        f.write(struct.pack('<Q', len(table)))
        for t in table:
            f.write(struct.pack('<7Q', t['base'], t['size'], t['init'], t['tls_address'], t['tls_memsz'],
                                t['tls_filesz'], t['tls_module']))
            if version == 6:
                name = t['file'].encode()
                if len(name) >= 64:
                    raise ValueError(f"module path too long: {t['file']}")
                f.write(struct.pack('<8Q', t['fini'], t['lazy'], t['deps_mask'], t['eh_frame_hdr'], t['eh_frame'],
                                    t['eh_frame_size'], t['seg0'], t['seg0_size']))
                f.write(name.ljust(64, b'\0'))
        f.write(struct.pack('<Q', len(bindings)))
        for binding in bindings:
            f.write(struct.pack('<3Q', *binding))
        if version == 6:
            f.write(struct.pack('<Q', len(module_exports)))
            for address, index, kind, nid in module_exports:
                f.write(struct.pack('<QII', address, index, kind))
                f.write(nid.encode('ascii').ljust(16, b'\0'))
        for segment in segments:
            f.write(struct.pack('<3Q', *segment))
        for name in names:
            if len(name.encode()) >= 128:
                raise ValueError('name too long')
            f.write(name.encode().ljust(128, b'\0'))
        for relocation in relocs:
            f.write(struct.pack('<QQqq', *relocation))
        f.write(image)
    hexed = ('base', 'init', 'tls_address', 'fini', 'eh_frame_hdr', 'eh_frame', 'seg0', 'deps_mask')
    report = dict(format=f'G3PROBE{version}',
                  modules=[{k: (hex(v) if k in hexed else v) for k, v in t.items()} for t in table],
                  eboot=dict(zip(('size', 'eh_frame_hdr', 'eh_frame', 'eh_frame_size', 'seg0', 'seg0_size'),
                                 (hex(v) for v in eboot_info))),
                  module_exports=len(module_exports) if version == 6 else 0,
                  bindings=len(bindings), imports=len(names), fs_loads_patched=fs_patched,
                  main_tls=dict(zip(('vaddr', 'filesz', 'memsz', 'align'), main_tls_values)),
                  unresolved_imports=unresolved)
    (out / 'link.json').write_text(json.dumps(report, indent=2) + '\n')
    summary = ', '.join(f"{t['file']}@{t['base']:#x}{' (on demand)' if t['lazy'] else ''}" for t in table)
    print(f'Linked modules: {summary}; {len(bindings)} native bindings, {len(unresolved)} imports left to the host runtime, '
          f'fs->gs patched={fs_patched}')


if __name__ == '__main__':
    import argparse
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('game', type=Path)
    p.add_argument('--out', type=Path, default=Path(__file__).resolve().parent.parent / 'out')
    p.add_argument('--modules', nargs='*', default=list(DEFAULT_MODULES))
    p.add_argument('--lazy', nargs='*', default=[], help='modules started by sceKernelLoadStartModule (G3PROBE6)')
    p.add_argument('--format', type=int, default=5, choices=(5, 6))
    a = p.parse_args()
    link(a.game, a.out, a.modules, a.lazy, 6 if a.lazy else a.format)
