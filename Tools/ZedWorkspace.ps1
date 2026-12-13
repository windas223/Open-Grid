param(
    [ValidateSet('Build', 'MSBuild', 'Index')][string]$Action = 'Index',
    [ValidateSet('Debug', 'Release')][string]$Configuration = 'Debug',
    [ValidateSet('Standalone', 'VST3', 'AllFormats')][string]$Format = 'AllFormats'
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$vsDir = Join-Path $root 'Builds/VisualStudio2026'
$solutionDir = ($vsDir -replace '\\', '/') + '/'
$vswhere = Join-Path ${env:ProgramFiles(x86)} 'Microsoft Visual Studio/Installer/vswhere.exe'
$install = & $vswhere -latest -products '*' -version '[18.0,19.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $install) { throw 'Install Visual Studio 2026 with Desktop development with C++ and the Windows SDK.' }
$devCmd = Join-Path $install 'Common7/Tools/VsDevCmd.bat'
$environment = & $env:ComSpec /d /c call "$devCmd" -arch=x64 -host_arch=x64 '&&' set
if ($LASTEXITCODE -ne 0) { throw 'VsDevCmd failed.' }
foreach ($line in $environment) {
    if ($line -match '^([^=]+)=(.*)$') { [Environment]::SetEnvironmentVariable($Matches[1], $Matches[2], 'Process') }
}
$msbuild = Join-Path $install 'MSBuild/Current/Bin/amd64/MSBuild.exe'
if (-not (Test-Path $msbuild)) { $msbuild = (Get-Command MSBuild.exe).Source }
$properties = @("-p:Configuration=$Configuration", "-p:SolutionDir=$solutionDir")

function Invoke-ProjectBuild([string]$Project, [string]$Platform) {
    & $msbuild (Join-Path $vsDir $Project) -nologo -m @properties "-p:Platform=$Platform"
    if ($LASTEXITCODE -ne 0) { throw "MSBuild failed for $Project." }
}

if ($Action -eq 'MSBuild') {
    if ($Format -eq 'AllFormats') { Invoke-ProjectBuild 'Spectra_grid.sln' 'x64'; return }
    Invoke-ProjectBuild 'Spectra_grid_SharedCode.vcxproj' 'x64'
    if ($Format -eq 'VST3') {
        Invoke-ProjectBuild 'Spectra_grid_VST3ManifestHelper.vcxproj' 'Win32'
        Invoke-ProjectBuild 'Spectra_grid_VST3.vcxproj' 'x64'
    } else {
        Invoke-ProjectBuild 'Spectra_grid_StandalonePlugin.vcxproj' 'x64'
    }
    return
}

if ($Action -eq 'Build') {
    $cmake = Join-Path $install 'Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe'
    $ninja = Join-Path $install 'Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe'
    if (-not (Test-Path $cmake)) { $cmake = (Get-Command cmake.exe).Source }
    if (-not (Test-Path $ninja)) { $ninja = (Get-Command ninja.exe).Source }
    Push-Location $root
    try {
        & $cmake --preset "zed-$($Configuration.ToLowerInvariant())" "-DCMAKE_MAKE_PROGRAM=$ninja"
        if ($LASTEXITCODE -ne 0) { throw 'CMake configuration failed.' }
        & $cmake --build "Builds/Zed/$Configuration" --target $Format
        if ($LASTEXITCODE -ne 0) { throw 'Build failed.' }
    } finally { Pop-Location }
    return
}

$entries = [Collections.Generic.List[object]]::new()
$compiler = (Get-Command cl.exe).Source
foreach ($project in 'SharedCode', 'StandalonePlugin', 'VST3') {
    $data = & $msbuild (Join-Path $vsDir "Spectra_grid_$project.vcxproj") -nologo @properties '-p:Platform=x64' '-getItem:ClCompile' '-getProperty:IncludePath,SGJuceDir'
    if ($LASTEXITCODE -ne 0) { throw "MSBuild project evaluation failed for $project." }
    $evaluated = ($data -join [Environment]::NewLine) | ConvertFrom-Json
    if (-not $evaluated.Properties.SGJuceDir) { throw 'Set JUCE_DIR to your JUCE root and restart Zed.' }
    foreach ($item in $evaluated.Items.ClCompile) {
        if ($item.ExcludedFromBuild -eq 'true') { continue }
        $arguments = @($compiler, '--driver-mode=cl', '/c', '/std:c++20', '/EHsc', '/utf-8')
        foreach ($include in ($item.AdditionalIncludeDirectories -split ';')) {
            if ($include -and !$include.StartsWith('%(')) { $arguments += "/I$include" }
        }
        foreach ($include in ("$($evaluated.Properties.IncludePath);$env:INCLUDE" -split ';' | Select-Object -Unique)) {
            if ($include -and !$include.StartsWith('%(')) { $arguments += "/imsvc$include" }
        }
        foreach ($definition in ($item.PreprocessorDefinitions -split ';')) {
            if ($definition -and !$definition.StartsWith('%(')) { $arguments += ('/D' + $definition.Replace('\"', '"')) }
        }
        foreach ($header in ($item.ForcedIncludeFiles -split ';')) {
            if ($header -and !$header.StartsWith('%(')) { $arguments += "/FI$header" }
        }
        $arguments += $item.FullPath
        $entries.Add(@{ directory = $vsDir; file = $item.FullPath; arguments = $arguments })
    }
}
if ($entries.Count -eq 0) { throw 'No translation units were found.' }
$json = ConvertTo-Json -InputObject ($entries.ToArray()) -Depth 5
[IO.File]::WriteAllText((Join-Path $root 'compile_commands.json'), $json, [Text.UTF8Encoding]::new($false))
Write-Host "Indexed $($entries.Count) files for $Configuration x64."
