#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0+
"""Exercise compiled CompuLab boot scripts with sandbox's U-Boot shell.

Pass --env a board build's u-boot-initial-env and --sandbox its host sandbox
binary. Storage and OS entry commands are replaced with trace markers; the
compiled branching, variable expansion and FIT selection run in U-Boot.
"""

import argparse
from pathlib import Path
import shlex
import subprocess


BASE = 'mcm-imx8pv2-libcamera-base.dtb'
OVERLAYS = ('sbc-mcm8pv2-hdmi.dtbo', 'sbc-mcm8pv2-enet.dtbo',
            'sbc-mcm8pv2-enet1.dtbo', 'mcm-imx8pv2-imx477-libcamera-csi1.dtbo',
            'mcm-imx8pv2-imx219-libcamera-csi2.dtbo')


def check(sandbox, environment):
    defaults = dict(line.split('=', 1) for line in environment.read_text().splitlines()
                    if '=' in line)
    assert 'fitimage' not in defaults, 'FIT boot must be opt-in'
    assert defaults['fitaddr'] == '0x48000000'

    def run(*, fit='fitImage', overlays=OVERLAYS, success='emmc_ul',
            sources='emmc_ul', missing_base=False, fdt_ok=True,
            address='0x48000000', boot_fdt='try', boot_ok=True,
            original_high='0xffffffffffffffff'):
        names = ('bsp_bootcmd', 'fitboot', 'ulfitimage', 'emmc_ul',
                 'sd_ul', 'usb_ul', 'image', 'root_opt')
        values = {name: defaults[name] for name in names}
        values['bsp_bootcmd'] = values['bsp_bootcmd'].replace('booti ', 'echo TEST_BOOTI ')
        boot = 'bootm "${fitaddr}#${fitconf}"'
        assert boot in values['fitboot']
        values['fitboot'] = values['fitboot'].replace(
            boot, 'echo TEST_FDT_HIGH ${fdt_high}; echo TEST_BOOTM '
            '"${fitaddr}#${fitconf}"; ' + ('true' if boot_ok else 'false'))
        values['ulfitimage'] = (values['ulfitimage'].replace('load ', 'echo TEST_LOAD ')
                                + '; test "${src}" = "${test_success}"')
        values['usb_ul'] = values['usb_ul'].replace('usb start;', 'true;')
        values.update({
            'bootlist': sources, 'test_success': success, 'fitaddr': address,
            'fitconf': 'stale-selection', 'fdtfile': BASE,
            'fdtofile': ' '.join(overlays), 'console': 'ttytest,115200',
            'emmc_dev': '2', 'sd_dev': '1', 'usb_dev': '0', 'boot_part': '1',
            'emmc_root': '/dev/mmcblk2p2', 'sd_root': '/dev/mmcblk1p2',
            'usb_root': '/dev/sda2', 'boot_opt': 'quiet',
            'loadaddr': '0x40400000', 'fdt_addr_r': '0x43000000',
            'boot_fdt': boot_fdt, 'ulbootscript': 'echo TEST_SCRIPT_LOAD; true',
            'ulrunbootscript': 'echo TEST_SCRIPT; true',
            'ulimage': 'echo TEST_IMAGE; true',
            'ulfdt': 'echo TEST_FDT; ' + ('true' if fdt_ok else 'false'),
        })
        commands = ['env default -a', 'setenv fitimage']
        if fit is not None:
            values['fitimage'] = fit
        commands.extend('setenv ' + name + ' ' + shlex.quote(value)
                        for name, value in values.items())
        if original_high is None:
            commands.append('setenv fdt_high')
        else:
            commands.append('setenv fdt_high ' + shlex.quote(original_high))
        if missing_base:
            commands.append('setenv fdtfile')
        commands.extend((
            'if run bsp_bootcmd; then echo TEST_RETURN_OK; else echo TEST_RETURN_FAIL; fi',
            'printenv bootargs',
            'if env exists fdt_high; then printenv fdt_high; else echo TEST_NO_FDT_HIGH; fi',
            'if env exists fit_saved_fdt_high; then echo TEST_LEAKED_FDT_HIGH; fi'))
        result = subprocess.run([str(sandbox), '-T', '-d', str(sandbox.parent / 'u-boot.dtb'),
                                 '-c', '; '.join(commands)], cwd=sandbox.parent,
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, timeout=20)
        assert result.returncode >= 0, result.stdout
        assert 'syntax error' not in result.stdout.lower(), result.stdout
        assert 'TEST_LEAKED_FDT_HIGH' not in result.stdout, result.stdout
        return result.stdout

    selector = 'conf-' + BASE + ''.join('#conf-' + name for name in OVERLAYS)
    output = run()
    assert 'TEST_BOOTM 0x48000000#' + selector in output, output
    assert 'TEST_LOAD mmc 2:1 0x48000000 fitImage' in output, output
    assert 'TEST_SCRIPT' not in output and 'TEST_IMAGE' not in output, output
    assert 'root=/dev/mmcblk2p2' in output and ' quiet' in output, output
    assert 'TEST_FDT_HIGH 0x48000000' in output, output
    assert 'fdt_high=0xffffffffffffffff' in output, output
    print('PASS: FIT selection, overlay ordering, boot arguments and FIT priority')

    output = run(original_high=None)
    assert 'TEST_FDT_HIGH 0x48000000' in output, output
    assert 'TEST_NO_FDT_HIGH' in output, output
    output = run(boot_ok=False, original_high='0x45000000')
    assert 'TEST_FDT_HIGH 0x48000000' in output, output
    assert 'fdt_high=0x45000000' in output, output
    assert 'TEST_RETURN_FAIL' in output, output
    print('PASS: FIT FDT relocation and restoration after success/failure')

    output = run(overlays=())
    assert 'TEST_BOOTM 0x48000000#conf-' + BASE + '\n' in output, output
    print('PASS: base DTB without overlays')

    output = run(fit='fitImage-custom', address='0x49000000')
    assert 'TEST_LOAD mmc 2:1 0x49000000 fitImage-custom' in output, output
    assert 'TEST_BOOTM 0x49000000#' + selector in output, output
    print('PASS: custom FIT filename and load address')

    output = run(sources='usb_ul sd_ul emmc_ul', success='emmc_ul')
    assert output.count('TEST_LOAD ') == 3 and output.count('TEST_BOOTM ') == 1, output
    assert 'root=/dev/mmcblk2p2' in output, output
    output = run(sources='usb_ul sd_ul emmc_ul', success='none')
    assert output.count('TEST_LOAD ') == 3 and 'TEST_BOOTM ' not in output, output
    assert 'TEST_IMAGE' not in output and 'TEST_SCRIPT' not in output, output
    print('PASS: boot-source fallback and failed FIT loads never enter the kernel')

    output = run(missing_base=True)
    assert 'fdtfile is required for FIT boot' in output, output
    assert 'TEST_BOOTM ' not in output, output
    print('PASS: missing base DTB selection is rejected')

    output = run(fit=None)
    assert 'TEST_SCRIPT\n' in output and 'TEST_IMAGE' in output, output
    assert 'TEST_BOOTI 0x40400000 - 0x43000000' in output, output
    assert 'TEST_LOAD ' not in output and 'TEST_BOOTM ' not in output, output
    output = run(fit=None, fdt_ok=False)
    assert 'TEST_BOOTI 0x40400000\n' in output, output
    output = run(fit=None, fdt_ok=False, boot_fdt='yes')
    assert 'TEST_BOOTI ' not in output, output
    print('PASS: legacy script/Image path and required/optional-DTB handling')


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--sandbox', type=Path, required=True)
    parser.add_argument('--env', type=Path, required=True)
    args = parser.parse_args()
    check(args.sandbox.resolve(), args.env.resolve())
