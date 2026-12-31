# Makes addresses64.comp.spvasm from glslang's addresses64.comp: wide_case's OpSwitch on int(key)
# switches on key itself, its literals -1, 1, 2, 3 made (k << 36) - 1 (GLSL takes no 64-bit case
# labels). usage: python3 addresses64_switch.py IN.spvasm OUT.spvasm
import re, sys
text = open(sys.argv[1]).read()
switches = re.findall(r'^\s*OpSwitch (%\S+) (%\S+) -1 (%\S+) 1 (%\S+) 2 (%\S+) 3 (%\S+)$', text, re.M)
assert len(switches) == 1, switches
selector = switches[0][0]
converted = re.findall(r'^\s*' + re.escape(selector) + r' = OpSConvert %int (%\S+)$', text, re.M)
assert len(converted) == 1, converted
wide = converted[0]
_, default, c0, c1, c2, c3 = switches[0]
text = re.sub(r'OpSwitch ' + re.escape(selector) + r' .*$',
              f'OpSwitch {wide} {default} -1 {c0} {(1 << 36) - 1} {c1} {(2 << 36) - 1} {c2} {(3 << 36) - 1} {c3}', text, count=1, flags=re.M)
open(sys.argv[2], 'w').write(text)
