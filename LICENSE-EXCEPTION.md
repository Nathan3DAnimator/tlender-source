# Additional permission under GNU GPL version 3, section 7

The Tlender is free software: you can redistribute it and/or modify it under the terms of the GNU General Public
License as published by the Free Software Foundation, either version 3 of the License, or (at your option) any later
version (see `LICENSE`).

As an additional permission under section 7 of the GNU GPL version 3, the copyright holders of the Tlender give you
permission to combine or link the Tlender with the following libraries, and to convey the resulting work, without the
GNU GPL applying to those libraries (the Corresponding Source of the resulting work does not need to include them):

- the **NVIDIA DLSS / NGX SDK** (headers, import library and the `nvngx_dlss*.dll` runtime), under the NVIDIA RTX SDKs
  license;
- **Microsoft DirectML** (`DirectML.dll`), under the Microsoft Software License Terms for DirectML;
- the **Google ARCore SDK** for Android.

None of these libraries is part of this repository: the scripts in `tools/` (`fetch_dlss.ps1`, `fetch_sam2.ps1`,
`fetch_arcore.ps1`) download them from their publishers, and the Tlender builds and runs without them (DLSS, the
DirectML acceleration of the rotoscoping and the ARCore camera are then reported as unavailable). You must follow each
library's own license when you redistribute it.

If you modify the Tlender, you may extend this permission to your version, but you are not obliged to do so. If you do
not wish to do so, delete this permission from your version.
