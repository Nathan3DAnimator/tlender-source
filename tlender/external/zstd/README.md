# zstd (decompressor only)

Single-file Zstandard decompressor used to read compressed `.blend` files (Blender's default compression).

- Source: https://github.com/facebook/zstd/releases/download/v1.5.7/zstd-1.5.7.tar.gz
- SHA-256 of the tarball (checked against the release's `zstd-1.5.7.tar.gz.sha256`):
  `eb33e51f49a15e023950cd7825ca74a4a2b43db8354825ac24fc1b7ee09e6fa3`
- `zstddeclib.c` was generated from that tarball with the official amalgamation script:
  `python combine.py -r ../../lib -x legacy/zstd_legacy.h -o zstddeclib.c zstddeclib-in.c`
  (run in `build/single_file_libs`). `zstd.h` and `zstd_errors.h` are copied unchanged from `lib/`.
- License: BSD (dual-licensed BSD/GPLv2; Tlender uses it under the BSD terms). See `tlender/licenses/zstd-LICENSE.txt`.
