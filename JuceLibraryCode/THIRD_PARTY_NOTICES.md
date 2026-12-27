# Third-party notices

Open Grid uses or can download the following components. Their licence texts must be kept with binary distributions where the licence requires it.

- **JUCE**, (c) Raw Material Software Limited. Dual-licensed: AGPLv3 or the commercial JUCE licence. https://juce.com
- **VST 3 SDK**, (c) 2025 Steinberg Media Technologies GmbH. MIT License (SDK 3.8 and later). VST is a trademark of Steinberg Media Technologies GmbH.
- **Khronos Vulkan-Headers** 1.4.341 (`vulkan_core.h`, `vk_platform.h`, `vk_video/*`): Apache-2.0. **Khronos SPIRV-Headers** (`spirv.hpp`, `GLSL.std.450.h`): MIT. Licence texts in `Source/ThirdParty/Vulkan/`. The Vulkan loader itself (`vulkan-1.dll`) is not shipped; it comes with the GPU driver.
- **llvm-mingw** (optional, downloaded by the user through Options > Free C++ compiler), https://github.com/mstorsjo/llvm-mingw
  - LLVM / Clang / LLD / libc++ / libunwind: Apache-2.0 WITH LLVM-exception
  - mingw-w64 headers and runtime, winpthreads: ZPL 2.1 / MIT-style / public domain (see the LICENSE files in the toolchain folder)
- **CMake** (optional, downloaded), Kitware: BSD-3-Clause. https://cmake.org
- **Ninja** (optional, downloaded): Apache-2.0. https://ninja-build.org
- **clap-juce-extensions**, **CLAP**, **clap-helpers** (optional, downloaded by the user for CLAP builds), free-audio: MIT. https://github.com/free-audio
- **MTS-ESP client** (optional, compiled in only with SG_WITH_MTS_ESP=1), ODDSound. https://github.com/ODDSound/MTS-ESP

The algorithms in `Source/Core` are original implementations. Module descriptions name techniques and classic circuit types, not other products.
