#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Generate the immutable panel description, HiDPI render limits and SMMU window size."""
import json
from pathlib import Path
import sys
import tomllib


def generate(board):
    cfg = tomllib.loads(board.read_text())
    display = cfg['display']
    panel = display['panel']
    dsc = panel['dsc']
    power = panel['power']
    on = panel['on_commands']
    post_on = panel.get('post_on_commands', [])
    has_bias = 'vsp_gpio' in power and 'vsn_gpio' in power
    vsp_gpio = power.get('vsp_gpio', power['reset_gpio'])
    vsn_gpio = power.get('vsn_gpio', power['reset_gpio'])
    vci = power.get('vci', '')
    gpio1_ppid = int(power.get('gpio1_ppid', 0))
    links = int(panel.get('links', 2))
    command_mode = panel.get('mode', 'video') == 'command'
    hidpi = display['hidpi']
    gop = tomllib.loads(board.with_name('gop.toml').read_text())['arm-io']['gop-display']
    geometry = gop['u32']
    memory = gop['u64']

    pw, ph = panel['active']
    backing = []
    for pct in hidpi['scales_percent']:
        lw = (pw * 100 + pct // 2) // pct
        lh = (ph * 100 + pct // 2) // pct
        backing.append((2 * lw, 2 * lh))
    max_render_w = (max(w for w, _ in backing) + 127) & ~127
    max_render_h = (max(h for _, h in backing) + 127) & ~127

    # Four trailing guard pages plus one page of base-offset slack, rounded to a power-of-two >= 32 MiB.
    needed_bytes = max_render_w * max_render_h * 4 + 5 * 4096
    slot_bytes = 32 << 20
    while slot_bytes < needed_bytes:
        slot_bytes <<= 1

    product_id = int(hidpi['product_id'])
    builtin_ascii = ('A' + str(product_id)).encode('ascii')
    if len(builtin_ascii) > 8:
        raise ValueError(f'Built-in ProductID {builtin_ascii!r} exceeds 64 bits')
    builtin_product_id = int.from_bytes(builtin_ascii, 'little')

    lines = ['// SPDX-License-Identifier: BSD-2-Clause-Patent', '#pragma once',
             '#include <stdint.h>', f'#define ERHAI_DPU_PANEL_NAME {json.dumps(panel["model"])}',
             'namespace sm8750dpu {']
    for name, field in [('kPanelWidth', 'width'), ('kPanelHeight', 'height'), ('kSplashStride', 'stride')]:
        lines.append(f'constexpr uint32_t {name} = {geometry["framebuffer-" + field]};')
    for name, field in [('kSplash', 'base'), ('kSplashBytes', 'size')]:
        lines.append(f'constexpr uint64_t {name} = {memory["framebuffer-" + field]:#x}ULL;')
    # IOMFB DisplayAttributes encodes each CIE xy coordinate in unsigned 16.16.
    for name in ('Red', 'Green', 'Blue', 'White'):
        x, y = panel['chromaticity'][name.lower()]
        lines.append(f'constexpr uint32_t kPanel{name}X = {round(x * 65536)}u;')
        lines.append(f'constexpr uint32_t kPanel{name}Y = {round(y * 65536)}u;')
    lines += [
        f'constexpr uint32_t kRenderMaxWidth = {max_render_w}u;',
        f'constexpr uint32_t kRenderMaxHeight = {max_render_h}u;',
        f'constexpr uint32_t kSmmuSlotBytes = {slot_bytes:#x}u;',
        f'constexpr uint32_t kProductId = {product_id:#x}u;',
        f'constexpr uint64_t kBuiltinProductId = {builtin_product_id:#x}ULL;',
        f'constexpr unsigned kPanelLinks = {links}u;',
        f'constexpr bool kPanelCommandMode = {"true" if command_mode else "false"};',
        f'constexpr uint32_t kDscMinor = {dsc["version"][1]}u;',
        f'constexpr uint32_t kDscBpc = {dsc["bpc"]}u;',
        f'constexpr uint32_t kDscBpp = {dsc["bpp"]}u;',
        f'constexpr uint32_t kSliceWidth = {dsc["slice"][0]}u;',
        f'constexpr uint32_t kSliceHeight = {dsc["slice"][1]}u;',
        f'constexpr uint32_t kSlicesPerLink = {dsc["slices_per_link"]}u;',
        f'constexpr bool kDscBlockPrediction = {"true" if dsc["block_prediction"] else "false"};',
        f'constexpr char kPanelVddio[] = {json.dumps(power["vddio"])};',
        f'constexpr char kPanelVci[] = {json.dumps(vci)};',
        f'constexpr bool kPanelHasVci = {"true" if vci else "false"};',
        f'constexpr uint16_t kPanelGpio1Ppid = {gpio1_ppid:#x}u;',
        f'constexpr bool kPanelHasGpio1 = {"true" if gpio1_ppid else "false"};',
        f'constexpr uint32_t kPanelPreOnMs = {int(power.get("pre_on_ms", 0))}u;',
        f'constexpr uint32_t kPanelPreOffMs = {int(power.get("pre_off_ms", 0))}u;',
        f'constexpr bool kPanelHasBias = {"true" if has_bias else "false"};',
        f'constexpr unsigned kPanelVspGpio = {vsp_gpio}, kPanelVsnGpio = {vsn_gpio}, '
        f'kPanelResetGpio = {power["reset_gpio"]};',
        'constexpr uint32_t kPanelOnMs[3] = {' + ', '.join(map(str, power['on_ms'])) + '};',
        'constexpr uint32_t kPanelResetMs[3] = {' + ', '.join(map(str, power['reset_ms'])) + '};',
        'constexpr uint32_t kPanelOffMs[3] = {' + ', '.join(map(str, power['off_ms'])) + '};',
        *(f'constexpr uint32_t {name} = {power[key]}u;' for name, key in (
            ('kPanelSleepOutMs', 'sleep_out_ms'), ('kPanelDisplayOnMs', 'display_on_ms'),
            ('kPanelDisplayOffMs', 'display_off_ms'), ('kPanelSleepInMs', 'sleep_in_ms'))),
        '// The on-commands: each a length byte, then the DCS command and its parameters.',
        f'constexpr unsigned kPanelOnCount = {len(on)};',
        'constexpr uint8_t kPanelOn[] = {',
        *('  ' + ', '.join(f'{b:#04x}' for b in [len(c), *c]) + ',' for c in on),
        '};',
        '// The post-on commands: sent after sleep-out and its delay, before display-on.',
        f'constexpr unsigned kPanelPostOnCount = {len(post_on)};',
        'constexpr uint8_t kPanelPostOn[] = {',
        *(('  ' + ', '.join(f'{b:#04x}' for b in [len(c), *c]) + ',' for c in post_on) if post_on else ['  0,']),
        '};',
        'struct Mode { unsigned hz, hfp, hsync, hbp, vfp, vsync, vbp; };',
        'constexpr Mode kModes[] = {',
    ]
    for mode in panel['modes']:
        if 'horizontal' in mode:
            hfp, hsync, hbp = mode['horizontal']
            row = (mode['hz'], hfp, hsync, hbp, *mode['vertical'])
        else:
            hfp, hsync, hbp = mode['horizontal_per_link']
            row = (mode['hz'], 2 * hfp, 2 * hsync, 2 * hbp, *mode['vertical'])
        lines.append('  {' + ', '.join(map(str, row)) + '},')
    return '\n'.join([*lines, '};', '} // namespace sm8750dpu', ''])


if __name__ == '__main__':
    Path(sys.argv[2]).write_text(generate(Path(sys.argv[1])))
