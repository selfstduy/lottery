"""
Add theme_hook.dll to AA.exe's import table by appending a new PE section.
The new section holds:
  - A relocated copy of the entire IMAGE_IMPORT_DESCRIPTOR array (existing + theme_hook + null)
  - Aux data for theme_hook: DLL name, IMAGE_IMPORT_BY_NAME, OFT, IAT
"""
import struct, os, sys

EXE = r"H:\C++_vsc\Printer\AA.exe"
DLL_NAME = b"theme_hook.dll\x00"
FUNC_NAME = b"ThemeHookInit\x00"

NEW_SECTION_NAME = b".inject\x00"
# IMAGE_SCN_CNT_INITIALIZED_DATA | IMAGE_SCN_MEM_READ | IMAGE_SCN_MEM_WRITE
# WRITE is REQUIRED because the new section contains the IAT - the loader writes
# resolved function addresses there at load time.
SECTION_CHARS = 0xC0000040

def align_up(x, a):
    return (x + a - 1) & ~(a - 1)


def main():
    with open(EXE, "rb") as f:
        data = bytearray(f.read())

    pe_off = struct.unpack_from("<I", data, 0x3C)[0]
    opt_hdr = pe_off + 24
    opt_hdr_size = struct.unpack_from("<H", data, pe_off + 20)[0]
    num_sec = struct.unpack_from("<H", data, pe_off + 6)[0]
    sect_align = struct.unpack_from("<I", data, opt_hdr + 32)[0]
    file_align = struct.unpack_from("<I", data, opt_hdr + 36)[0]
    size_of_image = struct.unpack_from("<I", data, opt_hdr + 56)[0]

    imp_rva = struct.unpack_from("<I", data, opt_hdr + 96 + 8)[0]
    imp_size = struct.unpack_from("<I", data, opt_hdr + 96 + 12)[0]
    print(f"PE off: 0x{pe_off:X}, sections: {num_sec}")
    print(f"Section align: 0x{sect_align:X}, file align: 0x{file_align:X}")
    print(f"SizeOfImage: 0x{size_of_image:X}")
    print(f"Import dir: RVA=0x{imp_rva:X}, Size=0x{imp_size:X}")

    # Read existing descriptors (each 20 bytes) until null terminator
    sect_table = pe_off + 24 + opt_hdr_size
    last_va_end = 0
    last_raw_end = 0
    for i in range(num_sec):
        off = sect_table + i * 40
        vsize = struct.unpack_from("<I", data, off + 8)[0]
        vaddr = struct.unpack_from("<I", data, off + 12)[0]
        rsize = struct.unpack_from("<I", data, off + 16)[0]
        raddr = struct.unpack_from("<I", data, off + 20)[0]
        last_va_end = max(last_va_end, vaddr + vsize)
        last_raw_end = max(last_raw_end, raddr + rsize)

    new_sect_va  = align_up(last_va_end,  sect_align)
    new_sect_raw = align_up(last_raw_end, file_align)
    print(f"New section: VA=0x{new_sect_va:X}, RAW=0x{new_sect_raw:X}")

    # Locate descriptors in original location (1:1 mapping for .rdata)
    descs = []
    off = imp_rva
    while True:
        d = bytes(data[off:off+20])
        if d == b"\x00" * 20:
            break
        descs.append(bytearray(d))
        off += 20
    print(f"Existing descriptors: {len(descs)}")

    # === Build the new section content ===
    # Layout (offsets relative to new section start):
    #   0x000:                 descriptors (existing + theme_hook + null term)
    #   AUX_OFF:               theme_hook aux data (DLL name, IBN, OFT, IAT)
    DESC_COUNT_NEW = len(descs) + 1
    DESC_ARRAY_SIZE = (DESC_COUNT_NEW + 1) * 20  # +1 for null term

    aux_off = DESC_ARRAY_SIZE
    aux_buf = bytearray()

    # DLL name string
    dll_name_off = aux_off + len(aux_buf)
    aux_buf += DLL_NAME

    # IMAGE_IMPORT_BY_NAME (2-byte hint + name string)
    ibn_off = aux_off + len(aux_buf)
    aux_buf += struct.pack("<H", 0) + FUNC_NAME

    # 4-byte align before OFT
    while (aux_off + len(aux_buf)) % 4 != 0:
        aux_buf += b"\x00"

    # OFT (Original First Thunk) - array of pointers to IBNs, terminated by 0
    oft_off = aux_off + len(aux_buf)
    aux_buf += struct.pack("<II", new_sect_va + ibn_off, 0)

    # IAT (First Thunk) - same content; loader rewrites with function addresses
    iat_off = aux_off + len(aux_buf)
    aux_buf += struct.pack("<II", new_sect_va + ibn_off, 0)

    # Build the theme_hook descriptor
    theme_desc = struct.pack("<IIIII",
        new_sect_va + oft_off,    # OriginalFirstThunk
        0,                         # TimeDateStamp
        0,                         # ForwarderChain
        new_sect_va + dll_name_off,# Name
        new_sect_va + iat_off,     # FirstThunk
    )

    # Compose section bytes
    sect_bytes = bytearray()
    for d in descs:
        sect_bytes += d
    sect_bytes += theme_desc
    sect_bytes += b"\x00" * 20  # null terminator
    assert len(sect_bytes) == DESC_ARRAY_SIZE
    sect_bytes += aux_buf

    new_sect_vsize = len(sect_bytes)
    new_sect_rsize = align_up(new_sect_vsize, file_align)
    print(f"New section VSize=0x{new_sect_vsize:X}, RSize=0x{new_sect_rsize:X}")

    # Pad section bytes to file alignment
    sect_bytes += b"\x00" * (new_sect_rsize - new_sect_vsize)

    # === Modify PE ===
    # 1. Append new section data to file
    if len(data) < new_sect_raw:
        data += b"\x00" * (new_sect_raw - len(data))
    assert len(data) == new_sect_raw
    data += sect_bytes

    # 2. Update NumberOfSections
    struct.pack_into("<H", data, pe_off + 6, num_sec + 1)

    # 3. Update SizeOfImage (add the new section's virtual span)
    new_size_of_image = align_up(new_sect_va + new_sect_vsize, sect_align)
    struct.pack_into("<I", data, opt_hdr + 56, new_size_of_image)
    print(f"SizeOfImage: 0x{size_of_image:X} -> 0x{new_size_of_image:X}")

    # 4. Update DataDirectory[1] (Import) to point into new section
    struct.pack_into("<II", data, opt_hdr + 96 + 8,
                     new_sect_va, DESC_ARRAY_SIZE)
    print(f"DataDirectory[1] -> RVA=0x{new_sect_va:X}, Size=0x{DESC_ARRAY_SIZE:X}")

    # 5. Add new section header at end of section table
    new_hdr_off = sect_table + num_sec * 40
    new_hdr = bytearray(40)
    new_hdr[0:8] = NEW_SECTION_NAME.ljust(8, b"\x00")
    struct.pack_into("<I", new_hdr,  8, new_sect_vsize)   # VirtualSize
    struct.pack_into("<I", new_hdr, 12, new_sect_va)      # VirtualAddress
    struct.pack_into("<I", new_hdr, 16, new_sect_rsize)   # SizeOfRawData
    struct.pack_into("<I", new_hdr, 20, new_sect_raw)     # PointerToRawData
    struct.pack_into("<I", new_hdr, 36, SECTION_CHARS)
    data[new_hdr_off:new_hdr_off + 40] = new_hdr

    out_path = EXE
    with open(out_path, "wb") as f:
        f.write(bytes(data))
    print(f"Wrote {out_path} ({len(data)} bytes)")


if __name__ == "__main__":
    sys.exit(main() or 0)
