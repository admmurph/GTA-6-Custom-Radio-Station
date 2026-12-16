@echo off
setlocal EnableExtensions DisableDelayedExpansion
title GTA6 Custom Radio - Installer
set "GTA6CR_SCRIPT_PATH=%~f0"
set "GTA6CR_SCRIPT_DIR=%~dp0"
set "GTA6CR_ARG1=%~1"
set "GTA6CR_ARG2=%~2"
set "GTA6CR_ARG3=%~3"
set "GTA6CR_ARG4=%~4"
set "GTA6CR_NONINTERACTIVE=0"
if /I "%~1"=="/install" set "GTA6CR_NONINTERACTIVE=1"
if /I "%~1"=="/uninstall" set "GTA6CR_NONINTERACTIVE=1"
if /I "%~1"=="/help" set "GTA6CR_NONINTERACTIVE=1"
if "%~1"=="/?" set "GTA6CR_NONINTERACTIVE=1"
set "PS_EXE=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe"
if not exist "%PS_EXE%" set "PS_EXE=powershell.exe"
rem Windows PowerShell 5.1 must not load PowerShell 7 modules when started from pwsh.
set "PSModulePath="
"%PS_EXE%" -NoProfile -ExecutionPolicy Bypass -Command "$ErrorActionPreference='Stop'; $p=$env:GTA6CR_SCRIPT_PATH; $src=[System.IO.File]::ReadAllText($p); $m='#__GTA6CR_'+'PS_START__'; $i=$src.IndexOf($m); if($i -lt 0){throw 'Installer code not found in this file.'}; $code=$src.Substring($i+$m.Length); & ([scriptblock]::Create($code))"
set "GTA6CR_EXIT=%ERRORLEVEL%"
if not "%GTA6CR_EXIT%"=="0" (
    if "%GTA6CR_NONINTERACTIVE%"=="0" (
        echo.
        echo [ERROR] The installer stopped with code %GTA6CR_EXIT%.
        pause
    )
)
exit /b %GTA6CR_EXIT%
#__GTA6CR_PS_START__

