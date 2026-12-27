# Open Grid in Zed on Windows

## One-time setup

1. Keep Visual Studio 2026 with **Desktop development with C++**, the v145 x64 and x86 tools, and the Windows SDK installed. Include **C++ CMake tools for Windows** for the bundled CMake and Ninja. CMake 3.24 or newer and Ninja on PATH also work.
2. Set the user environment variable **JUCE_DIR** to the JUCE checkout containing the `modules` directory. For example `C:/JUCE`. Restart Zed after changing user environment variables.
3. Open the **Open Grid repository root** in Zed. Run **task: spawn → Refresh clangd index (Debug)**. Zed uses clangd from PATH or its managed installation. Run the Release index task when inspecting Release-specific code. The last index task determines the configuration in the local database. Use **editor: restart language server** if diagnostics still reflect the previous configuration.

The index task evaluates the existing MSBuild projects and writes `compile_commands.json` in the workspace root. It does not build the projects. Run it again after changing source lists, preprocessor definitions, JUCE, or the SDK. The compilation database and Ninja files are local.

## Build

Open **task: spawn** and choose **Build Standalone**, **Build VST3**, or **Build both formats**, with **Debug** or **Release**. Each task configures its Ninja preset and invokes the selected target. Ninja delegates compilation and packaging to the existing Visual Studio projects. The VST3 task builds the Win32 manifest helper along with the x64 plug-in and shared code. Close any running host or Standalone instance before rebuilding its binary.

Artifacts are in `Builds/VisualStudio2026/x64/<configuration>/Standalone Plugin` and `Builds/VisualStudio2026/x64/<configuration>/VST3`. The latter contains the complete `Spectra_grid.vst3` bundle. The existing Visual Studio solution remains available with its original configurations and output paths.

## Graphical debugging

- **Standalone**. Set a breakpoint, open the debugger panel, and select **Debug Standalone**. The scenario builds the Debug target and launches the executable under CodeLLDB.
- **VST3**. Set the user environment variable **OPEN_GRID_VST3_HOST** to the full executable path of a 64-bit VST3 host or DAW and restart Zed. Configure the host to scan `Builds/VisualStudio2026/x64/Debug/VST3`, or point its plug-in loader directly at the Debug bundle. Set a breakpoint and select **Debug VST3 in host** in Zed. The scenario builds the plug-in, then launches the host. Load the Debug bundle in that host. A breakpoint in plug-in code can remain pending until the module loads. With a DAW that runs plug-ins in a separate process, disable bridging for this plug-in or attach CodeLLDB to that process. Keep the matching PDB beside the build output.

To confirm which copy the host loaded, use `image list` in the debug console and check the module path. Avoid loading the globally installed Release copy while debugging.

See the [Zed task documentation](https://zed.dev/docs/tasks), [Zed debugger documentation](https://zed.dev/docs/debugger) and [CodeLLDB manual](https://github.com/vadimcn/codelldb/blob/master/MANUAL.md#launching-a-new-process).
