# SPDX-License-Identifier: GPL-3.0-or-later

[CmdletBinding()]
param()

$ErrorActionPreference = 'Stop'

function Invoke-BuildTool {
    param([string]$Executable, [string[]]$Arguments)
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "$Executable exited with code $LASTEXITCODE."
    }
}

function Assert-WindowsImports {
    param([string]$Executable)
    $header = Invoke-BuildTool objdump @('-f', $Executable)
    if (-not ($header -match 'file format pei-x86-64')) {
        throw "$Executable must be a Windows x64 executable."
    }
    $imports = @(Invoke-BuildTool objdump @('-p', $Executable) |
        Select-String 'DLL Name:\s*(\S+)' |
        ForEach-Object { $_.Matches[0].Groups[1].Value })
    if (-not $imports.Count) { throw "No DLL imports found in $Executable." }
    $systemImports = @(
        'advapi32.dll', 'comctl32.dll', 'comdlg32.dll', 'gdi32.dll',
        'kernel32.dll', 'msimg32.dll', 'msvcrt.dll', 'ole32.dll',
        'shell32.dll', 'ucrtbase.dll', 'user32.dll', 'wininet.dll', 'ws2_32.dll'
    )
    foreach ($dll in $imports) {
        if ($dll -notin $systemImports -and $dll -notmatch '^api-ms-win-crt-[a-z]+-l[0-9-]+\.dll$') {
            throw "$Executable imports $dll. Build with static runtime and libraries."
        }
    }
}

Push-Location (Join-Path $PSScriptRoot '..')
try {
    $revision = Invoke-BuildTool git @('rev-parse', 'HEAD')
    Invoke-BuildTool git @('diff', '--quiet', 'HEAD', '--', 'src', 'scripts', 'patches', 'README.md',
        'CHANGELOG.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'USER_GUIDE.ru.md')
    $cascDependency = 'build/casc-native/libcasc.a'
    if (-not (Test-Path -LiteralPath $cascDependency -PathType Leaf)) {
        throw 'Build the pinned static CascLib dependency first. See README.md.'
    }
    $output = New-Item -ItemType Directory -Force 'build/portable'
    $archive = Join-Path $output.FullName "BetterMule-preview-windows-x64-$($revision.Substring(0, 7)).zip"
    if (Test-Path -LiteralPath $archive) { throw "Package already exists at $archive." }

    $common = @('src/items.cpp', 'src/game_tables.cpp', 'src/save_format.cpp', 'src/transfer.cpp', 'src/archive.cpp')
    $flags = @('-std=c++20', '-O2', '-Wall', '-Wextra', '-Wpedantic', '-Werror', '-municode', '-static')
    Invoke-BuildTool windres @('-I', 'src', 'src/desktop.rc', '-O', 'coff', '-o', 'build/desktop-res.o')
    Invoke-BuildTool g++ ($flags + @('-mwindows', '-DUNICODE', '-D_UNICODE', '-DCASCLIB_NO_AUTO_LINK_LIBRARY',
        '-isystem', 'build/CascLib/src', 'src/desktop.cpp', 'src/desktop_game_data.cpp', 'src/character_view.cpp',
        'src/item_view.cpp', 'src/storage_artwork.cpp') + $common + @('build/desktop-res.o', $cascDependency,
        '-lz', '-lwininet', '-lws2_32', '-lsqlite3', '-lcomctl32', '-lcomdlg32', '-lgdi32', '-lshell32',
        '-lwindowscodecs', '-lole32', '-lmsimg32', '-o', 'build/BetterMule.exe'))
    Invoke-BuildTool g++ ($flags + @('src/inspect.cpp') + $common + @('-lsqlite3', '-o', 'build/bettermule-inspect.exe'))
    Assert-WindowsImports 'build/BetterMule.exe'
    Assert-WindowsImports 'build/bettermule-inspect.exe'

    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $pending = Join-Path $output.FullName ("pending-" + [guid]::NewGuid().ToString('N') + '.zip')
    try {
        $zip = [IO.Compression.ZipFile]::Open($pending, [IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($file in @('build/BetterMule.exe', 'build/bettermule-inspect.exe', 'README.md',
                'CHANGELOG.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'USER_GUIDE.ru.md')) {
                [void][IO.Compression.ZipFileExtensions]::CreateEntryFromFile(
                    $zip, (Resolve-Path -LiteralPath $file).Path, (Split-Path -Leaf $file))
            }
            $metadata = [IO.StreamWriter]::new($zip.CreateEntry('BUILD.txt').Open())
            try {
                $metadata.WriteLine("BetterMule Windows x64 preview")
                $metadata.WriteLine("Commit $revision")
                $metadata.WriteLine("Source https://github.com/74467981/Project-BetterMule/tree/$revision")
            } finally { $metadata.Dispose() }
        } finally { $zip.Dispose() }
        [IO.File]::Move($pending, $archive)
    } finally {
        if (Test-Path -LiteralPath $pending) { Remove-Item -LiteralPath $pending }
    }
    Get-FileHash -LiteralPath $archive -Algorithm SHA256
} finally {
    Pop-Location
}
