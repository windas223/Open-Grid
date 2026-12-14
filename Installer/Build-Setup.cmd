@echo off
setlocal EnableExtensions DisableDelayedExpansion
pushd "%~dp0" || exit /b 1
for %%F in ("..\Output\Release\Spectra_grid.exe" "..\Output\Release\Spectra_grid.vst3\Contents\x86_64-win\Spectra_grid.vst3" "..\Output\Release\Spectra_grid.vst3\Contents\Resources\moduleinfo.json") do (
    if not exist "%%~F" (
        echo Missing: %%~F
        echo Build the x64 Release solution first.
        goto failed
    )
)
:find
set "compiler="
if defined INNO_SETUP_DIR if exist "%INNO_SETUP_DIR%\ISCC.exe" set "compiler=%INNO_SETUP_DIR%\ISCC.exe"
for %%D in ("%ProgramFiles(x86)%" "%ProgramFiles%" "%LOCALAPPDATA%\Programs") do (
    if not defined compiler if exist "%%~D\Inno Setup 6\ISCC.exe" set "compiler=%%~D\Inno Setup 6\ISCC.exe"
)
if defined compiler goto build
echo Inno Setup 6 is missing. Choose innosetup-6.7.4.exe on the official download page.
if /i "%~1"=="--check" goto failed
choice /C TN /M "Otworzyc strone pobierania Inno Setup 6?"
if errorlevel 2 goto failed
start "" "https://jrsoftware.org/inno-setup/downloads"
echo Zainstaluj Inno Setup 6, potem wroc tutaj i nacisnij klawisz.
pause
goto find
:build
echo Compiler: "%compiler%"
if /i "%~1"=="--check" goto done
"%compiler%" "OpenGrid.iss"
if errorlevel 1 goto failed
echo Gotowe. Instalator znajduje sie w Output\Installer.
start "" explorer.exe "%~dp0..\Output\Installer"
:done
popd
exit /b 0
:failed
echo Instalator nie zostal zaktualizowany.
if /i not "%~1"=="--check" pause
popd
exit /b 1
