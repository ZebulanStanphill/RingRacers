<#
.SYNOPSIS
Builds Ring Racers for UWP (Xbox Dev Mode).

.DESCRIPTION
Builds the engine (the repository this folder is in) as a static library with the
ninja-x64_windows_uwp_vcpkg-release preset, builds SDL2 for UWP with OpenGL ES
through ANGLE (patches/sdl-angle.patch), a fix for controllers showing up twice
(patches/sdl-controller-duplicates.patch) and a way for Direct3D 12 to take the
window from ANGLE and give it back (patches/sdl-egl-surface-handoff.patch),
sets the game audio category (patches/sdl-game-effects.patch),
downloads ANGLE into deps/, then generates and builds the UWP launcher solution in
build/. patches/, deps/ and build/ are beside this script, in uwp/.

The package's version is Ring Racers' version followed by GITHUB_RUN_NUMBER (0 when
it isn't set), for example 2.4.0.123.

Run from an x64 Visual Studio 2022 developer shell with VCPKG_ROOT set.
#>
param(
	[ValidateSet("auto", "off", "generate", "use")]
	[string]$Pgo = $(if ($env:RR_PGO) { $env:RR_PGO } else { "auto" })
)
$ErrorActionPreference = "Stop"

# $Root is uwp/, the launcher and everything only the UWP app needs; $Source is the engine, the repository's top folder
$Root = $PSScriptRoot
$Source = Split-Path -Parent $Root
$Preset = "ninja-x64_windows_uwp_vcpkg-release"
$LibBuild = Join-Path $Source "build/$Preset"
$UwpBuild = Join-Path $Root "build"

# worleydl's SDL2 for UWP, and our patches to it: switching it from Mesa to ANGLE, keeping controllers from showing up
# twice, and letting Direct3D 12 take the window from ANGLE and give it back
$SdlCommit = "c5f2ce7c4f792d4e42c81551fcb385dae96d98ce"
$SdlPatches = "sdl-angle.patch", "sdl-controller-duplicates.patch", "sdl-egl-surface-handoff.patch", "sdl-game-effects.patch"
$AngleVersion = "2.1.14"
$AngleSha256 = "566F78D4FAB2086E694DC8F1EDCDB498EE549DADE8A198CA95246CFDD0632E98"

$Deps = Join-Path $Root "deps"
$SdlSource = Join-Path $Deps "SDL"
$SdlBuild = Join-Path $Deps "SDL-build"
# msbuild puts UWP project output in a subfolder named after the project
$SdlOut = Join-Path $SdlBuild "SDL2-UWP"
$Angle = Join-Path $Deps "ANGLE"

function Exec([scriptblock]$Command) {
	& $Command
	if ($LASTEXITCODE -ne 0) {
		throw "Command failed with exit code ${LASTEXITCODE}: $Command"
	}
}

if ($env:VSCMD_ARG_TGT_ARCH -ne "x64") {
	throw "Run this from an x64 Visual Studio 2022 developer shell (e.g. 'x64 Native Tools Command Prompt for VS 2022', then 'powershell')."
}
# The developer shell doesn't always put Visual Studio's bundled clang-cl on PATH
$VsLlvm = Join-Path $env:VCINSTALLDIR "Tools\Llvm\x64\bin"
if (-not (Get-Command "clang-cl" -ErrorAction SilentlyContinue) -and (Test-Path (Join-Path $VsLlvm "clang-cl.exe"))) {
	$env:PATH = "$VsLlvm;$env:PATH"
}
foreach ($Tool in "git", "cmake", "ninja", "clang-cl", "msbuild") {
	if (-not (Get-Command $Tool -ErrorAction SilentlyContinue)) {
		throw "$Tool was not found in PATH."
	}
}
if (-not $env:VCPKG_ROOT -or -not (Test-Path (Join-Path $env:VCPKG_ROOT "scripts/buildsystems/vcpkg.cmake"))) {
	throw "VCPKG_ROOT must point to a vcpkg checkout."
}

if (-not (Test-Path (Join-Path $Source "CMakePresets.json"))) {
	throw "The engine's CMakePresets.json was not found in $Source; run this script from its place in the repository."
}

# Use only committed training data, never stray captures from a local session.
$RawProfiles = @(git -C $Root ls-files -- 'pgo/*.profraw' | ForEach-Object { Join-Path $Root $_ })
if ($LASTEXITCODE -ne 0) { throw "Could not list committed PGO profiles" }
if ($Pgo -eq "auto") { $Pgo = if ($RawProfiles.Count) { "use" } else { "off" } }
Write-Host "PGO mode: $Pgo"
$ClangCl = (Get-Command clang-cl -ErrorAction Stop).Source
$LlvmBin = Split-Path $ClangCl
$LlvmLib = Join-Path $LlvmBin "llvm-lib.exe"
$LldLink = Join-Path $LlvmBin "lld-link.exe"
foreach ($ToolPath in $LlvmLib, $LldLink) {
	if (-not (Test-Path $ToolPath)) {
		throw "$ToolPath was not found beside $ClangCl."
	}
}
$EnginePgo = @("-DSRB2_CONFIG_PGO_GENERATE=OFF", "-DSRB2_CONFIG_PGO_USE=")
$AppPgo = @("-DRR_PGO_GENERATE=OFF", "-DRR_PGO_CLANG_CL=$($ClangCl.Replace('\', '/'))")
$EngineLto = @("-DCMAKE_AR=$($LlvmLib.Replace('\', '/'))", "-DSRB2_CONFIG_THINLTO=ON")
$AppLto = @("-DRR_LLD_LINK=$($LldLink.Replace('\', '/'))")
if ($Pgo -eq "generate") {
	$EnginePgo = @("-DSRB2_CONFIG_PGO_GENERATE=ON", "-DSRB2_CONFIG_PGO_USE=")
	$AppPgo[0] = "-DRR_PGO_GENERATE=ON"
}
if ($Pgo -eq "use") {
	if (-not $RawProfiles.Count) { throw "PGO use needs committed pgo/*.profraw files" }
	$ClangVersionText = & $ClangCl --version
	if ($LASTEXITCODE -ne 0) { throw "Could not query clang-cl version" }
	$VersionMatch = [regex]::Match(($ClangVersionText -join "`n"), 'clang version (\d+\.\d+\.\d+)')
	if (-not $VersionMatch.Success) { throw "Could not parse clang-cl version: $ClangVersionText" }
	$LlvmVersion = $VersionMatch.Groups[1].Value
	$Profdata = Join-Path (Split-Path $ClangCl) "llvm-profdata.exe"
	if (-not (Test-Path $Profdata)) {
		# VS sometimes ships clang-cl without llvm-profdata. Extract only the tool
		# from the identical upstream LLVM release; do not change the compiler.
		$ToolDir = Join-Path $Deps "llvm-$LlvmVersion"
		$Profdata = Join-Path $ToolDir "bin/llvm-profdata.exe"
		if (-not (Test-Path $Profdata)) {
			if (-not (Get-Command 7z -ErrorAction SilentlyContinue)) {
				throw "Install 7-Zip or put LLVM $LlvmVersion llvm-profdata.exe beside $ClangCl"
			}
			New-Item -ItemType Directory -Force $ToolDir | Out-Null
			$Installer = Join-Path $ToolDir "LLVM-$LlvmVersion-win64.exe"
			Invoke-WebRequest -UseBasicParsing "https://github.com/llvm/llvm-project/releases/download/llvmorg-$LlvmVersion/LLVM-$LlvmVersion-win64.exe" -OutFile $Installer
			Exec { 7z x -y "-o$ToolDir" $Installer 'bin/llvm-profdata.exe' }
		}
	}
	$ProfdataVersion = & $Profdata --version
	if ($LASTEXITCODE -ne 0 -or ($ProfdataVersion -join "`n") -notmatch "LLVM version $([regex]::Escape($LlvmVersion))(?![\d.])") {
		throw "llvm-profdata must match clang-cl $LlvmVersion exactly: $Profdata"
	}
	New-Item -ItemType Directory -Force $UwpBuild | Out-Null
	$MergedProfile = Join-Path $UwpBuild "ringracers.profdata"
	Exec { & $Profdata merge -o $MergedProfile @RawProfiles }
	$EnginePgo = @("-DSRB2_CONFIG_PGO_GENERATE=OFF", "-DSRB2_CONFIG_PGO_USE=$($MergedProfile.Replace('\', '/'))")
}

Push-Location $Source
try {
	Exec { cmake --preset $Preset "-DCMAKE_C_COMPILER=$ClangCl" "-DCMAKE_CXX_COMPILER=$ClangCl" @EngineLto @EnginePgo }
	Exec { cmake --build --preset $Preset }
}
finally {
	Pop-Location
}

New-Item -ItemType Directory -Force $Deps | Out-Null

# deps/SDL is only patched when it's made, so it remembers the commit and patches it was made from, and is made again
# when they change
$SdlStamp = Join-Path $SdlSource "patches.stamp"
$SdlWanted = (@($SdlCommit) + ($SdlPatches | ForEach-Object { "$_ " + (Get-FileHash -Algorithm SHA256 (Join-Path $Root "patches/$_")).Hash })) -join "`n"
if ((Test-Path $SdlSource) -and (-not (Test-Path $SdlStamp) -or (Get-Content -Raw $SdlStamp).Trim() -ne $SdlWanted)) {
	Write-Host "SDL's commit or patches changed; fetching and patching it again."
	foreach ($Dir in $SdlSource, $SdlBuild) {
		if (Test-Path $Dir) {
			Remove-Item -Recurse -Force $Dir
		}
	}
}

if (-not (Test-Path $SdlSource)) {
	Exec { git init -q $SdlSource }
	Exec { git -C $SdlSource config core.autocrlf false }
	Exec { git -C $SdlSource config core.eol lf }
	Exec { git -C $SdlSource fetch -q --depth 1 https://github.com/worleydl/SDL-uwp-gl.git $SdlCommit }
	Exec { git -C $SdlSource checkout -q FETCH_HEAD }
	foreach ($SdlPatch in $SdlPatches) {
		Exec { git -C $SdlSource apply (Join-Path $Root "patches/$SdlPatch") }
	}
	Set-Content $SdlStamp $SdlWanted
}
# Forward slashes so a trailing separator doesn't escape the closing quote when the path has spaces
Exec { msbuild (Join-Path $SdlSource "VisualC-WinRT/SDL-UWP.vcxproj") -m -nologo -p:Configuration=Release -p:Platform=x64 "-p:OutDir=$($SdlBuild.Replace('\', '/'))/" }

if (-not (Test-Path (Join-Path $Angle "bin/UAP/x64/libGLESv2.dll"))) {
	$AnglePackage = Join-Path $Deps "angle.zip"
	$ProgressPreference = "SilentlyContinue"
	Invoke-WebRequest -UseBasicParsing "https://api.nuget.org/v3-flatcontainer/angle.windowsstore/$AngleVersion/angle.windowsstore.$AngleVersion.nupkg" -OutFile $AnglePackage
	if ((Get-FileHash -Algorithm SHA256 $AnglePackage).Hash -ne $AngleSha256) {
		throw "ANGLE.WindowsStore $AngleVersion download doesn't match the expected SHA-256."
	}
	Expand-Archive -Force $AnglePackage $Angle
}

New-Item -ItemType Directory -Force $UwpBuild | Out-Null
$LldWrapper = Join-Path $UwpBuild "lld-link-uwp.exe"
Exec { & $ClangCl /nologo /O2 /std:c++17 /EHsc (Join-Path $Root "lld_link_uwp.cpp") "/Fe:$LldWrapper" "/Fo:$(Join-Path $UwpBuild 'lld_link_uwp.obj')" }

# The package's version ends with the Build workflow's run number, so each build's package is newer than the last; a
# local build ends in 0
$PackageRevision = if ($env:GITHUB_RUN_NUMBER) { $env:GITHUB_RUN_NUMBER } else { "0" }
Exec { cmake -S $Root -B $UwpBuild -G "Visual Studio 17 2022" -A x64 @AppLto @AppPgo "-DRR_PACKAGE_REVISION=$PackageRevision" "-DRR_DIR=$($LibBuild.Replace('\', '/'))" "-DSDL_DIR=$($SdlOut.Replace('\', '/'))" "-DANGLE_DIR=$($Angle.Replace('\', '/'))" }
Exec { cmake --build $UwpBuild --config Release }

Write-Host ""
Write-Host "Built. Open uwp\build\ring-racers-ze.sln in Visual Studio 2022 to deploy to your Xbox or create an app package."
