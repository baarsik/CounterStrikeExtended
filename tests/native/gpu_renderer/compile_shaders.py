"""Build the Direct3D 12 and Vulkan versions of the test shaders, or check that the committed ones are current.

This runs tools/compile_hlsl_shaders.py on shaders/hlsl/ with the production bindings.hlsli beside it and takes the same
arguments. Run it for both formats after changing a shader here or bindings.hlsli:

    python tests/native/gpu_renderer/compile_shaders.py --format dxbc --compiler <fxc.exe>
    python tests/native/gpu_renderer/compile_shaders.py --format spirv --compiler <dxc.exe>
"""
from pathlib import Path
import shutil
import sys
import tempfile

SUITE = Path(__file__).resolve().parent
sys.path.insert(0, str(SUITE.parents[2] / 'tools'))
import compile_hlsl_shaders as tool

FAMILIES = {
    'depth_read': ['DepthReadVertex', 'ReadDepthSamplesFragment', 'ReadDepthSingleFragment',
                   'BlendDepthSamplesFragment', 'BlendDepthSingleFragment'],
}


def main():
    generated = SUITE / 'shaders' / 'generated'
    with tempfile.TemporaryDirectory() as scratch:
        # The tool looks for every source below one directory.
        sources = Path(scratch).resolve()
        shutil.copytree(SUITE / 'shaders' / 'hlsl', sources / 'hlsl')
        shutil.copy(tool.SHADERS / 'hlsl' / 'bindings.hlsli', sources / 'hlsl')
        tool.SHADERS = sources
        tool.FAMILIES = FAMILIES
        sys.argv[1:1] = ['--output-directory', str(generated)]
        tool.main()


if __name__ == '__main__':
    main()
