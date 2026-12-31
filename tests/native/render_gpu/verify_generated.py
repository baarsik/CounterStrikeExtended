"""Verify the committed DXBC and SPIR-V shaders by reflection: bindings, uniform blocks, inputs and stage links.

Reads the modules out of the generated headers, so it needs neither a shader compiler nor a disassembler.
"""
import argparse
from pathlib import Path
import re
import struct

ROOT = Path(__file__).resolve().parents[3]
NATIVE = ROOT / 'src' / 'engine' / 'render' / 'native'

LEGACY_VERTEX_BYTES = 384
LEGACY_FRAGMENT_BYTES = 240
EFFECT_BYTES = 208
BLIT_BYTES = 16
SMOKE_BYTES = 144
SMOKE_FOG_BYTES = 48
FOG_SURFACE_BYTES = 64
FOG_FILL_BYTES = 224
OCCLUSION_BYTES = 96
BLOOM_BYTES = 96
FOG_GRIDS = ['3D', '3D', '3D']  # Of the view, of the sun and of the sky, as fog_grid.hlsli declares them

# Component counts of the vertex attributes in location order, as the pipelines in gpu_session.cpp and
# radar_renderer_gpu_resources.cpp declare them.
VERTEX_INPUTS = {
    'LegacyVertex': [4, 4, 4, 4, 4],
    'LegacyWorldVertex': [3, 2, 2],
    'LegacySingleTextureVertex': [4, 4, 4],
    'LegacyCompactSingleTextureVertex': [3, 4, 2],
    'RadarVertex': [2, 4, 4, 4, 4, 4],
    'GlassVertex': [2, 4, 4, 4, 4, 4],
    'BlitVertex': [],
    'SmokeVertex': [],
    'FogSkyVertex': [3],
    'FogVertex': [],
    'OcclusionVertex': [],
    'BloomVertex': [],
    'BloomLampVertex': [2, 4, 4, 4],
}
LEGACY_VERTEX_SHADERS = {entry for entry in VERTEX_INPUTS if entry.startswith('Legacy')}
# Component counts passed from the vertex to the fragment stage, in location order.
LEGACY_LINK = [4, 4, 4, 4, 1]
EFFECT_LINK = [2, 4, 4, 4, 4, 4]
GLASS_LINK = [2, 2]
BLIT_LINK = [2]
SMOKE_LINK = []
FOG_LINK = []
FOG_SKY_LINK = [1]
OCCLUSION_LINK = []
BLOOM_LINK = []
BLOOM_LAMP_LINK = [4, 4, 4]


def catalog():
    """Stage, sampler count and uniform buffer count of every entry in the C++ catalog."""
    text = (NATIVE / 'gpu_shader_catalog.cpp').read_text(encoding='utf-8')
    rows = re.findall(r'SHADER\((\w+), \w+, (VERTEX|FRAGMENT), (\d+), (\d+)\)', text)
    return {name: (stage, int(samplers), int(uniforms)) for name, stage, samplers, uniforms in rows}


def modules(name, symbol):
    found = {}
    for path in sorted((NATIVE / 'shaders' / 'generated').glob(name + '_*.h')):
        for entry, body in re.findall(symbol + r'(\w+)\[\] = \{(.*?)\};', path.read_text(encoding='utf-8'), re.DOTALL):
            assert entry not in found, entry + ' appears twice'
            found[entry] = bytes(int(value, 16) for value in re.findall(r'0x[0-9a-f]{2}', body))
    return found


