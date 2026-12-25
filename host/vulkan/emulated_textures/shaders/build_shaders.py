# Copyright (C) 2022 The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#      http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.

import argparse
from pathlib import Path
import subprocess

# This script compiles the image decompression shaders.
# glslc must be in the path for this script to work

# The list of (shader source name, compiled output prefix) pairs
shaders = [
    ("astc", "Astc"),
    ("astc_to_rgb", "AstcToRgb"),
    ("astc_to_bc3", "AstcToBc3"),
    ("astc_to_bc7", "AstcToBc7"),
    ("eac_r11_snorm", "EacR11Snorm"),
    ("eac_r11_unorm", "EacR11Unorm"),
    ("eac_rg11_snorm", "EacRG11Snorm"),
    ("eac_rg11_unorm", "EacRG11Unorm"),
    ("etc2_rgb8", "Etc2RGB8"),
    ("etc2_rgba8", "Etc2RGBA8"),
]

def main():
    parser = argparse.ArgumentParser(description="Build gfxstream decompression shader headers.")
    parser.add_argument("--only", action="append", choices=[name for name, _ in shaders],
                        help="Build just this shader; may be supplied more than once.")
    parser.add_argument("--dimension", type=int, action="append", choices=(1, 2, 3),
                        help="Build just this image dimension; may be repeated.")
    parser.add_argument("--glslc", default="glslc", help="Path to the GLSL compiler on the host.")
    parser.add_argument("--output-dir", type=Path,
                        help="Write headers here instead of the source tree's compiled directory.")
    args = parser.parse_args()
    source_dir = Path(__file__).resolve().parent
    output_dir = args.output_dir.resolve() if args.output_dir else source_dir / "compiled"
    output_dir.mkdir(parents=True, exist_ok=True)
    glslc = str(Path(args.glslc).resolve()) if Path(args.glslc).is_file() else args.glslc

    # Keep the original format-all behavior of an unfiltered invocation. A targeted
    # rebuild must not rewrite unrelated source or require clang-format on Windows.
    if not (args.only or args.dimension or args.output_dir):
        paths = sorted([*source_dir.glob("*.comp"), *source_dir.glob("*.glsl")])
        subprocess.run(["clang-format", "-i", *(p.name for p in paths)],
                       cwd=source_dir, check=True)

    for name, prefix in shaders:
        if args.only and name not in args.only:
            continue
        default_dimensions = (2,) if name in ("astc_to_bc3", "astc_to_bc7") else (1, 2, 3)
        for dim in dict.fromkeys(args.dimension or default_dimensions):
            cmd = [glslc, f"-DDIM={dim}", "--target-env=vulkan1.1", "-mfmt=num"]
            if dim == 2 and name in ("etc2_rgb8", "etc2_rgba8"):
                # Optimize only the two measured 2D ETC2 shaders (ModAVD/ModAVD#705).
                cmd.append("-O")
            cmd += [f"{name}.comp", "-o", str(output_dir / f"{prefix}_{dim}D.inl")]
            print(subprocess.list2cmdline(cmd), flush=True)
            subprocess.run(cmd, cwd=source_dir, check=True)


if __name__ == "__main__":
    main()
