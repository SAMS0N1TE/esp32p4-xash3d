"""Compare generated baseline and fused software shading on the host."""

import argparse
import importlib.util
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile


def extract_lighting(generator, source, output, name, fuse_light_rb):
    output.mkdir()
    generator.compact_blending(source, output)
    shutil.copyfile(source / "r_polyse.c", output / "r_polyse.c")
    generator.compact_lighting(source, output, fuse_light_rb)
    header = (output / "r_local.h").read_text(encoding="utf-8")
    blit = (output / "r_glblit.c").read_text(encoding="utf-8")
    init_start = blit.index("\t// The original shade table applies")
    init_end = blit.index("\t// Pack each channel into its own byte.", init_start)
    lut_fields = re.search(r"\tuint16_t +light_components\[8192\];\n\tpixel_t +light_[^;]+;", header).group()
    shade_start = header.index("static inline pixel_t R_LightPixel(")
    shade_end = header.index("\n}", shade_start) + 2
    shade = header[shade_start:shade_end].replace("R_LightPixel", f"{name}_shade")
    init = f"static void {name}_init( void )\n{{\n" + blit[init_start:init_end] + "}\n"
    return f"static struct\n{{\n{lut_fields}\n}} {name}_vid;\n" + (init + shade).replace("vid.", f"{name}_vid.")


HARNESS = """#include <stdint.h>
#include <stdio.h>

typedef uint16_t pixel_t;
#define MOVE_BIT(value, source_bit, target_bit) ((((value) >> (source_bit)) & 1u) << (target_bit))
"""


TEST = """
int main( void )
{
    baseline_init();
    fused_init();
    for( int level = 0; level < 32; level++ )
    {
        for( int source = 0; source <= UINT16_MAX; source++ )
        {
            const int light = -65536 + ( level << 8 ) + ( source & 255 );
            if( baseline_shade( source, light ) != fused_shade( source, light ))
            {
                fprintf( stderr, "Shading differs for source %04x at level %d\\n", source, level );
                return 1;
            }
        }
    }
    puts("All 2,097,152 generated packed pixel/light-level combinations matched.");
    return 0;
}
"""


def main():
    cli = argparse.ArgumentParser(description=__doc__)
    cli.add_argument("xash", type=Path)
    cli.add_argument("--cc", default="gcc")
    args = cli.parse_args()
    generator_path = Path(__file__).resolve().parents[1] / "half-life/compile_ref_soft.py"
    spec = importlib.util.spec_from_file_location("renderer_generator", generator_path)
    generator = importlib.util.module_from_spec(spec)
    sys.dont_write_bytecode = True
    spec.loader.exec_module(generator)

    source = args.xash.resolve() / "ref/soft"
    with tempfile.TemporaryDirectory(prefix="lakeshark-lighting-") as tmp:
        output = Path(tmp)
        baseline = extract_lighting(generator, source, output / "baseline", "baseline", False)
        fused = extract_lighting(generator, source, output / "fused", "fused", True)
        fixture = output / "compare.c"
        fixture.write_text("\n".join([HARNESS, baseline, fused, TEST]), encoding="utf-8")
        executable = output / "compare.exe"
        subprocess.run([args.cc, "-std=c11", "-O2", str(fixture), "-o", str(executable)], check=True)
        subprocess.run([str(executable)], check=True)


if __name__ == "__main__":
    main()
