#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Unpack the stock Qualcomm UEFI image of a device into named modules.

The stock `uefi` partition is an ELF64 whose single PT_LOAD is the firmware
device (FD) the stock XBL runs. This tool walks its firmware volumes,
expands LZMA-compressed sections and nested volumes, and writes:

  <out>/modules/<UI name>.efi / .te / .depex   executable sections
  <out>/raw/<UI name>                          RAW / FREEFORM files
  <out>/manifest.json                          every file: GUID, FFS type, UI
                                               name, dispatch order, section
                                               hashes; the DXE APRIORI list
  <out>/uefiplat.cfg                           copied out when present

Board packages select modules by UI name. Keep the full extracted tree local.
The Erhai build uses the pinned SecParti.cfg member in firmware/soc/sm8750/.

Standard library only; the input is treated as untrusted data.
"""

import argparse
import hashlib
import json
import lzma
from pathlib import Path
import struct
import sys
import uuid

LZMA_GUID = uuid.UUID("ee4e5898-3914-4259-9d6e-dc7bd79403cf")
CRC32_GUID = uuid.UUID("fc1bcdb0-7d31-49aa-936a-a4600d9dd083")
DXE_APRIORI_GUID = uuid.UUID("fc510ee7-ffdc-11d4-bd41-0080c73c8881")

FFS_TYPES = {
    0x01: "RAW", 0x02: "FREEFORM", 0x03: "SEC", 0x04: "PEI_CORE", 0x05: "DXE_CORE",
    0x06: "PEIM", 0x07: "DRIVER", 0x08: "COMBINED_PEIM_DRIVER", 0x09: "APPLICATION",
    0x0A: "MM", 0x0B: "FV_IMAGE", 0x0C: "COMBINED_MM_DXE", 0x0D: "MM_CORE",
    0x0E: "MM_STANDALONE", 0x0F: "MM_CORE_STANDALONE", 0xF0: "PAD",
}
SECTION_EXT = {0x10: ".efi", 0x12: ".te", 0x13: ".depex", 0x1B: ".pei.depex"}


class FormatError(ValueError):
    pass


def guid_at(data, offset):
    return uuid.UUID(bytes_le=bytes(data[offset:offset + 16]))


def fd_from_elf(data, base, size):
    """Return the PT_LOAD contents that start at `base` (and have `size`, when given)."""
    if data[:6] != b"\x7fELF\x02\x01":
        raise FormatError("expected a little-endian ELF64 image")
    phoff, = struct.unpack_from("<Q", data, 32)
    phentsize, phnum = struct.unpack_from("<HH", data, 54)
    for index in range(phnum):
        kind, _, offset, vaddr, paddr, filesz, memsz = struct.unpack_from(
            "<IIQQQQQ", data, phoff + index * phentsize)
        if kind == 1 and paddr == base and (size is None or filesz == size):
            blob = data[offset:offset + filesz]
            if len(blob) != filesz:
                raise FormatError("PT_LOAD runs past the end of the file")
            return blob
    raise FormatError(f"no PT_LOAD at {base:#x}")


def parse_sections(data, path, context):
    """Yield (path, type, payload) for every leaf section, expanding containers."""
    offset = 0
    while offset + 4 <= len(data):
        size = int.from_bytes(data[offset:offset + 3], "little")
        kind = data[offset + 3]
        header = 4
        if size == 0xFFFFFF:
            size, = struct.unpack_from("<I", data, offset + 4)
            header = 8
        if size < header or offset + size > len(data):
            raise FormatError(f"{path}: bad section size {size:#x} at {offset:#x}")
        body = data[offset + header:offset + size]
        if kind == 0x02:  # GUID_DEFINED
            guid = guid_at(body, 0)
            data_offset, = struct.unpack_from("<H", body, 16)
            inner = data[offset + data_offset:offset + size]
            if guid == LZMA_GUID:
                inner = lzma.decompress(inner, format=lzma.FORMAT_ALONE)
            elif guid == CRC32_GUID:
                pass
            else:
                yield path, ("GUIDED", str(guid)), inner
                inner = None
            if inner is not None:
                yield from parse_sections(inner, path, context)
        elif kind == 0x01:  # COMPRESSION (EFI/Tiano compression is not used here)
            raise FormatError(f"{path}: standard compression section is not supported")
        elif kind == 0x17:  # FIRMWARE_VOLUME_IMAGE: its files join the flat list
            parse_volume(body, f"{path}/fv", context)
        else:
            yield path, kind, body
        offset += size
        offset += -offset % 4


def parse_volume(data, path, context):
    if len(data) < 0x40 or data[40:44] != b"_FVH":
        raise FormatError(f"{path}: missing _FVH signature")
    length, = struct.unpack_from("<Q", data, 32)
    header_length, = struct.unpack_from("<H", data, 48)
    ext_offset, = struct.unpack_from("<H", data, 52)
    erase = 0xFF if struct.unpack_from("<I", data, 44)[0] & 0x800 else 0x00
    start = header_length
    if ext_offset:
        ext_size, = struct.unpack_from("<I", data, ext_offset + 16)
        start = ext_offset + ext_size
    offset = start + (-start % 8)
    end = min(length, len(data))
    while offset + 24 <= end:
        if data[offset:offset + 24] == bytes([erase]) * 24:
            break
        name = guid_at(data, offset)
        kind = data[offset + 18]
        attributes = data[offset + 19]
        size = int.from_bytes(data[offset + 20:offset + 23], "little")
        header = 24
        if attributes & 0x01:
            size, = struct.unpack_from("<Q", data, offset + 24)
            header = 32
        if size < header or offset + size > end:
            raise FormatError(f"{path}: bad file size {size:#x} at {offset:#x}")
        if kind != 0xF0:
            body = data[offset + header:offset + size]
            entry = {"guid": str(name).upper(), "type": FFS_TYPES.get(kind, f"{kind:#04x}"),
                     "volume": path, "order": len(context["files"]), "sections": []}
            context["files"].append(entry)
            if kind in (0x01,):  # RAW file: no sections
                entry["sections"].append(("RAW_FILE", body))
            else:
                for _, section_type, payload in parse_sections(body, f"{path}/{name}", context):
                    entry["sections"].append((section_type, payload))
        offset += size
        offset += -offset % 8


def ui_name(entry):
    for kind, payload in entry["sections"]:
        if kind == 0x15:
            return payload.decode("utf-16-le").rstrip("\0")
    return None


def safe_name(name):
    keep = "".join(c if c.isalnum() or c in "._-+" else "_" for c in name)
    return keep.strip("._") or "unnamed"


def extract(image, out, base, size):
    data = image.read_bytes()
    fd = fd_from_elf(data, base, size)
    context = {"files": []}
    parse_volume(fd, "fd", context)
    out.mkdir(parents=True, exist_ok=False)
    (out / "modules").mkdir()
    (out / "raw").mkdir()
    manifest = {"input": image.name, "input_sha256": hashlib.sha256(data).hexdigest(),
                "fd_base": f"{base:#x}", "fd_size": f"{len(fd):#x}",
                "fd_sha256": hashlib.sha256(fd).hexdigest(), "files": [], "apriori_dxe": []}
    names = {}
    used = set()
    for entry in context["files"]:
        name = ui_name(entry)
        record = {k: entry[k] for k in ("order", "guid", "type", "volume")}
        record["ui"] = name
        record["sections"] = []
        label = safe_name(name or entry["guid"])
        if label in used:
            label = f"{label}.{entry['guid'][:8]}"
        used.add(label)
        for kind, payload in entry["sections"]:
            digest = hashlib.sha256(payload).hexdigest()
            if isinstance(kind, tuple):
                record["sections"].append({"type": f"GUIDED:{kind[1]}", "size": len(payload),
                                           "sha256": digest})
                continue
            if kind == "RAW_FILE" or kind == 0x19:
                if entry["guid"] == str(DXE_APRIORI_GUID).upper():
                    manifest["apriori_dxe"] = [str(guid_at(payload, i)).upper()
                                               for i in range(0, len(payload) - 15, 16)]
                target = out / "raw" / label
                target.write_bytes(payload)
                record["sections"].append({"type": "RAW", "size": len(payload),
                                           "sha256": digest, "path": f"raw/{label}"})
                if name == "uefiplat.cfg":
                    (out / "uefiplat.cfg").write_bytes(payload)
            elif kind in SECTION_EXT:
                target = out / "modules" / (label + SECTION_EXT[kind])
                target.write_bytes(payload)
                record["sections"].append({"type": {0x10: "PE32", 0x12: "TE", 0x13: "DXE_DEPEX",
                                                    0x1B: "PEI_DEPEX"}[kind],
                                           "size": len(payload), "sha256": digest,
                                           "path": f"modules/{target.name}"})
            elif kind == 0x15:
                continue
            else:
                record["sections"].append({"type": f"{kind:#04x}", "size": len(payload),
                                           "sha256": digest})
        names[entry["guid"]] = name
        manifest["files"].append(record)
    manifest["apriori_dxe_names"] = [names.get(guid) for guid in manifest["apriori_dxe"]]
    (out / "manifest.json").write_text(json.dumps(manifest, indent=2) + "\n")
    return manifest


def main():
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--stock-uefi", type=Path, required=True,
                        help="stock uefi partition image (ELF64)")
    parser.add_argument("--output", type=Path, required=True, help="new output directory")
    parser.add_argument("--fd-base", type=lambda v: int(v, 0), default=0xA7000000)
    parser.add_argument("--fd-size", type=lambda v: int(v, 0), default=None)
    args = parser.parse_args()
    try:
        manifest = extract(args.stock_uefi, args.output, args.fd_base, args.fd_size)
    except (OSError, FormatError, lzma.LZMAError, struct.error) as error:
        parser.exit(1, f"fw-extract-stock-uefi: {error}\n")
    kinds = {}
    for record in manifest["files"]:
        kinds[record["type"]] = kinds.get(record["type"], 0) + 1
    print(json.dumps({"input_sha256": manifest["input_sha256"], "files": kinds,
                      "apriori_dxe": len(manifest["apriori_dxe"])}, indent=2))


if __name__ == "__main__":
    sys.exit(main())
