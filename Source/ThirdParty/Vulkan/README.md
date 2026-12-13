# Khronos Vulkan and SPIR-V headers

`vulkan_core.h`, `vk_platform.h` and the transitive `vk_video` headers are unmodified Khronos Vulkan-Headers 1.4.341 files under Apache-2.0. The video headers satisfy includes in the public Vulkan header. Open Grid does not use Vulkan Video.

`spirv.hpp` and `GLSL.std.450.h` are unmodified Khronos SPIRV-Headers files under MIT. Their licenses and original notices are included here. The runtime loads the system Vulkan loader dynamically on Windows or Linux.
