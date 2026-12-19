"""Build the single-variable Earth-test control for a 22-degree ice halo.

Uses an existing Unix Makefiles build with compile_commands.json. The control
and its shaders are generated under build/celestial-appearance/ice-control.
The normal source tree, shaders, libraries and executable are left intact.
"""
import argparse
import concurrent.futures
import json
import shlex
import shutil
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
SHADER_ENTRIES = (
    'native_voxel_cloud_frag', 'native_voxel_cloud_trace_frag',
    'native_voxel_cloud_guide_frag', 'native_voxel_cloud_guided_frag',
    'native_voxel_ocean_sky_comp',
)


def build_control(build):
    work = build / 'celestial-appearance/ice-control'
    work.mkdir(parents=True, exist_ok=True)
    shaders = work / 'viewport'
    shutil.copytree(ROOT / 'shaders/viewport', shaders, dirs_exist_ok=True)
    shutil.copyfile(ROOT / 'shaders/earth_atmosphere_optics.glsl', work / 'earth_atmosphere_optics.glsl')
    volumetric_shader = shaders / 'native_voxel_volume_cloud.glsl'
    source = volumetric_shader.read_text()
    baseline = 'const float nativeCloudIceHaloShare=.036;'
    if source.count(baseline) != 1:
        raise RuntimeError('The production ice-scattering share changed. Confirm the experimental control.')
    volumetric_shader.write_text(source.replace(baseline, 'const float nativeCloudIceHaloShare=0.;'))

    rendering = build / 'lib/rendering'
    makefile = rendering / 'CMakeFiles/vsgraysim_voxel_vulkan.dir/build.make'
    commands = makefile.read_text().splitlines()

    def compile_shader(entry):
        line = next(line for line in commands if f' --vn {entry} ' in line)
        command = shlex.split(line.split(' && ', 1)[1])
        command[command.index('-o') + 1] = str(work / f'{entry}.h')
        command[-1] = str(shaders / Path(command[-1]).name)
        subprocess.run(command, check=True)

    with concurrent.futures.ThreadPoolExecutor() as pool:
        list(pool.map(compile_shader, SHADER_ENTRIES))

    database = json.loads((build / 'compile_commands.json').read_text())

    def compile_binding(name):
        source = next(entry for entry in database if Path(entry['file']).name == name + '.cpp'
                      and 'vsgraysim_voxel_vulkan.dir/' in entry['command'])
        output = work / f'{name}.cpp.o'
        command = shlex.split(source['command'])
        command.insert(1, '-I' + str(work))
        command[command.index('-o') + 1] = str(output)
        subprocess.run(command, cwd=source['directory'], check=True)
        return str(output)

    with concurrent.futures.ThreadPoolExecutor() as pool:
        objects = list(pool.map(compile_binding, ('NativeVoxelRenderer', 'NativeOceanSky')))
    library = work / 'libvsgraysim_voxel_vulkan.a'
    shutil.copyfile(rendering / library.name, library)
    subprocess.run(['ar', 'rs', str(library), *objects], check=True)
    gui = build / 'gui'
    command = shlex.split((gui / 'CMakeFiles/sim_earth_gui_tests.dir/link.txt').read_text())
    output = work / 'earth-no-ice'
    command[command.index('-o') + 1] = str(output)
    command[command.index('../lib/rendering/' + library.name)] = str(library)
    subprocess.run(command, cwd=gui, check=True)
    return output


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--build', type=Path, default=ROOT / 'build')
    print(build_control(parser.parse_args().build.resolve()))
