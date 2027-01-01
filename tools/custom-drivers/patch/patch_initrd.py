import sys, os
sys.path.insert(0, r'C:\Users\user\m27')
from cpiopatch import Patcher

KEXT = r'C:\Users\user\Downloads\anathema-installer-v0.1.5\anathema-installer-v0.1.5\tools\m27\kext'
new = {}
# 1. the modified collection builder
new['opt/anathema/anathema-core'] = (0o100755, open(r'C:\Users\user\Downloads\anathema-installer-v0.1.5\anathema-installer-v0.1.5\target\x86_64-unknown-linux-musl\release\anathema-core','rb').read())
# 2. the three driver stacks the release did not carry
for k in ('AnathemaXe', 'AnathemaBTFirmware', 'AnathemaUSBTrackpad'):
    base = f'opt/anathema/assets/{k}.kext'
    new[base] = (0o040755, b'')
    new[base + '/Contents'] = (0o040755, b'')
    new[base + '/Contents/MacOS'] = (0o040755, b'')
    new[base + '/Contents/Info.plist'] = (0o100644, open(os.path.join(KEXT, k, 'Info.plist'), 'rb').read())
    new[base + f'/Contents/MacOS/{k}'] = (0o100755, open(os.path.join(KEXT, k, f'{k}.kext', 'Contents', 'MacOS', k), 'rb').read())

p = Patcher(r'out\initrd.cpio')
size = p.emit_all(r'out\initrd-new.cpio', new)
print('new cpio', size, 'bytes; entries now', len(p.items) + sum(1 for n in new if not p.find(n)))
