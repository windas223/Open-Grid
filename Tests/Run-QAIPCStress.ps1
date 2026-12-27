$ErrorActionPreference = 'Stop'
$exe = Join-Path ([System.IO.Path]::GetTempPath()) ('ogqa-stress-' + [guid]::NewGuid() + '.exe')
$obj = [System.IO.Path]::ChangeExtension($exe, '.obj')
try {
    & cl.exe /nologo /std:c++17 /EHsc /W4 /O2 /D_WIN32_WINNT=0x0601 "/Fe:$exe" "/Fo:$obj" "$PSScriptRoot\QAIPCStress.cpp"
    if ($LASTEXITCODE -ne 0) { throw 'Compilation failed' }
    & $exe
    if ($LASTEXITCODE -ne 0) { throw "IPC stress test failed: $LASTEXITCODE" }
} finally { Remove-Item $exe,$obj -ErrorAction SilentlyContinue }
