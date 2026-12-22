#!/bin/bash
# SPDX-License-Identifier: BSD-2-Clause-Patent
set -eu
export WORKSPACE=$PWD EDK_TOOLS_PATH=$PWD/Mu_Basecore/BaseTools
EXTRA_PKG=""
for d in package Features; do
  if [ -d "$PWD/$d" ]; then
    EXTRA_PKG="$EXTRA_PKG:$PWD/$d"
  fi
done
export PACKAGES_PATH=$PWD/Platforms/OnePlus:$PWD/Mu_Basecore:$PWD/Common/Mu:$PWD/Common/Mu_OEM_Sample:$PWD/Silicon/Qualcomm:$PWD/Silicon/Silicium$EXTRA_PKG
# BaseTools writes some generated C (the PCD driver's AutoGen.c) in Python set order: a fixed hash seed makes the
# FD depend only on its inputs, so an unchanged firmware keeps its bytes when only UniXNU.efi changes.
export PYTHON_COMMAND=python3 SOURCE_DATE_EPOCH=1790000000 PYTHONHASHSEED=0
PLATFORM=${PLATFORM:-erhai}
export PATH=$EDK_TOOLS_PATH/Source/C/bin:$EDK_TOOLS_PATH/BinWrappers/PosixLike:$PATH
NJOBS=${JOBS:-6}
make -j"$NJOBS" -C "$EDK_TOOLS_PATH/Source/C" GenFw GenFv GenSec GenFfs LzmaCompress GenCrc32 VfrCompile
mkdir -p Conf
for f in tools_def build_rule target; do cp "$EDK_TOOLS_PATH/Conf/$f.template" "Conf/$f.txt"; done
read -r base size blocks < <(python3 - "$PLATFORM" <<'PYTHON'
import sys, tomllib
from pathlib import Path
config = tomllib.loads(Path(f"Resources/Configs/{sys.argv[1]}.toml").read_text())["uefi_fd"]
print(hex(config["base"]), hex(config["size"]), hex(config["size"] // 4096))
PYTHON
)
build -p "${PLATFORM}Pkg/${PLATFORM}.dsc" -a AARCH64 -b DEBUG -t CLANGPDB -n "$NJOBS" -D FD_BASE="$base" -D FD_SIZE="$size" -D FD_BLOCKS="$blocks" -D ENABLE_SECUREBOOT=0 -D MEMORY_PROTECTION=TRUE -D SHIP_MODE=FALSE -y $WORKSPACE/build-report.txt
