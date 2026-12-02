# Third-party components

The Tlender's own code is licensed under the **GNU GPL v3 or later** (`LICENSE`, with the additional permission in
`LICENSE-EXCEPTION.md`). The components below keep their own licenses; each one's license text is next to it.

## In this repository (built into the Tlender)

| Component | Where | License |
|---|---|---|
| Dear ImGui | `external/cimgui/imgui` | MIT |
| cimgui | `external/cimgui` | MIT |
| GLFW 3.4 | `external/glfw` | zlib/libpng |
| Intel Open Image Denoise 2.5.1 (binaries) and oneTBB | `external/oidn` | Apache 2.0 (`external/oidn/doc`) |
| zstd (decoder) | `external/zstd` | BSD (`licenses/zstd-LICENSE.txt`) |
| ONNX Runtime C API headers | `external/sam2/include` | MIT |

## Downloaded by a script (not in this repository)

| Component | Script | License |
|---|---|---|
| NVIDIA DLSS / NGX SDK | `tools/fetch_dlss.ps1` | NVIDIA RTX SDKs license (proprietary; see `LICENSE-EXCEPTION.md`) |
| ONNX Runtime (DirectML build) | `tools/fetch_sam2.ps1` | MIT |
| Microsoft DirectML | `tools/fetch_sam2.ps1` | Microsoft Software License Terms (redistributable in applications) |
| SAM 2.1 weights (Meta), exported to ONNX | `tools/fetch_sam2.ps1` | Apache 2.0 |
| Google ARCore SDK (Android) | `tools/fetch_arcore.ps1` | Google's ARCore SDK terms |
| Video mocap model weights | `tools/fetch_mocap_models.ps1` and the motion engine's installer | each model's own license (shown in the app's model manager) |

Also used at build time: the Vulkan SDK (LunarG, Apache 2.0) and, for Tlender Mobile, the Android SDK/NDK.

## The video motion engine (`mocap_engine/`)

`mocap_engine/` is the motion-capture engine the Tlender starts as a **separate process** (Python). It is based on
**RGB MoCap** (MIT, `mocap_engine/LICENSE`). Its `third_party/` folder carries research code with very different
licenses. **Some of them forbid commercial use**: anyone who reuses that part of the code must follow them.

| Component | License | Commercial use |
|---|---|---|
| GVHMR | Zhejiang University license: education, research and non-profit only | **No** |
| ExMR, FootMR (derived from GVHMR) | the same terms as GVHMR | **No** |
| FlowHMR | Apache 2.0 | yes |
| FlowHMR `third_party/vggt-omega` | FAIR Noncommercial Research License v1 | **No** |
| SAM 3D Body (in ExMR and FlowHMR) | SAM License (Meta) | per the SAM License |
| DINOv3 (in ExMR and FlowHMR) | DINOv3 License (Meta) | per the DINOv3 License |
| Sapiens2 (in ExMR) | Sapiens2 License (Meta) | per the Sapiens2 License |
| fast-sam-3d-body | MIT | yes |
| YOLOX | Apache 2.0 | yes |
| HaMeR, HandFlow | MIT | yes |
| HTD-Refine | GNU AGPL v3 | yes, under the AGPL |
| manopth | GNU GPL v3 | yes, under the GPL |
| KimodoMotionCorrection (and its prebuilt `.pyd`) | Apache 2.0 | yes |
| OSNet | MIT | yes |
| character import: io_scene_vrm | MIT or GPL v3 | yes |
| character import: mmd_tools | GNU GPL v3 | yes, under the GPL |
| character import: OpenCC | Apache 2.0 | yes |
| UE5 mannequin skeleton reference | data derived from Epic Games' template, see `third_party/ue5_mannequin/NOTICE.md` | per the Unreal Engine EULA |
| three.js (FlowHMR web viewer) | MIT | yes |

No body-model files (SMPL, SMPL-X, MANO) and no network weights are kept in this repository. The engine's installer
downloads what each model needs from its authors' own repositories, on the user's computer, and the models that need
registration (such as SMPL-X) are left to the user.

## Blender

The Tlender is an independent program inspired by Blender and compatible with its files. It is not affiliated with or
endorsed by the Blender Foundation. "Blender" is a trademark of the Blender Foundation.
