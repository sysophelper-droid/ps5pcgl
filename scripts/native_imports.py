"""Narrow metadata correction for the pinned native linker (not firmware code)."""
import struct


def title_provider(stub: str) -> bool:
    """A title cannot use the additional kernel libraries of the payload CRT."""
    name = stub.lower()
    return (name.endswith(".so") and name not in ("libkernel_sys.so", "libkernel_web.so")
            and "webkit" not in name and not name.endswith("_stub_weak.so"))


def check_title_providers(binary, imports, exports):
    return check_providers(binary, imports, (symbol for stub, symbol in exports if title_provider(stub)))


def check_providers(binary, imports, symbols):
    """Match dynamic names before the SELF converter replaces them with NIDs."""
    names = {name.split("@", 1)[0] for name in imports if name}
    if not names:
        raise RuntimeError(f"{binary}: empty dynamic import list")
    available = {symbol.split("@", 1)[0] for symbol in symbols}
    missing = sorted(names - available)
    if missing:
        raise RuntimeError(f"{binary}: dynamic imports without a provider (NULL): " + " ".join(missing))
    return sorted(names)


def appcontent_reader(source):
    anchor = "    stub.library_name = stub.module_name;"
    if source.count(anchor) != 1:
        raise RuntimeError("Nieznana wersja czytnika metadanych importow.")
    return source.replace(anchor, anchor + '''
    // PS5 13.60 export metadata: module libSceAppContentUtil, library libSceAppContent.
    if (stub.soname == "libSceAppContent.prx")
        stub.module_name = "libSceAppContentUtil";''')


def verify_appcontent_import(data):
    """Inspect the real converted ELF's dynamic module/library records."""
    phoff = struct.unpack_from("<Q", data, 32)[0]
    phsize, count = struct.unpack_from("<HH", data, 54)
    headers = [struct.unpack_from("<IIQQQQQQ", data, phoff + i * phsize) for i in range(count)]
    dynamic = next(h for h in headers if h[0] == 2)
    entries = [struct.unpack_from("<QQ", data, at) for at in range(dynamic[2], dynamic[2] + dynamic[5], 16)]
    strings_address = next(value for tag, value in entries if tag == 5)
    segment = next(h for h in headers if h[0] == 1 and h[3] <= strings_address < h[3] + h[5])
    strings = segment[2] + strings_address - segment[3]
    names = {}
    for tag, value in entries:
        if tag not in (0x61000045, 0x61000049):
            continue
        at = strings + (value & 0xffffffff)
        name = data[at:data.index(b"\0", at)].decode()
        names[tag, value >> 48] = name
    module_ids = [i for (tag, i), name in names.items() if tag == 0x61000045 and name == "libSceAppContentUtil"]
    if len(module_ids) != 1 or names.get((0x61000049, module_ids[0] - 1)) != "libSceAppContent":
        raise RuntimeError("ELF nie ma poprawnej pary modul/biblioteka AppContent.")
