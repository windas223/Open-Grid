cmake_minimum_required(VERSION 3.24)
project(OpenGridWorkspace LANGUAGES NONE)
if(NOT CMAKE_HOST_WIN32 OR NOT CMAKE_GENERATOR STREQUAL "Ninja")
    message(FATAL_ERROR "Use the Windows Zed Ninja presets. Engine tests use Tools/CMakeLists.txt.")
endif()
foreach(target Standalone VST3 AllFormats)
    add_custom_target(${target}
        COMMAND powershell.exe -NoProfile -ExecutionPolicy Bypass
            -File "${CMAKE_SOURCE_DIR}/Tools/ZedWorkspace.ps1"
            -Action MSBuild -Configuration "${CMAKE_BUILD_TYPE}" -Format "${target}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}"
        USES_TERMINAL VERBATIM)
endforeach()
