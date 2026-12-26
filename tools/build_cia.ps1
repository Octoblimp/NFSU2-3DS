# Builds 3DS Files/NFSU2-3DS.cia (.elf/.3dsx/.smdh too).
#
# The project path contains spaces ("3DS Files" at the least), and devkitPro's
# Makefile template can't handle that: GNU Make's $(notdir ...) splits on
# whitespace, so the build breaks before a compiler runs. This script maps a
# temporary space-free drive letter onto "3DS Files" with `subst`, runs
# `make cia` there inside devkitPro's own msys2 bash (which has DEVKITPRO,
# DEVKITARM and PATH set), and unmaps the drive again even if the build fails.
#
# Usage: powershell -ExecutionPolicy Bypass -File tools/build_cia.ps1
#        ... -DriveLetter Y:   to force one particular mapping

param(
    # Left empty, the first free letter from the candidate list below is taken.
    # A letter `subst` already owns is never used: another project's build may
    # be running on it.
    [string]$DriveLetter = ""
)

$ErrorActionPreference = "Stop"

$root = Split-Path -Parent $PSScriptRoot
$projectDir = Join-Path $root "3DS Files"
$toolsBin = Join-Path $root "tools\3ds-bin"

if (-not (Test-Path $projectDir)) {
    throw "Project directory not found: $projectDir"
}

    # A mapping onto this very folder was left by a build that was killed before
    # its `finally` could unmap it. Drop it, or stray drives pile up in Explorer.
