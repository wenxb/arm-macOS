# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Apply the storage-free diagnostic profile to a staged firmware tree."""
import argparse
import re
from pathlib import Path
import runpy
import shutil

REPO = Path(__file__).resolve().parents[1]
DEVICE_DIR = runpy.run_path(str(REPO / "tools/device_config.py"))["device_dir"](REPO)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("root", type=Path)
    parser.add_argument("diag", type=Path)
    parser.add_argument("secpart", type=Path)
    parser.add_argument("--platform", default="erhai", help="uefi-sheng Platforms/OnePlus package name")
    args = parser.parse_args()
    root, diag, secpart = args.root, args.diag, args.secpart
    platform = args.platform
    package = f"{platform}Pkg"
    board = root / "Platforms/OnePlus" / package
    sil = root / "Silicon/Silicium/SiliciumPkg"
    qcom = root / "Silicon/Qualcomm"
    if not board.is_dir():
        raise ValueError(f"Missing {board}")

    def edit(path, old, new):
        text = path.read_text()
        if text.count(old) != 1:
            raise ValueError(f"Unexpected source in {path}")
        path.write_text(text.replace(old, new))

    def trim(path, marker, end=""):
        text = path.read_text()
        start, rest = text.split(marker, 1)
        path.write_text(start + end)

    def set_pcd(text, name, value):
        lines = text.splitlines(keepends=True)
        for i, line in enumerate(lines):
            if line.strip().startswith(name + "|"):
                lines[i] = line[:line.index(name)] + f"{name}|{value}\n"
                return "".join(lines)
        for i, line in enumerate(lines):
            if line.strip() == "[PcdsFixedAtBuild]":
                lines.insert(i + 1, f"  {name}|{value}\n")
                return "".join(lines)
        raise ValueError(f"No [PcdsFixedAtBuild] section for {name} in platform DSC")

    # Use an explicit component list in the diagnostic DSC and FV.
    for path in [sil / "SiliciumPkg.dsc.inc", qcom / "QcomPkg/QcomPkg.dsc.inc",
                 qcom / "PakalaPkg/PakalaPkg.dsc.inc"]:
        trim(path, "[Components]")

    dsc = board / f"{platform}.dsc"
    text = dsc.read_text()
    # UniXNULib is added by boot-stage-darwin.py together with the boot manager libraries.
    text = re.sub(r"^[ \t]*UniXNULib\|[^\n]*\n", "", text, flags=re.M)
    text = re.sub(r"^[ \t]*gUniXNUPkgTokenSpaceGuid\.PcdUniXNURamDiskHandoff\|[^\n]*\n", "", text, flags=re.M)
    text = set_pcd(text, "gQcomPkgTokenSpaceGuid.PcdBuildXblHobs", "FALSE")
    text = set_pcd(text, "gEfiMdePkgTokenSpaceGuid.PcdDebugPropertyMask", "0x0E")
    text = set_pcd(text, "gEfiMdePkgTokenSpaceGuid.PcdDebugPrintErrorLevel", "0x80000003")
    if "[Components]" in text:
        text = text.split("[Components]", 1)[0].rstrip() + "\n\n"
    else:
        text = text.rstrip() + "\n\n"
    text += f"""[Components]
  SiliciumPkg/Sec/Sec.inf {{
    <LibraryClasses>
      NULL|MdeModulePkg/Library/LzmaCustomDecompressLib/LzmaCustomDecompressLib.inf
  }}
  MdeModulePkg/Core/Dxe/DxeMain.inf
  {package}/Diagnostic/Banner.inf
"""
    dsc.write_text(text)

    if platform == "dodge":
        config = root / "Resources/Configs/dodge.toml"
        edit(config, "base = 0xA7100000", "base = 0xA7000000")
        edit(config, "size = 0x300000", "size = 0x2A8000")

    fdf = board / f"{platform}.fdf"
    text = fdf.read_text()
    fdf.write_text(text.split("  !include Include/APRIORI.inc")[0] + f"""  APRIORI DXE {{
    INF {package}/Diagnostic/Banner.inf
  }}
  INF MdeModulePkg/Core/Dxe/DxeMain.inf
  INF {package}/Diagnostic/Banner.inf
  !include Include/RAW.inc

[FV.FVMAIN_COMPACT]""" + text.split("[FV.FVMAIN_COMPACT]")[1])
    raw = board / "Include/RAW.inc"
    raw_text = raw.read_text()
    # Upstream dodge RAW.inc embeds a vendor uefipil.cfg that this storage-free profile does not ship (erhai's
    # platform RAW.inc omits it too); the diagnostic FV carries only SecParti.cfg.
    raw_text = re.sub(r'\n  FILE FREEFORM = 21E9BDD9-6C3F-4F10-84A5-BBEC322741F1 \{.*?\n  \}\n',
                      '\n', raw_text, flags=re.S)
    raw.write_text(raw_text)

    memory = board / "Library/MemoryMapLib/MemoryMapLib.c"
    mem_dir = memory.parent
    mem_text = memory.read_text()
    if platform == "dodge":
        # The stock OnePlus 13 uefi_a/uefi_b PT_LOAD is 0xA7000000 + 0x2A8000 (same window as erhai); upstream
        # dodgePkg's 0xA7100000/0x300000 FD region assumed the pagani-style placement and would overlap our FD.
        mem_text = re.sub(
            r'  \{"FD_Reserved",[^\n]*\n  \{"UEFI_FD",[^\n]*\n',
            '  {"UEFI_FD",            0xA7000000, 0x00400000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},\n',
            mem_text, count=1)
        if '{"CPU_Vectors"' not in mem_text:
            mem_text = mem_text.replace(
                '  {"Info_Blk",',
                '  {"CPU_Vectors",        0xA7600000, 0x00001000, AddMem, SYS_MEM, SYS_MEM_CAP, BsData, WRITE_BACK},\n'
                '  {"Info_Blk",', 1)
        memory.write_text(mem_text)
    # SEC builds the dynamic memory map from ABL's live FDT before MMU setup; DXE consumers read the base table.
    edit(memory, "gMemoryDescriptor[] = {", "mBaseMemoryDescriptor[] = {")
    edit(memory, "NS_DEVICE}\n};", 'NS_DEVICE}\n};\n#include "DiagnosticMemory.c.inc"')
    edit(
        memory,
        "  *MemoryDescriptor      = gMemoryDescriptor;\n  *MemoryDescriptorCount = ARRAY_SIZE (gMemoryDescriptor);",
        "  *MemoryDescriptor      = mRegionCount ? gMemoryDescriptor : (EFI_MEMORY_REGION_DESCRIPTOR *)mBaseMemoryDescriptor;\n"
        "  *MemoryDescriptorCount = mRegionCount ? mRegionCount : (UINT8)ARRAY_SIZE (mBaseMemoryDescriptor);",
    )
    edit(mem_dir / "MemoryMapLib.inf", "  MemoryMapLib.c", "  MemoryMapLib.c\n  ErhaiMemoryFdt.c")
    shutil.copyfile(DEVICE_DIR / "firmware/uefi/DiagnosticMemory.c.inc", mem_dir / "DiagnosticMemory.c.inc")
    for name in ("ErhaiMemoryFdt.h", "ErhaiMemoryFdt.c"):
        shutil.copyfile(REPO / "boot/darwin" / name, mem_dir / name)

    sec = qcom / "PakalaPkg/Library/PlatformSecLib/PlatformSec.c"
    inf = sec.with_name("PlatformSecLib.inf")
    edit(inf, "  ArmSmmuDetachLib", "  MemoryMapLib")
    trim(sec, "#include <Library/ArmSmmuDetachLib.h>", """#include "Checkpoint.h"
#include "Handoff.h"
extern UINT64 gSecEntryArg0;
BOOLEAN BuildDynamicMemoryMap(CONST VOID *Fdt, UINT64 Base, UINT32 Bytes);

VOID
PlatformInitialize (VOID)
{
  // Preserve the scanout and stream configuration installed by the bootloader.
  struct handoff *handoff = (struct handoff *)(UINTN)gSecEntryArg0;
  struct mailbox *box = &handoff->console;
  checkpoint(box, "SEC enter\\n");
  if (!HANDOFF_HAS(handoff, fdt) || handoff->fdt == NULL) {
    checkpoint(box, "SEC FDT missing\\n");
    system_reset();
  }
  if (!BuildDynamicMemoryMap(handoff->fdt, box->base, box->size)) {
    checkpoint(box, "SEC dynamic memory map failed\\n");
    system_reset();
  }
}
""")
    shutil.copyfile(diag / "Checkpoint.h", sec.with_name("Checkpoint.h"))
    shutil.copyfile(REPO / "boot/darwin/Handoff.h", sec.with_name("Handoff.h"))
    target = root / "Binaries" / platform / "RawFiles/SecParti.cfg"
    target.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(secpart, target)
    shutil.copytree(diag, board / "Diagnostic")


if __name__ == "__main__":
    main()
