; Open Grid - Windows installer (Inno Setup 6)
; Build Release first (Builds/VisualStudio2026, x64/Release), then:
;   "C:\Program Files (x86)\Inno Setup 6\ISCC.exe" Installer\OpenGrid.iss
; Output: Output\Installer\OpenGrid-Setup-<version>.exe
;
; Release binaries are linked with the static MSVC runtime (/MT), so no VC++ redistributable is needed.
; Factory presets are compiled in; no data files are required at runtime.

#define AppName      "Open Grid"
#define AppExe       "Open Grid.exe"
#define SrcRoot      ".."
#define BuildDir     SrcRoot + "\Output\Release"
; version comes from the built exe (resources.rc), so installer and binary never disagree
#define VerMajor 0
#define VerMinor 0
#define VerRev   0
#define VerBuild 0
#expr GetVersionComponents(BuildDir + "\Spectra_grid.exe", VerMajor, VerMinor, VerRev, VerBuild)
#define AppVersion   Str(VerMajor) + "." + Str(VerMinor) + "." + Str(VerRev)
#define AppURL       "https://github.com/windas223/Open-Grid"

[Setup]
; Keep this AppId forever: Windows uses it to find the previous install for upgrades / uninstall.
AppId={{6F3B2A1E-8C4D-4E7A-9B15-0A6E7D1D1C0A}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=Open Grid
AppPublisherURL={#AppURL}
AppSupportURL={#AppURL}/issues
AppUpdatesURL={#AppURL}/releases
DefaultDirName={autopf}\{#AppName}
DefaultGroupName={#AppName}
DisableProgramGroupPage=yes
LicenseFile={#SrcRoot}\LICENSE
OutputDir={#SrcRoot}\Output\Installer
OutputBaseFilename=OpenGrid-Setup-{#AppVersion}
SetupIconFile={#SrcRoot}\Resources\Icon\open_grid.ico
UninstallDisplayIcon={app}\{#AppExe}
UninstallDisplayName={#AppName}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
; VST3 goes to C:\Program Files\Common Files\VST3, which needs admin rights
PrivilegesRequired=admin
CloseApplications=yes
VersionInfoVersion={#AppVersion}
VersionInfoProductName={#AppName}

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"
Name: "pl"; MessagesFile: "compiler:Languages\Polish.isl"

[Types]
Name: "full";   Description: "Standalone + VST3"
Name: "custom"; Description: "Custom"; Flags: iscustom

[Components]
Name: "standalone"; Description: "Open Grid Standalone";               Types: full custom
Name: "vst3";       Description: "Open Grid VST3 plugin (Common Files\VST3)"; Types: full custom

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Components: standalone; Flags: unchecked

[Files]
; Standalone
Source: "{#BuildDir}\Spectra_grid.exe"; DestDir: "{app}"; DestName: "{#AppExe}"; Components: standalone; Flags: ignoreversion

; VST3 bundle: the module inside Contents\x86_64-win must carry the bundle's name
Source: "{#BuildDir}\Spectra_grid.vst3\Contents\x86_64-win\Spectra_grid.vst3"; DestDir: "{commoncf64}\VST3\Open Grid.vst3\Contents\x86_64-win"; DestName: "Open Grid.vst3"; Components: vst3; Flags: ignoreversion
Source: "{#BuildDir}\Spectra_grid.vst3\Contents\Resources\*"; DestDir: "{commoncf64}\VST3\Open Grid.vst3\Contents\Resources"; Components: vst3; Flags: ignoreversion recursesubdirs
Source: "{#SrcRoot}\Resources\Icon\open_grid.ico"; DestDir: "{commoncf64}\VST3\Open Grid.vst3"; DestName: "PlugIn.ico"; Components: vst3; Flags: ignoreversion
Source: "desktop.ini"; DestDir: "{commoncf64}\VST3\Open Grid.vst3"; Components: vst3; Attribs: hidden system; Flags: ignoreversion

; Licences (always installed)
Source: "{#SrcRoot}\LICENSE";                                   DestDir: "{app}\licenses"; DestName: "LICENSE-AGPL-3.0.txt"; Flags: ignoreversion
Source: "{#SrcRoot}\THIRD_PARTY_NOTICES.md";                    DestDir: "{app}\licenses"; Flags: ignoreversion
Source: "{#SrcRoot}\Source\ThirdParty\Vulkan\LICENSE-Apache-2.0.txt"; DestDir: "{app}\licenses\Vulkan"; Flags: ignoreversion
Source: "{#SrcRoot}\Source\ThirdParty\Vulkan\LICENSE-MIT.txt";        DestDir: "{app}\licenses\Vulkan"; Flags: ignoreversion

[Dirs]
; the bundle folder must be a system folder for desktop.ini (folder icon) to apply
Name: "{commoncf64}\VST3\Open Grid.vst3"; Components: vst3; Attribs: system

[Icons]
Name: "{group}\{#AppName}";               Filename: "{app}\{#AppExe}"; Components: standalone
Name: "{group}\Source code (AGPLv3)";     Filename: "{#AppURL}"
Name: "{group}\{cm:UninstallProgram,{#AppName}}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\{#AppName}";         Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Run]
Filename: "{app}\{#AppExe}"; Description: "{cm:LaunchProgram,{#AppName}}"; Components: standalone; Flags: nowait postinstall skipifsilent

; User data (%APPDATA%\SpectraGrid, %APPDATA%\Open Grid, Documents\Spectra Grid, ...) is left in place on uninstall on purpose.
