@echo off
rem Builds and runs every Open Grid engine test (Windows). Uses Visual Studio's CMake, or any CMake on PATH,
rem or the free toolchain (Options > Free C++ compiler) when Visual Studio is not installed.
setlocal
set HERE=%~dp0
set BUILD=%HERE%..\build-tests
set CMAKE=cmake
where cmake >nul 2>nul || set CMAKE=%LOCALAPPDATA%\OpenGrid\Toolchain\cmake\bin\cmake.exe
"%CMAKE%" -S "%HERE%." -B "%BUILD%" || goto :fail
"%CMAKE%" --build "%BUILD%" --config Release --parallel || goto :fail
ctest --test-dir "%BUILD%" -C Release --output-on-failure --parallel 4 %* || goto :fail
echo.
echo ALL ENGINE TESTS PASSED
exit /b 0
:fail
echo.
echo TESTS FAILED (see above)
exit /b 1
