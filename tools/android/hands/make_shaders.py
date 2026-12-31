"""The pictures of the controllers in the hands ([vr] hand_model): hand.vert, card.vert, hand.frag, flat.frag, card.frag, tile.vert, tile.frag -> runtime/src/os/hand_shaders.inc, compiled and checked.
Run: python3 -I tools/android/hands/make_shaders.py   (needs glslangValidator and spirv-val; the .inc is committed)"""
import os, struct, subprocess, tempfile
here = os.path.dirname(os.path.abspath(__file__)); out = '// Written by tools/android/hands/make_shaders.py\n'
common = open(f'{here}/hand.glsl').read()
for name in ('hand.vert', 'card.vert', 'hand.frag', 'flat.frag', 'card.frag', 'tile.vert', 'tile.frag'):
    with tempfile.TemporaryDirectory() as t:
        src = f'{t}/{name}'; open(src, 'w').write('#version 450\n' + common + open(f'{here}/{name}').read())
        subprocess.run(['glslangValidator', '-V', '--target-env', 'vulkan1.1', '-o', f'{t}/s', src], check=True)
        subprocess.run(['spirv-val', '--target-env', 'vulkan1.1', f'{t}/s'], check=True)
        b = open(f'{t}/s', 'rb').read()
    w = struct.unpack(f'<{len(b) // 4}I', b)
    out += f'constexpr uint32_t k_{name.replace(".", "_")}[] = {{\n' + ''.join('    ' + ', '.join(f'0x{x:x}' for x in w[i:i + 16]) + ',\n' for i in range(0, len(w), 16)) + '};\n'
open(f'{here}/../../../runtime/src/os/hand_shaders.inc', 'w').write(out)
