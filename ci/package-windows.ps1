# Builds the Windows packages of dettato.cpp: a core zip (dettato.dll, dettato_cli.exe, ggml and its CPU variants) and a
# Vulkan zip that unpacks over it, plus SHA256SUMS. Adapted from stems.cpp's ci/package-windows.ps1, and the same package
# contract, so a host that installs one can install the other. docs/RUNTIME_RELEASE.md describes the packages.
#
# The same script runs in .github/workflows/release.yml and on a developer machine.
#
#   ci\package-windows.ps1 -Version v0.1.0 [-BuildDir build-dist] [-OutDir dist] [-SkipTests] [-CheckModel dettato-f16.gguf]
#   ci\package-windows.ps1 -Version v0.1.0 -CpuOnly        # no Vulkan SDK needed: a quick check of the core package
#
# -CheckModel also runs the model tests of the build and transcribes through the staged dettato.dll on the CPU.
param(
    [Parameter(Mandatory = $true)][string]$Version,
    [string]$BuildDir = "build-dist",
    [string]$OutDir = "dist",
    [switch]$SkipTests,
    [switch]$CpuOnly,
    [string]$CheckModel = "",
    [int]$Jobs = 4
)

$ErrorActionPreference = "Stop"
Set-StrictMode -Version Latest

$root = Split-Path -Parent $PSScriptRoot
Set-Location $root

# The script clears its staging directory before each run: keep that inside this checkout.
$rootPrefix = [System.IO.Path]::GetFullPath($root).TrimEnd('\') + '\'
$buildPath = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($root, $BuildDir))
$outPath = [System.IO.Path]::GetFullPath([System.IO.Path]::Combine($root, $OutDir))
foreach ($path in $buildPath, $outPath) {
    if (-not $path.StartsWith($rootPrefix, [System.StringComparison]::OrdinalIgnoreCase)) { throw "$path must be inside $root" }
}
if ($Version -notmatch '^v\d+\.\d+\.\d+$') { throw "Version must look like v0.1.0" }
if ($Jobs -lt 1) { throw "-Jobs must be positive" }

function Fail([string]$message) {
    Write-Error "package-windows: $message"
    exit 1
}

function Invoke-Checked([string]$program, [string[]]$arguments) {
    & $program @arguments
    if ($LASTEXITCODE -ne 0) { Fail "$program exited with $LASTEXITCODE" }
}

