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

from pathlib import Path
import subprocess

# Keep the SPIR-V filenames in sync with decompression_shaders.h.
SHADERS = {
    "astc": "Astc",
    "astc_to_rgb": "AstcToRgb",
    "astc_to_bc3": "AstcToBc3",
    "eac_r11_snorm": "EacR11Snorm",
    "eac_r11_unorm": "EacR11Unorm",
    "eac_rg11_snorm": "EacRG11Snorm",
    "eac_rg11_unorm": "EacRG11Unorm",
    "etc2_rgb8": "Etc2RGB8",
    "etc2_rgba8": "Etc2RGBA8",
}


def main():
    root = Path(__file__).resolve().parent
    (root / "compiled").mkdir(exist_ok=True)
    for source, name in SHADERS.items():
        for dim in range(1, 4):
            # On NVIDIA the unoptimized 2D ETC2 pipelines can use tens of MiB of GPU memory.
            optimize = dim == 2 and source in ("etc2_rgb8", "etc2_rgba8")
            output = f"compiled/{name}_{dim}D.inl"
            cmd = ["glslc", f"-DDIM={dim}", "--target-env=vulkan1.1", "-mfmt=num"]
            if optimize:
                cmd.append("-O")
            cmd.extend([f"{source}.comp", "-o", output])
            print("Executing:", *cmd)
            subprocess.run(cmd, cwd=root, check=True)


if __name__ == "__main__":
    main()