def uniform_blocks(entry):
    """Sizes of the uniform blocks that an entry may use, in slot order."""
    if entry.startswith('Legacy'):
        if entry.endswith('Vertex'):
            return [LEGACY_VERTEX_BYTES]
        return [LEGACY_FRAGMENT_BYTES, FOG_SURFACE_BYTES, FOG_FILL_BYTES]
    if entry.startswith('Smoke'):
        return [SMOKE_BYTES, SMOKE_FOG_BYTES, FOG_FILL_BYTES]
    if entry.startswith('Fog'):
        return [FOG_FILL_BYTES]
    if entry.startswith('Occlusion'):
        return [OCCLUSION_BYTES, SMOKE_FOG_BYTES, FOG_FILL_BYTES]
    if entry.startswith('Bloom'):
        return [BLOOM_BYTES, SMOKE_FOG_BYTES, FOG_FILL_BYTES]
    return [BLIT_BYTES] if entry.startswith('Blit') else [EFFECT_BYTES]


def link(entry):
    if entry.startswith('Legacy'):
        return LEGACY_LINK
    if entry.startswith('Glass'):
        return GLASS_LINK
    if entry.startswith('Smoke'):
        return SMOKE_LINK
    if entry.startswith('Fog'):
        return FOG_SKY_LINK if entry.startswith('FogSky') else FOG_LINK
    if entry.startswith('Occlusion'):
        return OCCLUSION_LINK
    if entry.startswith('Bloom'):
        return BLOOM_LAMP_LINK if 'Lamp' in entry else BLOOM_LINK
    return BLIT_LINK if entry.startswith('Blit') else EFFECT_LINK


