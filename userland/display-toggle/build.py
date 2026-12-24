#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Cross-compile, sign and stage ErhaiDisplay.app, erhai-display CLI, and LaunchAgent."""
import os
from pathlib import Path
import plistlib
import shutil
import subprocess
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / 'tools'))
from project_identity import bundle

APP_CONFIG = {'copyright': ''}


def build(work):
    source = Path(__file__).resolve().parent
    work = Path(work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    sdk, cc, ld, signer = (os.environ[k] for k in ('SDK', 'CC', 'LD', 'SIGNER'))
    common = ['-target', 'arm64e-apple-macos14.0', '-isysroot', sdk,
              '-Wall', '-Wextra', '-Werror', '-O2', '-D_DARWIN_C_SOURCE', '-I', str(source)]
    root = work / 'install'

    # 1. CLI: /usr/local/bin/erhai-display
    cli_obj = work / 'erhai-display.o'
    cli_bin = root / 'usr/local/bin/erhai-display'
    cli_bin.parent.mkdir(parents=True, exist_ok=True)
    subprocess.run([cc, *common, '-std=c11', '-c', str(source / 'erhai-display.c'), '-o', str(cli_obj)], check=True)
    subprocess.run([
        ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1',
        '-syslibroot', sdk, '-o', str(cli_bin), str(cli_obj),
        '-framework', 'CoreGraphics', '-framework', 'CoreFoundation', '-framework', 'IOKit', '-lSystem',
    ], check=True)
    subprocess.run([
        signer, 'sign', '--config-file', '/dev/null', '--binary-identifier', 'org.erhai.display-cli', str(cli_bin),
    ], check=True)
    cli_bin.chmod(0o755)

    # 2. Menu bar app: /Applications/ErhaiDisplay.app
    app_obj = work / 'ErhaiDisplayApp.o'
    subprocess.run([cc, *common, '-fobjc-arc', '-fblocks',
                    '-c', str(source / 'ErhaiDisplayApp.m'), '-o', str(app_obj)], check=True)
    contents = root / 'Applications/ErhaiDisplay.app/Contents'
    macos = contents / 'MacOS'
    macos.mkdir(parents=True, exist_ok=True)
    app_bin = macos / 'ErhaiDisplay'
    info = {
        'CFBundleIdentifier': 'org.erhai.display',
        'CFBundleExecutable': 'ErhaiDisplay',
        'CFBundleName': 'ErhaiDisplay',
        'CFBundleDisplayName': 'ErhaiDisplay',
        'CFBundlePackageType': 'APPL',
        'CFBundleDevelopmentRegion': 'zh-Hans',
        'LSMinimumSystemVersion': '14.0',
        'LSUIElement': True,
        'NSHighResolutionCapable': True,
    }
    bundle(info, APP_CONFIG)
    (contents / 'Info.plist').write_bytes(plistlib.dumps(info))
    subprocess.run([
        ld, '-arch', 'arm64e', '-platform_version', 'macos', '14.0', '26.1',
        '-syslibroot', sdk, '-o', str(app_bin), str(app_obj),
        '-framework', 'AppKit', '-framework', 'Foundation', '-framework', 'CoreFoundation',
        '-framework', 'CoreGraphics', '-framework', 'IOKit', '-lobjc', '-lSystem',
    ], check=True)
    subprocess.run([
        signer, 'sign', '--config-file', '/dev/null', '--binary-identifier', 'org.erhai.display', str(app_bin),
    ], check=True)
    app_bin.chmod(0o755)

    # 3. Aqua LaunchAgent: /Library/LaunchAgents/org.erhai.display.plist
    launch = root / 'Library/LaunchAgents/org.erhai.display.plist'
    launch.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(source / launch.name, launch)
    launch.chmod(0o644)


if __name__ == '__main__':
    build(Path(sys.argv[1]))
