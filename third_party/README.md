Bundled copies of the two build dependencies, so building doesn't need Git or a network connection.
Same commits CMakeLists.txt pins:

- openfx/  AcademySoftwareFoundation/openfx @ 51de5a7e26d2e1c47c14fa28785a5216158d2199 (include/ and Support/ only; BSD-3-Clause, see LICENSE.md)
- stb/     nothings/stb @ 21866938dc8288aec83f31bb02e655a0d3847cd7 (stb_image.h, stb_image_write.h; MIT or public domain, see LICENSE)

Delete this folder to have CMake fetch them from GitHub instead.
