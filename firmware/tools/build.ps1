param(
    [ValidateSet("firmware", "hardware", "auto", "tests")][string]$Mode = "firmware",
    [switch]$Llvm,
    [string]$GccRoot = "C:/ENV/EmbeddedToolchain"
)
$ErrorActionPreference = "Stop"
$taskPreviousTmp = $env:TMP
$taskPreviousTemp = $env:TEMP
Push-Location (Split-Path $PSScriptRoot)
try {
    $taskTemp = Join-Path (Get-Location) "build/tmp"
    New-Item -ItemType Directory -Path $taskTemp -Force | Out-Null
    $env:TMP = $taskTemp
    $env:TEMP = $taskTemp
    if ($Mode -eq "tests") {
        & xmake f -c -p mingw -a x86_64 --host_tests=y --buildir=build/host-tests -y
        if ($LASTEXITCODE) { throw "xmake configure failed" }
        & xmake -y tests
        if ($LASTEXITCODE) { throw "host test build failed" }
        & xmake run tests
        if ($LASTEXITCODE) { throw "host tests failed" }
    } else {
        $taskHardware = if ($Mode -eq "hardware") { "y" } else { "n" }
        $taskAuto = if ($Mode -eq "auto") { "y" } else { "n" }
        $taskLlvm = if ($Llvm) { "y" } else { "n" }
        & xmake f -c -p cross -a arm --host_tests=n "--hardware_test=$taskHardware" "--autostart=$taskAuto" "--arm_llvm=$taskLlvm" "--arm_gcc_root=$GccRoot" "--buildir=build/$Mode" -m release -y
        if ($LASTEXITCODE) { throw "xmake configure failed" }
        & xmake -y underwater
        if ($LASTEXITCODE) { throw "firmware build failed" }
    }
} finally {
    $env:TMP = $taskPreviousTmp
    $env:TEMP = $taskPreviousTemp
    Pop-Location
}