foreach ($line in (& subst.exe)) {
    if ($line -match '^([A-Za-z]):\\: => (.+)$' -and
        $matches[2].Trim().TrimEnd('\') -ieq $projectDir.TrimEnd('\')) {
        $stale = $matches[1].ToUpper() + ":"
        Write-Host "dropping stale $stale mapping onto the build folder"
        & subst.exe $stale /D | Out-Null
    }
}

# Every letter `subst` currently owns, as "Z:" strings. `subst` with no
# arguments prints one line per mapping, of the form "Z:\: => C:\some\path".
$substTaken = @()
foreach ($line in (& subst.exe)) {
    if ($line -match '^([A-Za-z]):') { $substTaken += ($matches[1].ToUpper() + ":") }
}

function Test-DriveFree($letter) {
    if ($substTaken -contains $letter) { return $false }
    # A real volume or a mapped network drive on that letter would be shadowed
    # by the subst, so those are out too.
    return -not (Test-Path ($letter + "\"))
}

if ($DriveLetter -ne "") {
    if ($DriveLetter -notmatch '^[A-Za-z]:$') {
        throw "-DriveLetter must look like 'Y:' -- got '$DriveLetter'"
    }
    $driveLetter = $DriveLetter.ToUpper()
    if (-not (Test-DriveFree $driveLetter)) {
        throw "$driveLetter is already in use (run 'subst $driveLetter /D' if it is a stale mapping) -- aborting so we don't clobber it."
    }
} else {
    $driveLetter = $null
    foreach ($cand in @("Z:", "Y:", "X:", "W:", "V:", "U:", "T:", "S:", "R:", "Q:")) {
        if (Test-DriveFree $cand) { $driveLetter = $cand; break }
    }
    if (-not $driveLetter) {
        throw "No free drive letter to map the build directory onto (tried Z: down to Q:)."
    }
}
Write-Host "Building from $driveLetter -> $projectDir"

# devkitPro's generated .d files record every source path as seen from the
# build drive ("/z/source/car.v.pica"), so a build directory left behind by a
# run on a *different* letter makes make fail with "No rule to make target".
# The letter is therefore stamped next to the objects, and a change wipes them.
$buildDir = Join-Path $projectDir "build"
$stampPath = Join-Path $buildDir ".subst-drive"
if (Test-Path $buildDir) {
    $prev = if (Test-Path $stampPath) { (Get-Content $stampPath -Raw).Trim() } else { "" }
    if ($prev -ne $driveLetter) {
        Write-Host "Build drive changed ('$prev' -> '$driveLetter') -- clearing stale objects."
        Remove-Item $buildDir -Recurse -Force
    }
}
New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
Set-Content -Path $stampPath -Value $driveLetter -Encoding ASCII

# The log's "build:" line is buildstamp.c's __DATE__ __TIME__, which only
# moves when that file is compiled -- so it is touched every build.
(Get-Item (Join-Path $projectDir "source\buildstamp.c")).LastWriteTime = Get-Date

# The 3DS's GPU freezes on a vertex shader output component that is left
# unwritten or written twice, while Azahar draws it fine, so the build refuses
# such a shader.
#
# Both scripts run from the repo root by a relative path: if the python on PATH
# is devkitPro's msys2 one, it cannot open an absolute Windows path.
$python = Get-Command python -ErrorAction SilentlyContinue
if ($python) {
    Push-Location $root
    try {
        & $python.Source "tools/pica_output_check.py"
        if ($LASTEXITCODE -ne 0) {
            throw "pica_output_check.py: a shader would hang the 3DS (see above)"
        }

        # The HOME Menu banner, its sound and the icon (3DS Files\meta\nfsu2),
        # from the PC data. Without the PC files the committed copies are used.
        & $python.Source "tools/make_banner.py"
        if ($LASTEXITCODE -ne 0) {
            Write-Warning "make_banner.py failed -- the committed banner in meta\nfsu2 is used"
        }
    } finally {
        Pop-Location
    }
} else {
    Write-Warning "python not on PATH -- the shader output check is skipped"
}

# The port is built and tested against libctru 2.4.1 (citro2d 1.6.0, citro3d
# 1.7.1). Newer libctru has hung or shown a black screen at boot, so warn up front.
$pacman = "C:\devkitPro\msys2\usr\bin\pacman.exe"
if (Test-Path $pacman) {
    $ctru = (& $pacman -Q libctru 2>$null) -replace '^libctru\s+', ''
    if ($ctru -and $ctru -notlike "2.4.1*") {
        Write-Warning ("libctru $ctru is installed; this port is tested on 2.4.1 only. " +
            "Newer libctru builds have hung or shown a black screen at boot. " +
            "Downgrade with pacman -U <cached libctru-2.4.1 package> if the build misbehaves.")
    }
}

& subst.exe $driveLetter $projectDir
if ($LASTEXITCODE -ne 0) {
    throw "subst failed to map $driveLetter to $projectDir"
}

try {
    function ToMsysPath($winPath) {
        # C:\foo\bar -> /c/foo/bar (msys-style), since msys make doesn't
        # reliably resolve "C:/foo/bar"-style paths passed as variable values.
        $drive = $winPath.Substring(0, 1).ToLower()
        $rest = ($winPath.Substring(2)) -replace '\\', '/'
        return "/$drive$rest"
    }
    $makerom = ToMsysPath (Join-Path $toolsBin "makerom.exe")
    $bannertool = ToMsysPath (Join-Path $toolsBin "bannertool.exe")
    $bashExe = "C:\devkitPro\msys2\usr\bin\bash.exe"

    if (-not (Test-Path $bashExe)) {
        throw "devkitPro msys2 bash not found at $bashExe -- update this script if devkitPro is installed elsewhere."
    }

    # Written to a temp script instead of passed as a -lc string: PowerShell's
    # argument marshalling to native exes doesn't reliably preserve embedded
    # quotes/spaces, so a long quoted -lc string gets re-split on its way to
    # bash.exe.
    $scriptPath = Join-Path $env:TEMP "nfsu2_build_cia.sh"
    # msys spells a drive-letter root "/z", lower case and without the colon.
    $msysDrive = "/" + $driveLetter.Substring(0, 1).ToLower()
    @"
cd $msysDrive
make cia MAKEROM="$makerom" BANNERTOOL="$bannertool"
"@ | Set-Content -Path $scriptPath -Encoding ASCII -NoNewline

    & $bashExe -l $scriptPath
    $buildExit = $LASTEXITCODE
    Remove-Item $scriptPath -ErrorAction SilentlyContinue
}
finally {
    & subst.exe $driveLetter /D
}

if ($buildExit -ne 0) {
    throw "make cia failed (exit $buildExit)"
}

$cia = Join-Path $projectDir "NFSU2-3DS.cia"
if (Test-Path $cia) {
    Write-Host "Built: $cia"
} else {
    throw "make cia reported success but $cia is missing"
}