# stdout of a native program, judged by its exit code alone.
function Get-Output([string]$program, [string[]]$arguments) {
    $saved = $ErrorActionPreference
    $ErrorActionPreference = "Continue"
    try { $out = & $program @arguments 2>$null } finally { $ErrorActionPreference = $saved }
    if ($LASTEXITCODE -ne 0) { Fail "$program $($arguments -join ' ') exited with ${LASTEXITCODE}: $($out -join "`n")" }
    return ($out -join "`n").Trim()
}

# The Visual C++ runtime, carried app-local, so nobody needs an administrator install of the redistributable. Windows
# looks in an executable's own folder before System32. It comes from the Visual Studio that built the package, and must be
# at least as new as its compiler: binaries from a newer toolset can crash on an older msvcp140.
$vcRuntimeNames = "msvcp140.dll", "vcruntime140.dll", "vcruntime140_1.dll"

function Get-VcRuntime([string]$buildDir) {
    # Everything comes from the build's own configuration, not from whichever
    # Visual Studio or CMake happens to be newest: the cache names the CMake
    # that configured it and the Visual Studio instance it used, and that
    # CMake's own version folder holds the compiler it found.
    $cache = Get-Content (Join-Path $buildDir "CMakeCache.txt")
    function Cached([string]$name) {
        $line = $cache | Where-Object { $_ -match "^$([regex]::Escape($name)):[A-Z]+=(.+)$" } | Select-Object -First 1
        if (-not $line) { Fail "$buildDir\CMakeCache.txt has no $name" }
        return ($line -replace "^[^=]+=", "")
    }
    $instance = [System.IO.Path]::GetFullPath((Cached "CMAKE_GENERATOR_INSTANCE"))
    $cmakeVersion = (& (Cached "CMAKE_COMMAND") -E capabilities | ConvertFrom-Json).version.string
    $compilerFile = Join-Path $buildDir "CMakeFiles\$cmakeVersion\CMakeCXXCompiler.cmake"
    if (-not (Test-Path $compilerFile)) { Fail "$compilerFile is missing; configure $buildDir with CMake $cmakeVersion" }
    $record = Get-Content $compilerFile -Raw
    if ($record -notmatch 'set\(CMAKE_CXX_COMPILER "([^"]+)"\)') { Fail "$compilerFile names no C++ compiler" }
    $compiler = [System.IO.Path]::GetFullPath($Matches[1])
    if (-not $compiler.StartsWith($instance.TrimEnd('\') + '\', [System.StringComparison]::OrdinalIgnoreCase)) {
        Fail "the compiler $compiler is not part of the Visual Studio at $instance"
    }
    # The compiler reports 19.MM; its runtime is 14.MM.
    if ($record -notmatch 'set\(CMAKE_CXX_COMPILER_VERSION "19\.(\d+)') { Fail "$compilerFile has no MSVC version" }
    $toolsetMinor = [int]$Matches[1]

    $versionFile = Join-Path $instance "VC\Auxiliary\Build\Microsoft.VCRedistVersion.default.txt"
    if (-not (Test-Path $versionFile)) { Fail "$instance has no VC redistributable version file" }
    $redist = Join-Path $instance "VC\Redist\MSVC\$((Get-Content $versionFile -Raw).Trim())\x64"

    $files = @()
    foreach ($name in $vcRuntimeNames) {
        $file = Join-Path $redist "Microsoft.VC143.CRT\$name"
        if (-not (Test-Path $file)) { Fail "$file is missing; install the MSVC v143 redistributable files" }
        $info = (Get-Item $file).VersionInfo
        if ($info.FileMajorPart -ne 14 -or $info.FileMinorPart -lt $toolsetMinor) {
            Fail "$name $($info.FileVersion) is older than the 14.$toolsetMinor compiler that built the package"
        }
        $files += $file
    }
    return $files
}

# Records every DLL a process loads, by the path Windows actually opened, by
# running it to exit as its debugger. Unlike listing a live process's modules
# it can't miss a short-lived one, and it sees backends loaded at run time.
if (-not ("DllLoadRecorder" -as [type])) { Add-Type -TypeDefinition @'
using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Text;

public static class DllLoadRecorder
{
    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    struct STARTUPINFO
    {
        public int cb;
        public string lpReserved, lpDesktop, lpTitle;
        public int dwX, dwY, dwXSize, dwYSize, dwXCountChars, dwYCountChars, dwFillAttribute, dwFlags;
        public short wShowWindow, cbReserved2;
        public IntPtr lpReserved2, hStdInput, hStdOutput, hStdError;
    }

    [StructLayout(LayoutKind.Sequential)]
    struct PROCESS_INFORMATION { public IntPtr hProcess, hThread; public int dwProcessId, dwThreadId; }

    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern bool CreateProcessW(string application, StringBuilder commandLine, IntPtr processAttributes,
        IntPtr threadAttributes, bool inheritHandles, uint flags, IntPtr environment, string directory,
        ref STARTUPINFO startup, out PROCESS_INFORMATION process);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool WaitForDebugEvent(byte[] debugEvent, uint milliseconds);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool ContinueDebugEvent(int processId, int threadId, uint status);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool TerminateProcess(IntPtr process, uint exitCode);
    [DllImport("kernel32.dll", SetLastError = true)]
    static extern bool CloseHandle(IntPtr handle);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)]
    static extern uint GetFinalPathNameByHandleW(IntPtr file, StringBuilder path, uint size, uint flags);

    const uint DEBUG_ONLY_THIS_PROCESS = 0x2, CREATE_NO_WINDOW = 0x08000000;
    const uint DBG_CONTINUE = 0x00010002, DBG_EXCEPTION_NOT_HANDLED = 0x80010001;
    const uint EXCEPTION_DEBUG_EVENT = 1, CREATE_PROCESS_DEBUG_EVENT = 3, EXIT_PROCESS_DEBUG_EVENT = 5,
        LOAD_DLL_DEBUG_EVENT = 6, EXCEPTION_BREAKPOINT = 0x80000003;
    // DEBUG_EVENT on x64: code, process id and thread id, then the union at 16.
    const int UNION = 16;

    public static List<string> Run(string exe, string commandLine, string directory, int timeoutMs, out int exitCode)
    {
        var startup = new STARTUPINFO();
        startup.cb = Marshal.SizeOf(startup);
        PROCESS_INFORMATION process;
        if (!CreateProcessW(exe, new StringBuilder(commandLine), IntPtr.Zero, IntPtr.Zero, false,
                DEBUG_ONLY_THIS_PROCESS | CREATE_NO_WINDOW, IntPtr.Zero, directory, ref startup, out process))
            throw new Win32Exception();
        var loaded = new List<string>();
        var debugEvent = new byte[256];
        int deadline = Environment.TickCount + timeoutMs;
        try
        {
            while (true)
            {
                int left = deadline - Environment.TickCount;
                if (left <= 0)
                {
                    TerminateProcess(process.hProcess, 1);
                    throw new TimeoutException(exe + " did not exit within " + (timeoutMs / 1000) + " s");
                }
                if (!WaitForDebugEvent(debugEvent, (uint)left)) continue;
                uint code = BitConverter.ToUInt32(debugEvent, 0);
                int processId = BitConverter.ToInt32(debugEvent, 4), threadId = BitConverter.ToInt32(debugEvent, 8);
                uint status = DBG_CONTINUE;
                if (code == EXCEPTION_DEBUG_EVENT)
                {
                    // The loader's initial breakpoint is ours; anything else is the program's.
                    if (BitConverter.ToUInt32(debugEvent, UNION) != EXCEPTION_BREAKPOINT) status = DBG_EXCEPTION_NOT_HANDLED;
                }
                else if (code == CREATE_PROCESS_DEBUG_EVENT || code == LOAD_DLL_DEBUG_EVENT)
                {
                    // Both start with the image's file handle, which the debugger must close.
                    var file = new IntPtr(BitConverter.ToInt64(debugEvent, UNION));
                    if (file != IntPtr.Zero)
                    {
                        if (code == LOAD_DLL_DEBUG_EVENT)
                        {
                            var path = new StringBuilder(1024);
                            if (GetFinalPathNameByHandleW(file, path, (uint)path.Capacity, 0) > 0)
                                loaded.Add(path.ToString().Replace(@"\\?\", ""));
                        }
                        CloseHandle(file);
                    }
                }
                else if (code == EXIT_PROCESS_DEBUG_EVENT)
                {
                    exitCode = BitConverter.ToInt32(debugEvent, UNION);
                    ContinueDebugEvent(processId, threadId, DBG_CONTINUE);
                    return loaded;
                }
                ContinueDebugEvent(processId, threadId, status);
            }
        }
        finally
        {
            CloseHandle(process.hThread);
            CloseHandle(process.hProcess);
        }
    }
}
'@ }

# Run a staged executable from an unrelated working directory and fail unless every Visual C++ runtime DLL it loads came
# from its own folder. The build machine has the runtime in System32 too, so this is what proves the package's copies load.
function Assert-AppLocalVcRuntime([string]$exe, [string[]]$arguments) {
    $folder = Split-Path -Parent ([System.IO.Path]::GetFullPath($exe))
    $commandLine = (@("`"$exe`"") + ($arguments | ForEach-Object { "`"$_`"" })) -join " "
    $exitCode = 0
    $loaded = [DllLoadRecorder]::Run($exe, $commandLine, $env:TEMP, 120000, [ref]$exitCode)
    if ($exitCode -ne 0) { Fail "$(Split-Path -Leaf $exe) $($arguments -join ' ') exited with $exitCode under the DLL check" }
    foreach ($name in $vcRuntimeNames) {
        $paths = @($loaded | Where-Object { (Split-Path -Leaf $_) -ieq $name })
        if ($paths.Count -eq 0) { Fail "$(Split-Path -Leaf $exe) $($arguments -join ' ') never loaded $name" }
        foreach ($path in $paths) {
            if ((Split-Path -Parent $path) -ne $folder) { Fail "$(Split-Path -Leaf $exe) loaded $name from $path, not from the package" }
        }
    }
    Write-Host "app-local VC runtime: $(Split-Path -Leaf $exe) loads it from its own folder"
}

# --- toolchain --------------------------------------------------------------

$found = Get-Command cmake.exe -ErrorAction SilentlyContinue
$cmake = if ($found) { $found.Source } else {
    "Community", "Professional", "Enterprise", "BuildTools" |
        ForEach-Object { "C:\Program Files\Microsoft Visual Studio\2022\$_\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" } |
        Where-Object { Test-Path $_ } | Select-Object -First 1
}
if (-not $cmake) { Fail "CMake was not found on PATH or in Visual Studio 2022" }
$ctest = Join-Path (Split-Path -Parent $cmake) "ctest.exe"
if (-not $CpuOnly -and -not $env:VULKAN_SDK) { Fail "VULKAN_SDK is not set; install the Vulkan SDK" }
if ($CheckModel) {
    if (-not (Test-Path -LiteralPath $CheckModel -PathType Leaf)) { Fail "-CheckModel $CheckModel does not exist" }
    $CheckModel = (Resolve-Path -LiteralPath $CheckModel).Path
}
$ggmlCommit = (git -C ggml rev-parse HEAD).Trim()
if ($ggmlCommit -ne (git rev-parse HEAD:ggml).Trim()) { Fail "ggml is not at the commit this checkout pins; run git submodule update" }
if (git -C ggml status --porcelain --untracked-files=no) { Fail "ggml has local changes" }

# --- build ------------------------------------------------------------------

Invoke-Checked $cmake @(
    "-S", "cpp", "-B", $buildPath, "-G", "Visual Studio 17 2022", "-A", "x64",
    "-DDETTATO_NATIVE=OFF",
    "-DGGML_BACKEND_DL=ON",
    "-DGGML_CPU_ALL_VARIANTS=ON",
    "-DDETTATO_VULKAN=$(if ($CpuOnly) { 'OFF' } else { 'ON' })"
)
Invoke-Checked $cmake @("--build", $buildPath, "--config", "Release", "--parallel", "$Jobs")
$bin = Join-Path $buildPath "bin\Release"

if (-not $SkipTests) {
    $savedModel = $env:DETTATO_TEST_MODEL
    $env:DETTATO_TEST_MODEL = $CheckModel
    try { Invoke-Checked $ctest @("--test-dir", $buildPath, "-C", "Release", "--output-on-failure") }
    finally { $env:DETTATO_TEST_MODEL = $savedModel }
}

# --- stage ------------------------------------------------------------------

$stage = Join-Path $buildPath "package"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force $outPath | Out-Null

function Stage([string]$name, [string[]]$patterns) {
    $dir = Join-Path $stage $name
    New-Item -ItemType Directory -Force $dir | Out-Null
    foreach ($pattern in $patterns) {
        $files = @(Get-ChildItem -Path $bin -Filter $pattern -File)
        if ($files.Count -eq 0) { Fail "$name package: nothing matches $pattern in $bin" }
        foreach ($file in $files) { Copy-Item $file.FullName $dir }
    }
    return $dir
}

$coreDir = Stage "core" @("dettato_cli.exe", "dettato.dll", "dettato-ggml.dll", "dettato-ggml-base.dll", "dettato-ggml-cpu-*.dll")
foreach ($file in @(
    @("LICENSE", "LICENSE"), @("NOTICE", "NOTICE"), @("cpp\include\dettato\libdettato_v1.h", "libdettato_v1.h"),
    @("docs\RUNTIME_RELEASE.md", "RUNTIME_README.md"), @("ggml\LICENSE", "LICENSE-ggml.txt"),
    @("cpp\third_party\pocketfft\LICENSE.md", "LICENSE-pocketfft.md"), @("licenses\SciPy.txt", "LICENSE-SciPy.txt"),
    @("licenses\stems.cpp.txt", "LICENSE-stems.cpp.txt"))) {
    Copy-Item (Join-Path $root $file[0]) (Join-Path $coreDir $file[1])
}
$vcRuntime = Get-VcRuntime $buildPath
foreach ($file in $vcRuntime) { Copy-Item $file $coreDir }

$buildInfo = [ordered]@{
    service      = "dettato"
    version      = $Version
    commit       = (git rev-parse HEAD).Trim()
    dirty        = [bool](git status --porcelain --untracked-files=no)
    ggml_commit  = $ggmlCommit
    platform     = "windows-x64"
    backends     = @(if (-not $CpuOnly) { "vulkan" })
    vulkan_sdk   = $(if ($CpuOnly) { $null } else { Split-Path -Leaf $env:VULKAN_SDK })
    msvc_runtime = (Get-Item $vcRuntime[0]).VersionInfo.FileVersion
    built_utc    = (Get-Date).ToUniversalTime().ToString("yyyy-MM-ddTHH:mm:ssZ")
}
$utf8 = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllText((Join-Path $coreDir "BUILD-INFO.json"), ($buildInfo | ConvertTo-Json) + "`n", $utf8)

$archives = [ordered]@{ "dettato-$Version-windows-x64-core.zip" = $coreDir }
if (Test-Path (Join-Path $coreDir "dettato-ggml-vulkan.dll")) { Fail "the Vulkan backend leaked into the core package" }
if (-not $CpuOnly) { $archives["dettato-$Version-windows-x64-vulkan.zip"] = Stage "vulkan" @("dettato-ggml-vulkan.dll") }

# --- check the staged core from outside it -----------------------------------
#
# From a scratch folder that holds no ggml, the way a DAW runs: the tool must start with only what core ships, and
# dettato.dll, loaded by absolute path from a foreign executable, must find its CPU backend in its own folder.

$scratch = Join-Path ([System.IO.Path]::GetTempPath()) ("dettato-package-check-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Force $scratch | Out-Null
try {
    $abiTest = Get-ChildItem -Path $buildPath -Recurse -Filter "dettato_abi_test.exe" | Where-Object { $_.FullName -notlike "$scratch*" } | Select-Object -First 1
    Copy-Item $abiTest.FullName $scratch
    Push-Location $scratch
    try {
        $cli = Join-Path $coreDir "dettato_cli.exe"
        $reported = Get-Output $cli @("--version")
        if ("v$reported" -ne $Version) { Fail "dettato_cli.exe reports $reported but the package is $Version; update project(VERSION) in cpp/CMakeLists.txt" }
        if ((Get-Output $cli @("--list-devices")) -notmatch "CPU") { Fail "the staged dettato_cli.exe lists no CPU" }
        Assert-AppLocalVcRuntime $cli @("--list-devices")
        $abiArgs = @((Join-Path $coreDir "dettato.dll"), $Version.TrimStart("v"))
        if ($CheckModel) { $abiArgs += $CheckModel, "cpu" }
        Write-Host (Get-Output (Join-Path $scratch "dettato_abi_test.exe") $abiArgs)
    } finally {
        Pop-Location
    }
} finally {
    Remove-Item -Recurse -Force $scratch -ErrorAction SilentlyContinue
}
Write-Host "staged core checked from outside its folder"

# --- zip and checksum -------------------------------------------------------

$existing = @(Get-ChildItem -LiteralPath $outPath -File)
if (@($existing | Where-Object { $_.Name -notmatch '^(dettato-v\d+\.\d+\.\d+-windows-x64-(core|vulkan)\.zip|SHA256SUMS)$' }).Count) {
    Fail "OutDir contains files that are not dettato.cpp package outputs: $outPath"
}
if ($existing.Count) { $existing | Remove-Item -Force }

Add-Type -AssemblyName System.IO.Compression.FileSystem
$sums = ""
foreach ($entry in $archives.GetEnumerator()) {
    $zip = Join-Path $outPath $entry.Key
    [System.IO.Compression.ZipFile]::CreateFromDirectory($entry.Value, $zip, [System.IO.Compression.CompressionLevel]::Optimal, $false)
    $hash = (Get-FileHash -Algorithm SHA256 $zip).Hash.ToLowerInvariant()
    $sums += "$hash  $($entry.Key)`n"
    Write-Host ("{0,-44} {1,8:N1} MB  {2}" -f $entry.Key, ((Get-Item $zip).Length / 1MB), $hash)
}
[System.IO.File]::WriteAllText((Join-Path $outPath "SHA256SUMS"), $sums, $utf8)
Write-Host "packages -> $outPath"
