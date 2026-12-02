SAM 2 for the rotoscoping (src/roto_sam.c), all optional: without bin/ the automatic rotoscoping uses its own path.

include/onnxruntime_c_api.h  ONNX Runtime 1.24.4 C API header (Microsoft, MIT: LICENSE-ONNXRuntime.txt), as published in
                             the NuGet package Microsoft.ML.OnnxRuntime.DirectML 1.24.4. Nothing is linked: the DLL is
                             loaded at run time.
bin/ (not in git)            from tools/fetch_sam2.ps1 (SHA-256 of every download checked, Microsoft's signature on the DLLs):
  onnxruntime.dll, onnxruntime_providers_shared.dll   Microsoft.ML.OnnxRuntime.DirectML 1.24.4 (nuget.org; the DirectML
                             build of the ONNX Runtime is published there, not in the GitHub release zips)
  DirectML.dll               Microsoft.AI.DirectML 1.15.4 (nuget.org; redistributable in applications for Windows:
                             LICENSE-DirectML.txt)
  sam2_*.onnx, sam2_consts.bin, sam2_model.txt
                             SAM 2.1 (Meta, Apache 2.0: LICENSE-SAM2.txt), the official checkpoint from
                             dl.fbaipublicfiles.com/segment_anything_2/092824/ exported by tools/sam2_export.py with the
                             official code (github.com/facebookresearch/sam2, commit 2b90b9f). The repository has no ONNX
                             export of its own; the script wraps its modules and checks every model against them.
The licenses and third-party notices go with the files (CMake copies bin/ into sam2/ next to the executables;
tools/make_dist.ps1 puts sam2/ and these texts in the package).