def words(data):
    return struct.unpack('<%dI' % (len(data) // 4), data)


def text_at(data, offset):
    return data[offset:data.index(b'\0', offset)].decode()


# D3D_SHADER_INPUT_TYPE and D3D_SRV_DIMENSION.
UNIFORM, TEXTURE = 0, 2
DXBC_DIMENSIONS = {4: '2D', 5: '2DArray', 6: '2DMS', 8: '3D'}


def dxbc_signature(chunk):
    """Semantic, index, register and component count of each element, without system values."""
    elements = []
    for index in range(struct.unpack_from('<I', chunk)[0]):
        name, semantic, system, _, register, masks = struct.unpack_from('<6I', chunk, 8 + index * 24)
        if system == 0 and text_at(chunk, name) == 'TEXCOORD':
            elements.append((semantic, register, bin(masks & 0xF).count('1')))
    return elements


def reflect_dxbc(data):
    """Bindings as (kind, register, space), block sizes, and the signatures of one Shader Model 5.1 container."""
    assert data[:4] == b'DXBC' and struct.unpack_from('<I', data, 24)[0] == len(data)
    count = struct.unpack_from('<I', data, 28)[0]
    chunks = {}
    for offset in struct.unpack_from('<%dI' % count, data, 32):
        size = struct.unpack_from('<I', data, offset + 4)[0]
        chunks[data[offset:offset + 4]] = data[offset + 8:offset + 8 + size]
    resources = chunks[b'RDEF']
    buffers, buffer_offset, bindings, binding_offset, version = struct.unpack_from('<5I', resources)
    assert version & 0xFFFF == 0x0501, 'not Shader Model 5.1'
    kinds = {UNIFORM: 'uniform', TEXTURE: 'texture', 3: 'sampler'}
    bound, dimensions, slots = [], {}, {}
    for index in range(bindings):
        row = struct.unpack_from('<10I', resources, binding_offset + index * 40)
        assert row[6] == 1, 'resource arrays are not used'
        bound.append((kinds[row[1]], row[5], row[8]))
        if row[1] == TEXTURE:
            dimensions[row[5]] = DXBC_DIMENSIONS[row[3]]
        elif row[1] == UNIFORM:
            slots[text_at(resources, row[0])] = row[5]
    sizes = {}
    for index in range(buffers):
        name, _, _, size, _, _ = struct.unpack_from('<6I', resources, buffer_offset + index * 24)
        sizes[slots[text_at(resources, name)]] = size
    program = chunks.get(b'SHEX') or chunks[b'SHDR']
    stage = {0: 'FRAGMENT', 1: 'VERTEX'}[struct.unpack_from('<I', program)[0] >> 16]
    return {'stage': stage, 'bindings': sorted(bound), 'blocks': [sizes[slot] for slot in sorted(sizes)],
            'dimensions': [dimensions[slot] for slot in sorted(dimensions)],
            'inputs': dxbc_signature(chunks[b'ISGN']), 'outputs': dxbc_signature(chunks[b'OSGN'])}


class Spirv:
    """The few parts of a SPIR-V module that describe its interface."""

    NAME, ENTRY, DECORATE, MEMBER_DECORATE = 5, 15, 71, 72
    VARIABLE, INT, FLOAT, VECTOR, MATRIX, ARRAY = 59, 21, 22, 23, 24, 28
    STRUCT, POINTER, CONSTANT, IMAGE, SAMPLER, SAMPLED_IMAGE = 30, 32, 43, 25, 26, 27
    LOCATION, BINDING, SET, OFFSET, ARRAY_STRIDE, MATRIX_STRIDE = 30, 33, 34, 35, 6, 7
    BUILTIN, FLAT, NO_CONTRACTION = 11, 14, 42
    EXTENSION, CAPABILITY, STORE = 10, 17, 62
    # Shader, ImageQuery and DerivativeControl, which every Vulkan 1.0 device accepts.
    CORE_CAPABILITIES = {1, 50, 51}
    # FAdd, FSub, FMul, VectorTimesScalar, VectorTimesMatrix, MatrixTimesVector and Dot.
    CONTRACTIBLE = {129, 131, 133, 142, 144, 145, 148}

    def __init__(self, data):
        code = words(data)
        assert code[0] == 0x07230203 and code[1] == 0x00010000, 'not SPIR-V 1.0'
        self.decorations, self.members, self.types, self.constants = {}, {}, {}, {}
        self.variables, self.entries, self.opcodes = [], [], []
        position = 5
        while position < len(code):
            size, opcode = code[position] >> 16, code[position] & 0xFFFF
            row = code[position + 1:position + size]
            position += size
            self.opcodes.append((opcode, row))
            if opcode == self.ENTRY:
                name = struct.pack('<%dI' % (len(row) - 2), *row[2:]).split(b'\0')[0].decode()
                self.entries.append(({0: 'VERTEX', 4: 'FRAGMENT'}[row[0]], name))
            elif opcode == self.DECORATE:
                self.decorations.setdefault(row[0], {})[row[1]] = row[2] if len(row) > 2 else None
            elif opcode == self.MEMBER_DECORATE:
                self.members.setdefault((row[0], row[1]), {})[row[2]] = row[3] if len(row) > 3 else None
            elif opcode == self.VARIABLE:
                self.variables.append((row[1], row[0], row[2]))
            elif opcode == self.CONSTANT:
                self.constants[row[1]] = row[2]
            elif self.INT <= opcode <= self.POINTER:
                self.types[row[0]] = (opcode, row[1:])

    def size(self, kind):
        opcode, row = self.types[kind]
        if opcode in (self.INT, self.FLOAT):
            return 4
        if opcode == self.VECTOR:
            return 4 * row[1]
        if opcode == self.ARRAY:
            return self.constants[row[1]] * self.decorations[kind][self.ARRAY_STRIDE]
        assert opcode == self.STRUCT
        last = len(row) - 1
        member = self.members[kind, last]
        if self.types[row[last]][0] == self.MATRIX:
            return member[self.OFFSET] + 4 * member[self.MATRIX_STRIDE]
        return member[self.OFFSET] + self.size(row[last])

    def components(self, kind):
        opcode, row = self.types[kind]
        return row[1] if opcode == self.VECTOR else 1

    def dimension(self, kind):
        opcode, row = self.types[kind]
        if opcode == self.SAMPLED_IMAGE:
            _, row = self.types[row[0]]
        dimension, _, layers, samples = row[1:5]
        return {1: '2D', 2: '3D'}[dimension] + ('Array' if layers else '') + ('MS' if samples else '')

    def check_environment(self):
        """SDL creates a Vulkan 1.0 device without optional shader extensions."""
        used = {row[0] for opcode, row in self.opcodes if opcode == self.CAPABILITY}
        assert used <= self.CORE_CAPABILITIES, ('optional SPIR-V capabilities', used - self.CORE_CAPABILITIES)
        assert not any(opcode == self.EXTENSION for opcode, _ in self.opcodes), 'SPIR-V extensions'

    def position_arithmetic(self):
        """Ids of the operations behind the clip position that a driver could otherwise fuse."""
        results = {row[1]: (opcode, row[2:]) for opcode, row in self.opcodes if len(row) > 2 and opcode > self.STORE}
        position, = [name for name, marks in self.decorations.items() if marks.get(self.BUILTIN) == 0]
        pending = [row[1] for opcode, row in self.opcodes if opcode == self.STORE and row[0] == position]
        seen = set()
        while pending:
            name = pending.pop()
            if name in results and name not in seen:
                seen.add(name)
                pending += results[name][1]
        return [name for name in seen if results[name][0] in self.CONTRACTIBLE]

    def reflect(self):
        result = {'bindings': [], 'inputs': [], 'outputs': [], 'flat': []}
        blocks, dimensions = {}, {}
        (result['stage'], result['entry']), = self.entries
        for variable, pointer, storage in self.variables:
            kind = self.types[pointer][1][1]
            opcode = self.types[kind][0]
            marks = self.decorations.get(variable, {})
            if self.SET in marks:
                names = {self.STRUCT: 'uniform', self.SAMPLED_IMAGE: 'combined', self.IMAGE: 'texture',
                         self.SAMPLER: 'sampler'}
                result['bindings'].append((names[opcode], marks[self.BINDING], marks[self.SET]))
                if opcode == self.STRUCT:
                    blocks[marks[self.BINDING]] = self.size(kind)
                elif opcode in (self.SAMPLED_IMAGE, self.IMAGE):
                    dimensions[marks[self.BINDING]] = self.dimension(kind)
            elif self.LOCATION in marks:
                target = result['inputs'] if storage == 1 else result['outputs']
                target.append((marks[self.LOCATION], marks[self.LOCATION], self.components(kind)))
                if self.FLAT in marks:
                    result['flat'].append(marks[self.LOCATION])
        for name in ('bindings', 'inputs', 'outputs'):
            result[name].sort()
        result['blocks'] = [blocks[slot] for slot in sorted(blocks)]
        result['dimensions'] = [dimensions[slot] for slot in sorted(dimensions)]
        return result


def expected_bindings(stage, samplers, uniforms, combined):
    space = 0 if stage == 'VERTEX' else 2
    if combined:
        bindings = [('combined', slot, space) for slot in range(samplers)]
    else:
        bindings = [(kind, slot, space) for kind in ('sampler', 'texture') for slot in range(samplers)]
    return sorted(bindings + [('uniform', slot, space + 1) for slot in range(uniforms)])


def expected_dimensions(entry, samplers):
    """The view grid and the two light grids of the map stand in the last three slots of everything that reads fog.

    The sky reads the view grid alone, and the pass that lights the view grid has the grids of the map in its first two
    slots. Ambient occlusion reads the depth of the scene in the first slot, the lamps of bloom in the second.
    """
    if entry == 'FogLight':
        return ['3D', '3D', '2D']
    if entry == 'LegacySkyFragmentFog':
        return ['2D'] * (samplers - 1) + ['3D']
    if entry.startswith('Legacy') and entry.endswith('Fog'):
        return ['2D'] * (samplers - len(FOG_GRIDS)) + FOG_GRIDS
    if entry.startswith('Occlusion'):
        dimensions = ['2D'] * samplers
        if 'Sample' in entry:
            dimensions[0] = '2DMS'
        if entry.endswith('Fog'):
            dimensions[-len(FOG_GRIDS):] = FOG_GRIDS
        return dimensions
    if entry.startswith('Bloom') and 'Lamps' in entry:
        return ['2D', '2DMS' if entry.endswith('Samples') else '2D', '2D', *FOG_GRIDS][:samplers]
    return ['2D'] * samplers


def check_common(entry, info, row, combined):
    stage, samplers, uniforms = row
    assert info['stage'] == stage, (entry, info['stage'])
    expected = expected_bindings(stage, samplers, uniforms, combined)
    if entry.startswith(('Smoke', 'Fog', 'Occlusion', 'Bloom')):
        # Many of their textures are read with Load, which leaves their samplers out of DXBC.
        expected = [binding for binding in expected if binding[0] != 'sampler' or binding in info['bindings']]
    assert info['bindings'] == expected, (entry, info['bindings'], expected)
    assert info['blocks'] == uniform_blocks(entry)[:uniforms], (entry, info['blocks'])
    if entry.startswith(('Legacy', 'Fog', 'Occlusion', 'Bloom')):
        assert info['dimensions'] == expected_dimensions(entry, samplers), (entry, info['dimensions'])
    if entry.startswith('SmokeComposite') and entry.endswith('Fog'):
        assert info['dimensions'][-len(FOG_GRIDS):] == FOG_GRIDS, (entry, info['dimensions'])


def check_locations(entry, elements, expected):
    """Every location in use must exist and have the declared width; compilers may drop unread fragment inputs."""
    for location, _, components in elements:
        assert location < len(expected) and components == expected[location], (entry, elements, expected)


def verify_dxbc(rows):
    blobs = modules('dxbc', 'kDxbc')
    assert set(blobs) == set(rows), set(blobs) ^ set(rows)
    for entry, data in blobs.items():
        info = reflect_dxbc(data)
        check_common(entry, info, rows[entry], False)
        # Direct3D links the stages by register, so both signatures must list every field in the same order.
        if info['stage'] == 'VERTEX':
            assert [(item[0], item[2]) for item in info['inputs']] == list(enumerate(VERTEX_INPUTS[entry])), entry
            linked = info['outputs']
        else:
            linked = info['inputs']
        assert [(item[0], item[2]) for item in linked] == list(enumerate(link(entry))), (entry, linked)
        layout = verify_dxbc.registers.setdefault(tuple(link(entry)), linked)
        assert linked == layout, (entry, 'stage registers differ', linked, layout)
        print('dxbc ', entry, info['bindings'], info['blocks'])
    return len(blobs)


verify_dxbc.registers = {}


def verify_spirv(rows):
    blobs = modules('spirv', 'kSpirv')
    assert set(blobs) == set(rows), set(blobs) ^ set(rows)
    for entry, data in blobs.items():
        module = Spirv(data)
        module.check_environment()
        info = module.reflect()
        assert info['entry'] == entry, (entry, info['entry'])
        check_common(entry, info, rows[entry], True)
        if info['stage'] == 'VERTEX':
            check_locations(entry, info['inputs'], VERTEX_INPUTS[entry])
            check_locations(entry, info['outputs'], link(entry))
            assert len(info['outputs']) == len(link(entry)), (entry, info['outputs'])
        else:
            check_locations(entry, info['inputs'], link(entry))
        if entry in LEGACY_VERTEX_SHADERS:
            # Surfaces drawn again with another layout need the same depth to the last bit.
            fused = [name for name in module.position_arithmetic()
                     if Spirv.NO_CONTRACTION not in module.decorations.get(name, {})]
            assert module.position_arithmetic() and not fused, (entry, 'position arithmetic may be fused', fused)
        if entry == 'GlassFragment':
            assert info['flat'] == [1], 'the glass measurement must not be interpolated'
        print('spirv', entry, info['bindings'], info['blocks'])
    return len(blobs)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.parse_args()
    rows = catalog()
    assert len(rows) == 83, 'could not read the catalog'
    print('PASS', verify_dxbc(rows), 'DXBC and', verify_spirv(rows), 'SPIR-V modules match the catalog')


if __name__ == '__main__':
    main()
