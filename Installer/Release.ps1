param([string]$MSBuild, [string]$Compiler, [switch]$Preview)
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$out = "$root\Output\Installer"
$project = "$root\Spectra_grid.jucer"
$plugin = "$root\JuceLibraryCode\JucePluginDefines.h"
$header = "$root\JuceLibraryCode\JuceHeader.h"
$utf8 = [Text.UTF8Encoding]::new($false, $true)

function Check-Version([string]$path) {
    $info = [Diagnostics.FileVersionInfo]::GetVersionInfo($path)
    $actual = "$($info.FileMajorPart).$($info.FileMinorPart).$($info.FileBuildPart)"
    if ($actual -ne $next) { throw "$path has version $actual, expected $next" }
}

[IO.Directory]::CreateDirectory($out) | Out-Null
$lock = [IO.File]::Open("$out\release.lock", 'OpenOrCreate', 'ReadWrite', 'None')
try {
    $before = @{}
    foreach ($file in $plugin,$header,$project) {
        $before[$file] = $utf8.GetString([IO.File]::ReadAllBytes($file))
    }
    $pattern = '(?<=version=")\d+\.\d+\.\d+(?=")'
    $current = [version][regex]::Match($before[$project], $pattern).Value
    if ($current.Build -ge 255 -or $current.Minor -gt 255 -or $current.Major -gt 255) {
        throw 'JUCE requires 8-bit version components. Set the next major/minor baseline in Spectra_grid.jucer.'
    }
    $next = "$($current.Major).$($current.Minor).$($current.Build + 1)"
    $code = '0x{0:x}' -f ($current.Major * 65536 + $current.Minor * 256 + $current.Build + 1)
    $name = "OpenGrid-Setup-$next.exe"
    Write-Host "Open Grid Release EXE $current -> $next ($code)"
    if ($Preview) { return }
    if (Test-Path "$out\$name") { throw "$name already exists" }
    $after = @{}
    $after[$project] = ([regex]$pattern).Replace($before[$project], $next, 1)
    $after[$plugin] = $before[$plugin] -replace '(?m)(^ *#define JucePlugin_(?:Version(?:String)?|ARADocumentArchiveID) +[^\r\n]*?)\d+\.\d+\.\d+', ('${1}' + $next) -replace '(?<=JucePlugin_VersionCode +)0x[\da-f]+', $code
    $after[$header] = $before[$header] -replace '(?<=versionString += ")\d+\.\d+\.\d+', $next -replace '(?<=versionNumber += )0x[\da-f]+', $code

    & $MSBuild "$root\Builds\VisualStudio2026\Spectra_grid.sln" /t:Build /p:Configuration=Release /p:Platform=x64 "/p:SGVersion=$next" /m:2 /nr:false /nologo
    if ($LASTEXITCODE) { throw "Release build failed ($LASTEXITCODE)" }
    $release = "$root\Output\Release"
    $contents = "$release\Spectra_grid.vst3\Contents"
    Check-Version "$release\Spectra_grid.exe"
    Check-Version "$contents\x86_64-win\Spectra_grid.vst3"
    $manifest = [IO.File]::ReadAllText("$contents\Resources\moduleinfo.json")
    if ([regex]::Match($manifest, '"Version"\s*:\s*"([^"]+)"').Groups[1].Value -ne $next) {
        throw "VST3 manifest does not match $next"
    }

    $stage = "$out\$([guid]::NewGuid())"
    [IO.Directory]::CreateDirectory($stage) | Out-Null
    try {
        & $Compiler /Q "/O$stage" "$PSScriptRoot\OpenGrid.iss"
        if ($LASTEXITCODE) { throw "Inno Setup failed ($LASTEXITCODE)" }
        Check-Version "$stage\$name"
        $changed = @()
        try {
            foreach ($file in $plugin,$header,$project) {
                if ($utf8.GetString([IO.File]::ReadAllBytes($file)) -cne $before[$file]) {
                    throw "$file changed during build"
                }
                [IO.File]::WriteAllBytes($file + '.release.tmp', $utf8.GetBytes($after[$file]))
                [IO.File]::Replace($file + '.release.tmp', $file, $file + '.release.bak')
                $changed += $file
            }
            [IO.File]::Move("$stage\$name", "$out\$name")
        } catch {
            foreach ($file in $changed) { [IO.File]::Copy($file + '.release.bak', $file, $true) }
            throw
        }
        foreach ($file in $changed) { Remove-Item -LiteralPath ($file + '.release.bak') -ErrorAction Continue }
        Write-Host "Installer ready: $out\$name"
    } finally {
        if (Test-Path "$stage\$name") { Remove-Item -LiteralPath "$stage\$name" }
        if (!(Get-ChildItem -LiteralPath $stage -Force)) { Remove-Item -LiteralPath $stage }
    }
} finally {
    $lock.Dispose()
}