# GTA6 Custom Radio installer.
#  - Optionally installs or updates VISE (letilav0/VISE): downloads the latest VISE Runner Bundle and runs VISE's own
#    installer (Install-VISE.cmd /install), so VISE's files go exactly where VISE puts them.
#  - Installs or updates GTA6 Custom Radio (admmurph/GTA-6-Custom-Radio-Station, a fork of kunaiss/GTA-6-Custom-Radio-Station) from the accompanying ZIP or, for the standalone installer, its latest release.
#    Your settings (radio.ini), YouTube links, music, logo and cache are never overwritten.
# Usage: double-click for the menu, drag your runner folder onto this file, or
#        Install-GTA6-Custom-Radio.cmd /install "<runner folder>" [/skipvise]  |  /uninstall "<runner folder>"  |  /help

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'   # Invoke-WebRequest is many times faster without the progress bar
try {
    [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12
} catch { }

$MOD_REPO      = 'admmurph/GTA-6-Custom-Radio-Station'
$MOD_ASSET     = 'GTA6-Custom-Radio.zip'
$MOD_PAGE      = 'https://github.com/admmurph/GTA-6-Custom-Radio-Station'
$MOD_ISSUES    = 'https://github.com/admmurph/GTA-6-Custom-Radio-Station/issues'
$VISE_REPO     = 'letilav0/VISE'
$VISE_ASSET_RE = '^VISE-Runner-Bundle-.*-windows-x64\.zip$'
$DATA_NAME     = 'gta6-custom-radio'               # the mod's folder in plugins\
$VERSION_FILE  = '.installed-version'              # written into the mod's folder by this installer

# Runner executables (VISE's list, plus vodka).
$RUNNER_EXES = @('larp.exe', 'larpslop.exe', 'vesper.exe', 'victory.exe', 'foxhound.exe', 'darner.exe',
                 'oceandrive.exe', 'vodka.exe')
$LARP_EXES   = @('larp.exe', 'larpslop.exe', 'vodka.exe')

$Interactive = ($env:GTA6CR_NONINTERACTIVE -ne '1')
$ScriptDir   = ([System.IO.Path]::GetFullPath($env:GTA6CR_SCRIPT_DIR)).TrimEnd('\')
$WorkRoot    = Join-Path $env:TEMP 'GTA6-Custom-Radio-Setup'

# ---------------------------------------------------------------------------
# Console helpers
# ---------------------------------------------------------------------------
function Write-Info([string]$t) { Write-Host "  [..] $t" -ForegroundColor Gray }
function Write-Ok([string]$t)   { Write-Host "  [OK] $t" -ForegroundColor Green }
function Write-Warn([string]$t) { Write-Host "  [!!] $t" -ForegroundColor Yellow }
function Write-Err([string]$t)  { Write-Host "  [XX] $t" -ForegroundColor Red }

function Read-PromptLine([string]$prompt) {
    if (-not $Interactive) { return '' }
    try { return Read-Host -Prompt $prompt } catch { return $null }
}

function Read-YesNo([string]$prompt, [bool]$default) {
    if (-not $Interactive) { return $default }
    $hint = if ($default) { '[Y/n]' } else { '[y/N]' }
    $a = Read-PromptLine "$prompt $hint"
    if ($null -eq $a -or $a.Trim() -eq '') { return $default }
    return ($a.Trim().ToLowerInvariant().StartsWith('y'))
}

function Wait-ForEnter {
    if ($Interactive) { [void](Read-PromptLine '  Press Enter to continue') }
}

function Show-Banner {
    if ($Interactive) { try { Clear-Host } catch { } }
    $line = '=' * 66
    Write-Host ''
    Write-Host $line -ForegroundColor Cyan
    Write-Host '    ____ _____  _     __     ____      _    ____ ___ ___  ' -ForegroundColor Cyan
    Write-Host '   / ___|_   _|/ \   / /_   |  _ \    / \  |  _ \_ _/ _ \ ' -ForegroundColor Cyan
    Write-Host '  | |  _  | | / _ \ | ''_ \  | |_) |  / _ \ | | | | | | | |' -ForegroundColor Cyan
    Write-Host '  | |_| | | |/ ___ \| (_) | |  _ <  / ___ \| |_| | | |_| |' -ForegroundColor Cyan
    Write-Host '   \____| |_/_/   \_\\___/  |_| \_\/_/   \_\____/___\___/ ' -ForegroundColor Cyan
    Write-Host ''
    Write-Host '          GTA6 Custom Radio - Installer (VISE optional)' -ForegroundColor White
    Write-Host $line -ForegroundColor Cyan
    Write-Host "  Mod  : $MOD_PAGE" -ForegroundColor DarkGray
    Write-Host '  VISE : https://github.com/letilav0/VISE' -ForegroundColor DarkGray
    Write-Host ''
}

function Open-Url([string]$url) {
    try { Start-Process $url | Out-Null; Write-Ok "Opened $url" } catch { Write-Warn "Open this link yourself: $url" }
}

# ---------------------------------------------------------------------------
# Downloads (GitHub)
# ---------------------------------------------------------------------------
function Get-LatestRelease([string]$repo) {
    $headers = @{ 'User-Agent' = 'GTA6-Custom-Radio-Installer'; 'Accept' = 'application/vnd.github+json' }
    if ($env:GTA6CR_GITHUB_TOKEN) { $headers['Authorization'] = "Bearer $env:GTA6CR_GITHUB_TOKEN" }   # test runs only
    return Invoke-RestMethod -Uri "https://api.github.com/repos/$repo/releases/latest" -Headers $headers -UseBasicParsing
}

function Get-Download([string]$url, [string]$dest) {
    $headers = @{ 'User-Agent' = 'GTA6-Custom-Radio-Installer' }
    Invoke-WebRequest -Uri $url -OutFile $dest -Headers $headers -UseBasicParsing
}

function New-WorkDir([string]$name) {
    $d = Join-Path $WorkRoot ($name + '-' + [Guid]::NewGuid().ToString('N').Substring(0, 8))
    New-Item -ItemType Directory -Force -Path $d | Out-Null
    return $d
}

function Get-VersionText([string]$tag) {
    if ($null -eq $tag) { return '' }
    return ($tag.Trim() -replace '^[vV]', '')
}

# ---------------------------------------------------------------------------
# Runner folder
# ---------------------------------------------------------------------------
function Get-RunnerExesInDir([string]$dir) {
    $found = @()
    foreach ($exe in $RUNNER_EXES) {
        if (Test-Path -LiteralPath (Join-Path $dir $exe) -PathType Leaf) { $found += $exe }
    }
    return ,$found
}

function Test-LooksLikeGameData([string]$dir) {
    $rpf = @(Get-ChildItem -LiteralPath $dir -Filter '*.rpf' -File -ErrorAction SilentlyContinue | Select-Object -First 1)
    $exes = Get-RunnerExesInDir $dir
    return ($rpf.Count -gt 0 -and $exes.Count -eq 0)
}

# Runner folders at most $depth levels below $dir, searched for at most $seconds (big drives stop early).
# Skips system folders and links, so a drive can be searched in a few seconds.
function Find-RunnersBelow([string]$dir, [int]$depth, [double]$seconds) {
    $found = New-Object System.Collections.Generic.List[string]
    $skip = @('windows', 'program files', 'program files (x86)', 'programdata', '$recycle.bin',
              'system volume information', 'appdata', 'windowsapps', 'node_modules', '.git', 'steamapps')
    $clock = [System.Diagnostics.Stopwatch]::StartNew()
    $queue = New-Object 'System.Collections.Generic.Queue[System.Tuple[string,int]]'
    $queue.Enqueue([System.Tuple]::Create([string]$dir, 0))
    while ($queue.Count -gt 0 -and $clock.Elapsed.TotalSeconds -lt $seconds) {
        $item = $queue.Dequeue()
        $d = $item.Item1
        try {
            foreach ($f in [System.IO.Directory]::EnumerateFiles($d, '*.exe')) {
                if ($RUNNER_EXES -contains [System.IO.Path]::GetFileName($f).ToLowerInvariant()) { $found.Add($d.TrimEnd('\')); break }
            }
            if ($item.Item2 -ge $depth) { continue }
            foreach ($sub in [System.IO.Directory]::EnumerateDirectories($d)) {
                if ($skip -contains [System.IO.Path]::GetFileName($sub).ToLowerInvariant()) { continue }
                if ([System.IO.File]::GetAttributes($sub) -band [System.IO.FileAttributes]::ReparsePoint) { continue }
                $queue.Enqueue([System.Tuple]::Create([string]$sub, $item.Item2 + 1))
            }
        } catch { }
    }
    return $found.ToArray()
}

# The folder a runner exe is in. Accepts the runner's root folder (Larp\, Ignition\, Nerr\) or the exe itself.
function Resolve-RunnerDir([string]$raw) {
    if ([string]::IsNullOrWhiteSpace($raw)) { return $null }
    $p = $raw.Trim().Trim('"').Trim()
    if ($p -eq '') { return $null }
    try { $p = [System.IO.Path]::GetFullPath($p) } catch { return $null }
    if (Test-Path -LiteralPath $p -PathType Leaf) { $p = Split-Path -Parent $p }
    if (-not (Test-Path -LiteralPath $p -PathType Container)) { return $null }
    $p = $p.TrimEnd('\')
    if ((Get-RunnerExesInDir $p).Count -gt 0) { return $p }
    foreach ($sub in @('bin', 'larp\bin', 'runtime\bin', 'target\release', 'target\diag')) {
        $s = Join-Path $p $sub
        if ((Test-Path -LiteralPath $s -PathType Container) -and (Get-RunnerExesInDir $s).Count -gt 0) {
            Write-Info "Runner found in $sub\ -> using $s"
            return $s
        }
    }
    # A folder further up (where the runner was unzipped, a Games folder, ...): look inside it.
    $below = @(Find-RunnersBelow $p 4 8)
    if ($below.Count -eq 1) {
        Write-Info "Runner found inside that folder -> using $($below[0])"
        return $below[0]
    }
    if ($below.Count -gt 1 -and $Interactive) {
        Write-Host ''
        Write-Host '  That folder holds more than one runner:' -ForegroundColor White
        for ($i = 0; $i -lt $below.Count; $i++) {
            Write-Host ("    [{0}] {1}  ({2})" -f ($i + 1), $below[$i], ((Get-RunnerExesInDir $below[$i]) -join ', ')) -ForegroundColor Green
        }
        $a = Read-PromptLine '  Type the number of the one you play with'
        if ($a -and $a.Trim() -match '^\d+$' -and [int]$a.Trim() -ge 1 -and [int]$a.Trim() -le $below.Count) {
            return $below[[int]$a.Trim() - 1]
        }
    }
    return $p
}

function Find-RunnerFolders([switch]$AllDrives) {
    $seen = @{}
    $list = New-Object System.Collections.Generic.List[string]
    $add = {
        param($d)
        if ([string]::IsNullOrWhiteSpace($d)) { return }
        $k = $d.TrimEnd('\').ToLowerInvariant()
        if (-not $seen.ContainsKey($k)) { $seen[$k] = $true; $list.Add($d.TrimEnd('\')) }
    }
    # 1. Runners running right now, and launchers started from a runner's folder (vodka-launcher.exe, ...).
    $dirs = @{}
    foreach ($proc in @(Get-Process -ErrorAction SilentlyContinue)) {
        try { if ($proc.Path) { $dirs[(Split-Path -Parent $proc.Path)] = $true } } catch { }
    }
    foreach ($d in $dirs.Keys) {
        if ((Get-RunnerExesInDir $d).Count -gt 0) { & $add $d }
    }
    # 2. Usual places, a few folders deep.
    $roots = @(
        (Join-Path $env:USERPROFILE 'Downloads'), (Join-Path $env:USERPROFILE 'Desktop'),
        (Join-Path $env:USERPROFILE 'Documents'), (Join-Path $env:USERPROFILE 'Games'),
        (Join-Path $env:LOCALAPPDATA 'cnf-larp'), (Join-Path $env:LOCALAPPDATA 'Programs')
    )
    foreach ($drive in @(Get-PSDrive -PSProvider FileSystem -ErrorAction SilentlyContinue)) {
        if ($drive.Root) {
            $roots += (Join-Path $drive.Root 'Games')
            $roots += (Join-Path $drive.Root 'GTA6')
            $roots += (Join-Path $drive.Root 'GTA 6')
        }
    }
    foreach ($root in $roots) {
        if (-not (Test-Path -LiteralPath $root -PathType Container)) { continue }
        foreach ($f in @(Get-ChildItem -LiteralPath $root -Filter '*.exe' -File -Recurse -Depth 5 -ErrorAction SilentlyContinue)) {
            if ($RUNNER_EXES -contains $f.Name.ToLowerInvariant()) { & $add $f.DirectoryName }
        }
    }
    # 3. Nothing yet: every drive of this PC, a few folders deep (D:\Mods\Vodka, E:\GTA\Larp\bin, ...).
    if ($list.Count -eq 0 -or $AllDrives) { foreach ($d in @(Find-RunnersOnDrives)) { & $add $d } }
    return ,$list.ToArray()
}

function Find-RunnersOnDrives {
    $found = @()
    $drives = @([System.IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'Fixed' -and $_.IsReady })
    if ($drives.Count -eq 0) { return $found }
    $names = ($drives | ForEach-Object { $_.Name.TrimEnd('\') }) -join ' '
    Write-Info ('Searching your drives ({0}) for a runner. This can take up to {1} seconds...' -f $names, (10 * $drives.Count))
    foreach ($drive in $drives) { $found += @(Find-RunnersBelow $drive.RootDirectory.FullName 4 10) }
    return $found
}

function Show-FolderPicker {
    try {
        Add-Type -AssemblyName System.Windows.Forms | Out-Null
        $dlg = New-Object System.Windows.Forms.FolderBrowserDialog
        $dlg.Description = 'Select the folder with the program you start GTA VI with (vodka.exe, larp.exe, vesper.exe, victory.exe, ...)'
        $dlg.ShowNewFolderButton = $false
        if ($dlg.ShowDialog() -eq [System.Windows.Forms.DialogResult]::OK) { return $dlg.SelectedPath }
    } catch { Write-Warn 'Could not open the folder picker; paste the folder path instead.' }
    return $null
}

function Select-RunnerFolder {
    Write-Host '  Where should the radio go?' -ForegroundColor White
    Write-Host '  Into your runner folder: the folder with the program you start GTA VI with' -ForegroundColor Gray
    Write-Host '  (vodka.exe, larp.exe, vesper.exe, victory.exe, ...). Not the GTA VI game files folder.' -ForegroundColor Gray
    Write-Host ''
    Write-Info 'Looking for runner folders on this PC...'
    $cands = Find-RunnerFolders
    while ($true) {
        Write-Host ''
        if ($cands.Count -gt 0) {
            Write-Host '  Runner folders found:' -ForegroundColor White
            for ($i = 0; $i -lt $cands.Count; $i++) {
                $exes = (Get-RunnerExesInDir $cands[$i]) -join ', '
                Write-Host ("    [{0}] {1}  ({2})" -f ($i + 1), $cands[$i], $exes) -ForegroundColor Green
            }
            Write-Host ''
            Write-Host '  Type the number of the runner you play with and press Enter.' -ForegroundColor Gray
            Write-Host '  Not in the list? Drag your runner .exe (or its folder) into this window and press Enter.' -ForegroundColor Gray
        } else {
            Write-Warn 'No runner folder was found automatically.'
            Write-Host '  Drag your runner .exe (vodka.exe, larp.exe, ...) into this window and press Enter,' -ForegroundColor Gray
            Write-Host '  or paste its folder''s path (in File Explorer: click the address bar, copy it).' -ForegroundColor Gray
        }
        Write-Host '  B = pick the folder in a window, S = search all drives, C = cancel.' -ForegroundColor Gray
        $ans = Read-PromptLine '  Runner folder'
        if ($null -eq $ans) { return $null }
        $a = $ans.Trim()
        if ($a -ieq 'c' -or $a -ieq 'cancel') { return $null }
        if ($a -ieq 's') { $cands = Find-RunnerFolders -AllDrives; continue }
        $raw = $null
        if ($a -ieq 'b') { $raw = Show-FolderPicker }
        elseif ($a -match '^\d+$' -and [int]$a -ge 1 -and [int]$a -le $cands.Count) { $raw = $cands[[int]$a - 1] }
        elseif ($a -ne '') { $raw = $a }
        if ($null -eq $raw) { continue }
        $dir = Resolve-RunnerDir $raw
        if ($null -eq $dir) { Write-Err "That folder doesn't exist: $raw"; continue }
        if (Test-LooksLikeGameData $dir) {
            Write-Err "That's the GTA VI game files folder (.rpf files). Pick the folder of the program you start the game with (vodka.exe, larp.exe, ...)."
            continue
        }
        if ((Get-RunnerExesInDir $dir).Count -eq 0) {
            Write-Warn "No runner .exe (vodka.exe, larp.exe, ...) in $dir or in the folders inside it."
            if (-not (Read-YesNo '  Use this folder anyway (a renamed or new runner)?' $false)) { continue }
        }
        return $dir
    }
}

function Test-RunnerRunning([string]$dir) {
    foreach ($proc in @(Get-Process -ErrorAction SilentlyContinue)) {
        try {
            if ($proc.Path -and ((Split-Path -Parent $proc.Path).TrimEnd('\') -ieq $dir)) { return $proc.ProcessName }
        } catch { }
    }
    return $null
}

function Wait-RunnerClosed([string]$dir) {
    while ($true) {
        $running = Test-RunnerRunning $dir
        if ($null -eq $running) { return $true }
        Write-Warn "$running.exe is running from this folder. Close the game first, so its files aren't locked."
        if (-not $Interactive) { return $false }
        $a = Read-PromptLine '  Press Enter after closing the game, or type C to cancel'
        if ($null -eq $a -or $a.Trim() -ieq 'c') { return $false }
    }
}

# ---------------------------------------------------------------------------
# VISE
# ---------------------------------------------------------------------------
function Get-ViseState([string]$dir) {
    $core = Join-Path $dir 'vise_core.dll'
    $hasCore = Test-Path -LiteralPath $core -PathType Leaf
    $hasLoader = Test-Path -LiteralPath (Join-Path $dir 'xinput1_4.dll') -PathType Leaf
    $file = Join-Path $dir 'vise-bundle.json'
    $hasFile = Test-Path -LiteralPath $file -PathType Leaf
    $bundle = $null
    if ($hasFile) {
        try { $bundle = Get-Content -LiteralPath $file -Raw | ConvertFrom-Json } catch { }
    }
    $version = Get-VersionText $bundle.version
    if ($version -notmatch '^\d+(\.\d+){1,3}([-+][a-z0-9.-]+)?$') { $version = '' }
    $managed = $hasCore -and $hasLoader -and [bool]$version
    # Manual installs may omit the manifest. Recognize these release DLLs for
    # display only: never treat a matching core as proof VISE owns XInput.
    if ($hasCore -and !$version) {
        try {
            switch ((Get-FileHash -LiteralPath $core -Algorithm SHA256).Hash) {
                '29628E9C740115B4ADC17CDA8BEEAF73D738C59CFF14C8867CD890AD94E19089' { $version = '0.5.0' }
                'FFE6CE2996E8A93981E0EB60D647C5E9237B1D4AAB5BF16F00E7591A9FF3D23B' { $version = '0.4.0' }
                '29E6499C34B76F9687258664CB836A82EF78B334950AB8823CBE37545E88E9EC' { $version = '0.3.1' }
            }
        } catch { }
    }
    [pscustomobject]@{
        Present = $hasCore -or $hasLoader -or $hasFile -or (Test-Path -LiteralPath (Join-Path $dir 'vise.ini'))
        Complete = $hasCore -and $hasLoader
        Managed = $managed
        Version = $version
        Abi = $bundle.abi -as [version]
    }
}

function Select-ViseMode($state, [switch]$SkipVise) {
    if (!$state.Complete) {
        Write-Warn 'No complete VISE install detected. Without a compatible loader the radio will not load.'
    } elseif (!$state.Version) {
        Write-Warn 'VISE version unknown. It may not work with this build. Tested with VISE 0.4.0 and 0.5.0.'
    } elseif ($state.Version -notin '0.4.0','0.5.0') {
        Write-Warn "VISE $($state.Version) may not work with this build. Tested with VISE 0.4.0 and 0.5.0."
    } else {
        Write-Info "Detected VISE $($state.Version)."
    }
    if ($state.Complete -and $state.Abi -and ($state.Abi.Major -ne 1 -or $state.Abi.Minor -lt 1)) {
        Write-Warn "VISE ABI $($state.Abi) is incompatible. Custom Radio requires ABI 1.1 or newer within 1.x."
    }
    if ($SkipVise) { return 'keep' }
    if (!$Interactive) { return 'install' }
    Write-Host '    [1] Install or update VISE and Custom Radio'
    Write-Host '    [2] Install or update Custom Radio only (leave VISE and its settings alone)'
    Write-Host '    [0] Cancel'
    $default = if ($state.Present) { '2' } else { '1' }
    while ($true) {
        $choice = Read-PromptLine "  Choose an option [Enter = $default]"
        if ($null -eq $choice) { return 'cancel' }
        $choice = $choice.Trim()
        if (!$choice) { $choice = $default }
        switch ($choice) {
            '0' { return 'cancel' }
            '1' { return 'install' }
            '2' { return 'keep' }
            default { Write-Warn 'Please type 1, 2 or 0.' }
        }
    }
}

function Install-Vise([string]$dir, $state) {
    Write-Host ''
    Write-Host '  VISE (script extender the mod runs on)' -ForegroundColor White
    $have = if ($state.Managed) { $state.Version }
    try { $rel = Get-LatestRelease $VISE_REPO } catch {
        Write-Err "Couldn't reach GitHub to check VISE: $($_.Exception.Message)"
        if ($have) { Write-Warn "Keeping your VISE $have."; return $true }
        return $false
    }
    $latest = Get-VersionText $rel.tag_name
    if ($have -and $have -eq $latest) { Write-Ok "VISE $have is up to date"; return $true }
    $asset = @($rel.assets | Where-Object { $_.name -match $VISE_ASSET_RE } | Select-Object -First 1)
    if ($asset.Count -eq 0) { Write-Err "VISE $latest has no Windows runner bundle to download."; return [bool]$have }
    if ($have) { Write-Info "Updating VISE $have -> $latest" } else { Write-Info "Installing VISE $latest" }
    $work = New-WorkDir 'vise'
    $zip = Join-Path $work $asset[0].name
    Write-Info "Downloading $($asset[0].name) ($([math]::Round($asset[0].size / 1MB, 1)) MB)"
    Get-Download $asset[0].browser_download_url $zip
    $ex = Join-Path $work 'bundle'
    Expand-Archive -LiteralPath $zip -DestinationPath $ex -Force
    $viseCmd = @(Get-ChildItem -LiteralPath $ex -Filter 'Install-VISE.cmd' -File -Recurse | Select-Object -First 1)
    if ($viseCmd.Count -eq 0) { Write-Err "The VISE download has no Install-VISE.cmd."; return $false }
    Write-Info "Running VISE's own installer"
    $argLine = '/c ""' + $viseCmd[0].FullName + '" /install "' + $dir + '""'
    $p = Start-Process -FilePath "$env:SystemRoot\System32\cmd.exe" -ArgumentList $argLine -Wait -NoNewWindow -PassThru
    if ($p.ExitCode -eq 3) { Write-Err "VISE couldn't install: the game is still running."; return $false }
    if ($p.ExitCode -ne 0) { Write-Err "VISE's installer stopped with code $($p.ExitCode)."; return $false }
    Write-Ok "VISE $latest installed"
    return $true
}

# The mod draws its bars inside the game through VISE's overlay: enable_overlay = true in vise.ini.
function Set-ViseOverlay([string]$dir) {
    $ini = Join-Path $dir 'vise.ini'
    $lines = @()
    if (Test-Path -LiteralPath $ini -PathType Leaf) { $lines = @(Get-Content -LiteralPath $ini) }
    $idx = -1
    for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '^\s*enable_overlay\s*=') { $idx = $i } }
    if ($idx -ge 0) {
        if ($lines[$idx] -match '=\s*(true|1|yes|on)\s*$') { Write-Ok 'VISE overlay is on (enable_overlay = true)'; return }
        if (-not (Read-YesNo '  VISE''s overlay is off. Turn it on, so the song bar shows in the game and in clips?' $true)) { return }
        $lines[$idx] = 'enable_overlay = true'
    } else {
        $sec = -1
        for ($i = 0; $i -lt $lines.Count; $i++) { if ($lines[$i] -match '^\s*\[vise\]\s*$') { $sec = $i; break } }
        if ($sec -lt 0) { $lines = @('[vise]', 'enable_overlay = true') + $lines }
        else {
            $before = @(); if ($sec -ge 0) { $before = $lines[0..$sec] }
            $after = @(); if ($sec + 1 -lt $lines.Count) { $after = $lines[($sec + 1)..($lines.Count - 1)] }
            $lines = $before + @('enable_overlay = true') + $after
        }
    }
    [System.IO.File]::WriteAllLines($ini, [string[]]$lines, (New-Object System.Text.UTF8Encoding($false)))
    Write-Ok 'Turned on VISE''s overlay (enable_overlay = true in vise.ini)'
}

# Larp has its own mouse-and-keyboard controls; VISE's vise-mnk adds a second set (see the mod's README).
function Set-LarpMnk([string]$dir) {
    $isLarp = $false
    foreach ($exe in $LARP_EXES) { if (Test-Path -LiteralPath (Join-Path $dir $exe) -PathType Leaf) { $isLarp = $true } }
    $mnk = Join-Path $dir 'plugins\vise-mnk.asi'
    if (-not $isLarp -or -not (Test-Path -LiteralPath $mnk -PathType Leaf)) { return }
    if (-not $Interactive) {
        Write-Info 'Native input: renaming plugins\vise-mnk.asi to vise-mnk.asi.off is recommended (see README.txt).'
        return
    }
    Write-Host ''
    Write-Host '  This runner has native mouse and keyboard controls. VISE''s vise-mnk.asi adds a second set,' -ForegroundColor Gray
    Write-Host '  which makes mouse, keyboard and controller act strangely (and hides DualSense buttons).' -ForegroundColor Gray
    if (-not (Read-YesNo '  Turn off vise-mnk.asi (recommended for native input)?' $true)) { return }
    $off = $mnk + '.off'
    if (Test-Path -LiteralPath $off) {
        Write-Warn 'A saved copy of vise-mnk.asi already exists. Both files were left untouched.'
        return
    }
    Rename-Item -LiteralPath $mnk -NewName 'vise-mnk.asi.off'
    Write-Ok 'Renamed plugins\vise-mnk.asi to vise-mnk.asi.off'
}

# ---------------------------------------------------------------------------
# GTA6 Custom Radio
# ---------------------------------------------------------------------------
# Determine loader ownership before installing. Never change the runner's mods.ini.
function Get-RadioLayout([string]$dir) {
    # Keep this in sync with radio_host_layout in plugin.cpp. A damaged
    # integrated install is never permission to add a standalone host.
    $root = Join-Path $dir 'script-host'
    $integrated = (Test-Path -LiteralPath (Join-Path $root 'profiles') -PathType Container) -and
                  (Test-Path -LiteralPath (Join-Path $root $DATA_NAME) -PathType Container)
    # If the executable is missing, Resolve-RunnerDir may hand us the parent.
    $incomplete = ($dir -match '[\\/]script-host(?:[\\/]|$)') -or
                  (Test-Path -LiteralPath (Join-Path $dir 'bin\script-host'))
    if (!$integrated -and !$incomplete) {
        $incomplete = Test-Path -LiteralPath $root
        # BUILD.txt survives even when the whole script-host folder is gone.
        foreach ($build in @("$dir\..\BUILD.txt", "$dir\BUILD.txt")) {
            if ($incomplete) { break }
            if (Test-Path -LiteralPath $build -PathType Leaf) {
                $incomplete = [bool]((Get-Content -LiteralPath $build -Encoding UTF8 -TotalCount 2) -match
                    '^\s*(?:larp-frontier(?:\s|$)|\(larp frontier;)')
            }
        }
    }
    $target = if ($incomplete) { $null } elseif ($integrated) { $root } else { $dir }
    $data = if ($incomplete) { $null } elseif ($integrated) { Join-Path $root $DATA_NAME } else { Join-Path $dir "plugins\$DATA_NAME" }
    [pscustomobject]@{ Bin=$dir; Integrated=$integrated; Incomplete=$incomplete; Target=$target; Data=$data }
}

function Test-RadioLayout($layout, [switch]$Uninstall, [switch]$KeepVise) {
    $bin = $layout.Bin
    if ($layout.Incomplete) {
        Write-Err 'Incomplete or misselected Frontier installation. Select the runner folder, not script-host. If bin\script-host\profiles or bin\script-host\gta6-custom-radio is missing, repair Frontier first. No files changed.'
        return $false
    }
    if ($Uninstall) { return $true }
    if ($layout.Integrated) {
        $mods = if ($env:BBC_MODS_INI) { $env:BBC_MODS_INI } else { Join-Path (Split-Path -Parent $bin) 'mods.ini' }
        if ($env:GTA6CR_HOME -or $env:LARP_SCRIPT_HOST -eq '0' -or $env:LARP_VISE -eq '1' -or
            !(Test-Path -LiteralPath $mods -PathType Leaf) -or
            !(Select-String -LiteralPath $mods -CaseSensitive -Quiet -Pattern '^\s*radio\.custom\s*=\s*(?i:0|off|false)\s*$')) {
            Write-Err 'Integrated host: turn off the built-in Custom Radio in the launcher first. Keep the integrated script host enabled.'
            return $false
        }
        foreach ($file in @('vise_core.dll',"plugins\$DATA_NAME.asi",'plugins\gta6-fm.asi','script-host\plugins\gta6-fm.asi')) {
            if (Test-Path -LiteralPath (Join-Path $bin $file)) {
                Write-Err "Conflicting standalone host or radio: $file. Resolve the duplicate first."
                return $false
            }
        }
        Write-Info 'Using the integrated host and its radio profile. Leave the built-in radio off.'
    } elseif (!$KeepVise -and (Test-Path -LiteralPath (Join-Path $bin 'xinput1_4.dll')) -and
        !(Get-ViseState $bin).Managed) {
        Write-Warn 'This runner already has an XInput loader (possibly Weather Fix). VISE would replace it.'
        if ((Test-Path -LiteralPath (Join-Path $bin 'xinput1_4.dll.pre-vise.bak')) -or
            !(Read-YesNo '  Let VISE back up and replace the current loader?' $false)) {
            Write-Err 'Installation stopped before replacing the loader. Verify the existing loader and backup first.'
            return $false
        }
    }
    return $true
}

function Get-InstalledModVersion([string]$dir) {
    $f = Join-Path $dir "plugins\$DATA_NAME\$VERSION_FILE"
    if (Test-Path -LiteralPath $f -PathType Leaf) { return (Get-Content -LiteralPath $f -Raw).Trim() }
    if (Test-Path -LiteralPath (Join-Path $dir "plugins\$DATA_NAME.asi") -PathType Leaf) { return 'unknown' }
    return $null
}

# A release laid out like the zip: <root>\README.txt, <root>\plugins\gta6-custom-radio.asi, <root>\plugins\gta6-custom-radio\...
function Find-ModPayload([string]$dir) {
    $asi = @(Get-ChildItem -LiteralPath $dir -Filter "$DATA_NAME.asi" -File -Recurse -Depth 3 -ErrorAction SilentlyContinue |
             Where-Object { (Split-Path -Leaf $_.DirectoryName) -ieq 'plugins' } | Select-Object -First 1)
    if ($asi.Count -eq 0) { return $null }
    return (Split-Path -Parent $asi[0].DirectoryName)
}

function Copy-ModFiles([string]$src, [string]$dir, [string]$profilePath) {
    $plugins = Join-Path $dir 'plugins'
    $data = if ($profilePath) { $profilePath } else { Join-Path $plugins $DATA_NAME }
    $fonts = Join-Path $plugins "$DATA_NAME\fonts"
    $srcFonts = Join-Path $src "plugins\$DATA_NAME\fonts"
    $fontFiles = @('barlow-OFL.txt','Barlow-SemiBold.ttf','BarlowCondensed-Bold.ttf')
    # Pre-HUD releases have neither SOURCE.txt nor a fonts folder.
    # Validate the complete bundle before replacing any installed files.
    if ((Test-Path -LiteralPath $srcFonts) -or (Test-Path -LiteralPath (Join-Path $src 'SOURCE.txt'))) {
        foreach ($font in $fontFiles) {
            $file = Join-Path $srcFonts $font
            if (!(Test-Path -LiteralPath $file -PathType Leaf) -or !(Get-Item -LiteralPath $file).Length) {
                throw "Incomplete radio package: missing or empty $font"
            }
        }
        New-Item -ItemType Directory -Force -Path $fonts | Out-Null
        foreach ($font in $fontFiles) {
            Copy-Item -LiteralPath (Join-Path $srcFonts $font) -Destination $fonts -Force
        }
    } else {
        Write-Info 'This older release has no HUD fonts. Keeping any installed fonts.'
    }
    New-Item -ItemType Directory -Force -Path $data | Out-Null
    Copy-Item -LiteralPath (Join-Path $src "plugins\$DATA_NAME.asi") -Destination (Join-Path $plugins "$DATA_NAME.asi") -Force
    $srcData = Join-Path $src "plugins\$DATA_NAME"
    # The HUD loads its theme next to the plugin, not from an integrated host's shared profile.
    # Fill gaps on updates without replacing a player's own font or button artwork.
    $srcTheme = Join-Path $srcData 'radio-menu-theme'
    $theme = Join-Path $plugins "$DATA_NAME\radio-menu-theme"
    if (Test-Path -LiteralPath $srcTheme -PathType Container) {
        $assets = @('body.ttf','heading.ttf')
        if (Test-Path -LiteralPath "$srcTheme\prompts" -PathType Container) {
            $assets += @(Get-ChildItem -LiteralPath "$srcTheme\prompts" -File -Filter '*.png' |
                ForEach-Object { "prompts\$($_.Name)" })
        }
        New-Item -ItemType Directory -Force -Path "$theme\prompts" | Out-Null
        foreach ($asset in $assets) {
            $from = Join-Path $srcTheme $asset
            $to = Join-Path $theme $asset
            if ((Test-Path -LiteralPath $from -PathType Leaf) -and !(Test-Path -LiteralPath $to)) {
                Copy-Item -LiteralPath $from -Destination $to
            }
        }
    }
    # The mod's own data: always the new version.
    foreach ($f in @('custom-index.lsix', 'dj-index.lsix')) {
        $s = Join-Path $srcData $f
        if (Test-Path -LiteralPath $s -PathType Leaf) { Copy-Item -LiteralPath $s -Destination (Join-Path $data $f) -Force }
    }
    foreach ($f in @('README.txt', 'LICENSE-NativeUI.txt', 'LICENSE-MinHook.txt', 'SOURCE.txt')) {
        $s = Join-Path $src $f
        if (Test-Path -LiteralPath $s -PathType Leaf) { Copy-Item -LiteralPath $s -Destination (Join-Path $data $f) -Force }
    }
    # Your files: only when you don't have them yet (new settings are added to radio.ini by the mod itself).
    $kept = @()
    foreach ($f in @('radio.ini', 'youtube.txt')) {
        $s = Join-Path $srcData $f
        $d = Join-Path $data $f
        if (-not (Test-Path -LiteralPath $s -PathType Leaf)) { continue }
        if (Test-Path -LiteralPath $d -PathType Leaf) { $kept += $f } else { Copy-Item -LiteralPath $s -Destination $d }
    }
    $music = Join-Path $data 'music'
    if (-not (Test-Path -LiteralPath $music -PathType Container)) {
        New-Item -ItemType Directory -Force -Path $music | Out-Null
        $note = Join-Path $srcData 'music\put your music here.txt'
        if (Test-Path -LiteralPath $note -PathType Leaf) { Copy-Item -LiteralPath $note -Destination $music }
    }
    if ($kept.Count -gt 0) { Write-Ok ("Kept your " + ($kept -join ' and ') + '; your music, logo and YouTube cache are untouched') }
}

function Install-Mod([string]$dir, [string]$profilePath) {
    Write-Host ''
    Write-Host '  GTA6 Custom Radio' -ForegroundColor White
    # An extracted release should install itself, not a different upstream build.
    if ((Test-Path -LiteralPath (Join-Path $ScriptDir "plugins\$DATA_NAME.asi") -PathType Leaf) -and
        (Test-Path -LiteralPath (Join-Path $ScriptDir 'SOURCE.txt') -PathType Leaf)) {
        Copy-ModFiles $ScriptDir $dir $profilePath
        $version = 'packaged'
        $sourceVersion = Join-Path $ScriptDir 'VERSION'
        if (Test-Path -LiteralPath $sourceVersion -PathType Leaf) { $version = (Get-Content -Raw -LiteralPath $sourceVersion).Trim() }
        Set-Content -LiteralPath (Join-Path $dir "plugins\$DATA_NAME\$VERSION_FILE") -Value $version -Encoding ASCII
        Write-Ok 'Installed the Custom Radio build packaged with this installer.'
        return $true
    }
    $have = Get-InstalledModVersion $dir
    $src = $null
    $latest = $null
    try {
        $rel = Get-LatestRelease $MOD_REPO
        $latest = Get-VersionText $rel.tag_name
        if ($have -and $have -eq $latest) {
            Write-Ok "GTA6 Custom Radio $have is up to date (files refreshed)"
        } elseif ($have) { Write-Info "Updating GTA6 Custom Radio $have -> $latest" }
        else { Write-Info "Installing GTA6 Custom Radio $latest" }
        $asset = @($rel.assets | Where-Object { $_.name -eq $MOD_ASSET } | Select-Object -First 1)
        if ($asset.Count -eq 0) { throw "release $latest has no $MOD_ASSET" }
        $work = New-WorkDir 'mod'
        $zip = Join-Path $work $MOD_ASSET
        Write-Info "Downloading $MOD_ASSET ($([math]::Round($asset[0].size / 1MB, 1)) MB)"
        Get-Download $asset[0].browser_download_url $zip
        $ex = Join-Path $work 'zip'
        Expand-Archive -LiteralPath $zip -DestinationPath $ex -Force
        $src = Find-ModPayload $ex
    } catch {
        Write-Warn "Couldn't download the latest release: $($_.Exception.Message)"
        $src = Find-ModPayload $ScriptDir   # the installer inside an unzipped release: use the files next to it
        if ($src) { Write-Info "Using the mod files next to the installer instead: $src"; $latest = 'local' }
    }
    if (-not $src) { Write-Err 'No mod files to install.'; return $false }
    Copy-ModFiles $src $dir $profilePath
    if ($latest -and $latest -ne 'local') {
        Set-Content -LiteralPath (Join-Path $dir "plugins\$DATA_NAME\$VERSION_FILE") -Value $latest -Encoding ASCII
    }
    Write-Ok "GTA6 Custom Radio $latest installed"
    return $true
}

function Invoke-Install([string]$preselected, [switch]$SkipVise) {
    Show-Banner
    $dir = $null
    if ($preselected) { $dir = Resolve-RunnerDir $preselected } else { $dir = Select-RunnerFolder }
    if (-not $dir) { Write-Warn 'Cancelled.'; return 1 }
    if (-not (Test-Path -LiteralPath $dir -PathType Container)) { Write-Err "Folder not found: $dir"; return 1 }
    Write-Host ''
    Write-Host "  Installing into: $dir" -ForegroundColor White
    if (-not (Wait-RunnerClosed $dir)) { return 3 }
    $layout = Get-RadioLayout $dir
    $mode = 'integrated'
    if (!$layout.Integrated -and !$layout.Incomplete) {
        $state = Get-ViseState $dir
        $mode = Select-ViseMode $state -SkipVise:$SkipVise
        if ($mode -eq 'cancel') { Write-Info 'Cancelled. No files changed.'; return 1 }
    }
    if (!(Test-RadioLayout $layout -KeepVise:($mode -eq 'keep'))) { return 1 }
    if ($mode -eq 'keep') {
        Write-Info 'Radio only. VISE, its settings and input plugins will stay unchanged.'
        Write-Info 'For the radio HUD, check that enable_overlay = true in vise.ini.'
    } elseif ($mode -eq 'install') {
        if (-not (Install-Vise $dir $state)) { Write-Err 'VISE is needed for the mod.'; return 1 }
        Set-ViseOverlay $dir
    }
    if (-not (Install-Mod $layout.Target $layout.Data)) { return 1 }
    if ($mode -eq 'install') { Set-LarpMnk $layout.Target }
    $data = $layout.Data
    Write-Host ''
    Write-Host '  ------------------------------------------------------------------' -ForegroundColor DarkGray
    Write-Ok 'All done.'
    Write-Host ''
    Write-Host '  Next:' -ForegroundColor White
    Write-Host "    1. Put your music (MP3, FLAC, WAV, OGG, MP4, M4A) in:  $data\music" -ForegroundColor Gray
    Write-Host "    2. Optional: YouTube / YouTube Music links in $data\youtube.txt" -ForegroundColor Gray
    if ($mode -eq 'keep' -and !$state.Complete) {
        Write-Warn 'Install a compatible VISE runtime before starting the game.'
    } else {
        Write-Host '    3. Start the game, get in a car and pick Custom on the radio wheel.' -ForegroundColor Gray
    }
    Write-Host "    Settings: $data\radio.ini   Help: $data\README.txt" -ForegroundColor Gray
    Write-Host ''
    if ($Interactive -and (Read-YesNo '  Open your music folder now?' $true)) {
        try { Start-Process explorer.exe -ArgumentList ('"' + (Join-Path $data 'music') + '"') | Out-Null } catch { }
    }
    return 0
}

function Invoke-Uninstall([string]$preselected) {
    Show-Banner
    $dir = $null
    if ($preselected) { $dir = Resolve-RunnerDir $preselected } else { $dir = Select-RunnerFolder }
    if (-not $dir) { Write-Warn 'Cancelled.'; return 1 }
    $layout = Get-RadioLayout $dir
    if (!(Test-RadioLayout $layout -Uninstall)) { return 1 }
    $asi = Join-Path $layout.Target "plugins\$DATA_NAME.asi"
    $data = $layout.Data
    if ($layout.Integrated -and !(Test-Path -LiteralPath $asi -PathType Leaf)) {
        Write-Warn 'No external radio installed. The integrated radio belongs to this runner.'
        return 4
    }
    if (-not (Test-Path -LiteralPath $asi) -and -not (Test-Path -LiteralPath $data)) {
        Write-Warn "GTA6 Custom Radio isn't installed in $dir"
        return 4
    }
    if (-not (Wait-RunnerClosed $dir)) { return 3 }
    if (Test-Path -LiteralPath $asi) { Remove-Item -LiteralPath $asi -Force; Write-Ok "Removed plugins\$DATA_NAME.asi" }
    if ($layout.Integrated) {
        Write-Ok 'Shared profile kept. You can now re-enable the built-in radio.'
        return 0
    }
    if (Test-Path -LiteralPath $data) {
        Write-Host ''
        Write-Host "  $data holds your music, settings, YouTube links and YouTube cache." -ForegroundColor Gray
        if (Read-YesNo '  Delete that folder too?' $false) {
            Remove-Item -LiteralPath $data -Recurse -Force
            Write-Ok "Deleted $data"
        } else {
            $vf = Join-Path $data $VERSION_FILE
            if (Test-Path -LiteralPath $vf) { Remove-Item -LiteralPath $vf -Force }
            Write-Ok "Kept $data"
        }
    }
    Write-Host ''
    Write-Info 'VISE stays installed (other mods may use it). To remove it, use VISE''s own Install-VISE.cmd.'
    return 0
}

function Show-Usage {
    Write-Host 'GTA6 Custom Radio installer'
    Write-Host '  Install-GTA6-Custom-Radio.cmd                          menu'
    Write-Host '  Install-GTA6-Custom-Radio.cmd "<runner folder>"        install / update into that folder'
    Write-Host '  Install-GTA6-Custom-Radio.cmd /install "<runner folder>"    install/update the mod and VISE without questions'
    Write-Host '  Install-GTA6-Custom-Radio.cmd /install "<runner folder>" /skipvise    radio only, leave VISE unchanged'
    Write-Host '  Install-GTA6-Custom-Radio.cmd /uninstall "<runner folder>"  remove the mod (keeps your music and settings)'
    Write-Host 'Exit codes: 0 = OK, 1 = error, 3 = the game is running, 4 = nothing to uninstall'
}

# ---------------------------------------------------------------------------
# Entry point
# ---------------------------------------------------------------------------
$arg1 = if ($env:GTA6CR_ARG1) { $env:GTA6CR_ARG1.Trim() } else { '' }
$arg2 = if ($env:GTA6CR_ARG2) { $env:GTA6CR_ARG2.Trim() } else { '' }

try {
    $arg3 = $env:GTA6CR_ARG3
    if ($env:GTA6CR_ARG4 -or ($arg3 -and ($arg1 -notmatch '^(/|--?)install$' -or $arg3 -ne '/skipvise'))) {
        Show-Usage; exit 1
    }
    if ($arg1 -ne '') {
        switch -Regex ($arg1.ToLowerInvariant()) {
            '^(/|--?)install$' {
                if (!$arg2 -or $arg2.StartsWith('/')) { Show-Usage; exit 1 }
                $Interactive = $false
                exit (Invoke-Install $arg2 -SkipVise:($arg3 -eq '/skipvise'))
            }
            '^(/|--?)uninstall$' { if ($arg2 -eq '') { Show-Usage; exit 1 }; exit (Invoke-Uninstall $arg2) }
            '^(/\?|/help|--?help|-h)$' { Show-Usage; exit 0 }
            default {
                if ($arg2 -or $arg1.StartsWith('/') -or $arg1.StartsWith('-')) { Show-Usage; exit 1 }
                [void](Invoke-Install $arg1)   # a folder or .exe dropped onto the installer
                Wait-ForEnter
                exit 0
            }
        }
    }

    while ($true) {
        Show-Banner
        Write-Host '  What would you like to do?' -ForegroundColor White
        Write-Host ''
        Write-Host '    [1] Install / Update GTA6 Custom Radio   (choose whether to update VISE)' -ForegroundColor Green
        Write-Host '    [2] Uninstall GTA6 Custom Radio          (keeps your music, settings and VISE)' -ForegroundColor Yellow
        Write-Host '    [3] Open GTA6 Custom Radio on GitHub     (README, releases)' -ForegroundColor Cyan
        Write-Host '    [4] Report a problem                     (GitHub issues)' -ForegroundColor Cyan
        Write-Host '    [0] Exit' -ForegroundColor DarkGray
        Write-Host ''
        $choice = Read-PromptLine '  Select an option [1-4, 0 to exit]'
        if ($null -eq $choice) { break }
        switch ($choice.Trim()) {
            '1' { [void](Invoke-Install $null); Wait-ForEnter }
            '2' { [void](Invoke-Uninstall $null); Wait-ForEnter }
            '3' { Open-Url $MOD_PAGE; Start-Sleep -Milliseconds 800 }
            '4' { Open-Url $MOD_ISSUES; Start-Sleep -Milliseconds 800 }
            '0' { exit 0 }
            default { Write-Warn "Please type 1, 2, 3, 4 or 0."; Start-Sleep -Milliseconds 900 }
        }
    }
    exit 0
} catch {
    Write-Err $_.Exception.Message
    if ($_.InvocationInfo) { Write-Host "      at line $($_.InvocationInfo.ScriptLineNumber)" -ForegroundColor DarkGray }
    exit 1
}
