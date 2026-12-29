param([Parameter(Mandatory=$true)][string]$PackageDir,
      [Parameter(Mandatory=$true)][string]$EvidenceDir,
      [string]$ExpectedVersion = $env:IFCN_RELEASE_VERSION,
      [string]$InstallerPath)
$ErrorActionPreference = 'Stop'
$package = (Resolve-Path $PackageDir).Path
New-Item -ItemType Directory -Force $EvidenceDir | Out-Null
$evidence = (Resolve-Path $EvidenceDir).Path
# Remove the compiler, build Python, Qt and Graphviz from the runtime search.
$env:PATH = "$package\bin;$env:SystemRoot\System32;$env:SystemRoot"
$env:PYTHONHOME = "$package\runtime\python"
$env:PYTHONPATH = "$package\python;$package\src\layout\backend\src\algorithm"
$env:PYTHONNOUSERSITE = '1'
$env:PYTHONDONTWRITEBYTECODE = '1'
$env:IFCN_LAYOUT_BINDINGS_DIR = "$package\python\lib"
$env:IFCN_LAYOUT_ROOT = "$package\src\layout\backend"
$env:IFCN_MAPPING_METRICS_EXE = "$package\bin\ifcn_mapping_metrics.exe"
$env:GVBINDIR = "$package\bin\graphviz"
$env:GV_PLUGIN_PATH = $env:GVBINDIR
$env:FONTCONFIG_PATH = "$package\etc\fonts"
$env:MPLCONFIGDIR = "$evidence\matplotlib"
$env:MPLBACKEND = 'Agg'
$env:QT_QPA_PLATFORM = 'offscreen'
Remove-Item Env:QT_PLUGIN_PATH -ErrorAction SilentlyContinue
Remove-Item Env:QT_QPA_PLATFORM_PLUGIN_PATH -ErrorAction SilentlyContinue

$version = & "$package\bin\fcnx_gui.exe" --version
if ($LASTEXITCODE -ne 0) { throw 'Packaged GUI version check failed' }
if ($ExpectedVersion -and $version -ne "iFCN $ExpectedVersion") {
    throw "Unexpected application version: $version"
}
Write-Output $version
& "$package\bin\fcnx_gui.exe" --check-tls
if ($LASTEXITCODE -ne 0) { throw 'Packaged Qt cannot use TLS' }
'digraph G { a -> b }' | & "$package\bin\dot.exe" -Tplain
if ($LASTEXITCODE -ne 0) { throw 'Packaged Graphviz cannot render a graph' }
& "$package\runtime\python\bin\python.exe" -c 'import numpy, scipy, scipy.optimize, matplotlib.pyplot, networkx; from lib import iFCN_Lab; print("Bundled Python and native extension imported")'
if ($LASTEXITCODE -ne 0) { throw 'Bundled classical backend import failed' }

# Use the same isolated interpreter and native tools as the ChatFCN panel.
$chatDir = Join-Path $evidence ("chatfcn-" + [guid]::NewGuid().ToString('N'))
$chatRequest = @{ mode = 'run'; lang = 'en'; source = 'module t(input a,b,output y); assign y=a^b; endmodule' }
$chatRequest | ConvertTo-Json -Compress | & "$package\runtime\python\bin\python.exe" -I -B -X utf8 `
    "$package\src\layout\python\ifcn\chatfcn.py" --build-dir "$package\bin" --output-dir $chatDir
if ($LASTEXITCODE -ne 0) { throw 'Bundled ChatFCN physical experiment failed' }
$chatReport = Get-Content -Raw -Encoding utf8 -LiteralPath "$chatDir\report.json" | ConvertFrom-Json
if (!$chatReport.ok -or $chatReport.runs[0].status -ne 'passed' -or
    $chatReport.runs[0].validation.passed_vectors -ne 4) {
    throw 'Bundled ChatFCN XOR2 failed waveform validation'
}

$env:IFCN_PULSE_DLL_DIR = "$package\bin"
Push-Location "$package\src\molecular\pulse"
try {
    & "$package\runtime\python\bin\python.exe" -B -c 'import solve, screen; assert screen.load_backend(screen.HERE).monitored'
    if ($LASTEXITCODE -ne 0) { throw 'Bundled PULSE solver import failed' }
    # Check exports and dependency resolution without requiring hardware on the runner.
    & "$package\runtime\python\bin\python.exe" -B -c 'import adaptive_device as a; m=a._library(None, modeling=True); assert m.db17_inputs and m.db17_near and m.db17_fields and a.cuda_backend(None).graph_used'
    if ($LASTEXITCODE -ne 0) { throw 'Bundled PULSE GPU plugins failed to load' }
    # Run in a fresh interpreter so the loader cannot reuse an already loaded cuFFT.
    & "$package\runtime\python\bin\python.exe" -B -c 'import adaptive_device as a; from pathlib import PurePosixPath; a.GPU=PurePosixPath(a.GPU.as_posix()); assert a.cuda_backend(None).graph_used and a._library(None, modeling=True).db17_fields'
    if ($LASTEXITCODE -ne 0) { throw 'PULSE GPU plugins failed with MSYS2 path separators' }
    if (!(Test-Path "$package\LICENSES\NVIDIA-CUDA.txt")) { throw 'CUDA license missing' }
} finally { Pop-Location }

@'
module release_and(a,b,y);
input a,b;
output y;
assign y = a & b;
endmodule
'@ | Set-Content -Encoding utf8 "$evidence\release_and.v"
& "$package\runtime\python\bin\python.exe" `
    "$package\src\layout\backend\src\algorithm\main\test_normal_graph_draw.py" `
    --benchmark "$evidence\release_and.v" --output-dir "$evidence\classic" `
    --skip-figures --skip-latex --skip-stage-snapshots
if ($LASTEXITCODE -ne 0) { throw 'Bundled fixed 2DDWave layout failed' }
$generated = Get-ChildItem "$evidence\classic" -Filter '*.ifcn' | Select-Object -First 1
if (!$generated) { throw 'Classical backend produced no IFCN circuit' }
& "$package\bin\ifcn_mapping_metrics.exe" $generated.FullName
if ($LASTEXITCODE -ne 0) { throw 'Generated IFCN mapping failed' }

# Exercise the packaged Python front end, native rank optimizer and strict DRC.
$large = "$evidence\large"
& "$package\runtime\python\bin\python.exe" `
    "$package\src\layout\backend\src\algorithm\main\large_2ddwave.py" `
    --benchmark "$package\benchmarks\ISCAS85\c17.v" --output-dir $large
if ($LASTEXITCODE -ne 0) { throw 'Bundled 2DDWave-LGD Large layout failed' }
$circuit = Get-Item -LiteralPath "$large\c17_large_2ddwave.ifcn"
$report = Get-Content -Raw -LiteralPath "$large\c17_large_2ddwave_summary.json" | ConvertFrom-Json
if (!$circuit.Length -or $report.algorithm -ne '2ddwave_lgd_large' -or
    !$report.layout_legal -or !$report.input_sync_ok -or $report.repeat_crossings -ne 0 -or
    $report.checks -notcontains 'source_aware_crossings') {
    throw 'Bundled 2DDWave-LGD Large backend failed c17 validation'
}
& "$package\bin\ifcn_mapping_metrics.exe" $circuit.FullName --no-io-contraction
if ($LASTEXITCODE -ne 0) { throw 'Bundled c17 mapping failed' }

# Exercise Qt plugin loading, IFCN import, QCA mapping, and actual rendering.
$sample = Get-Item -LiteralPath "$package\results\Combinational\04-Fixed-2DDWave\TOY\xor2_demo\Fixed-2DDWave__TOY__xor2_demo.ifcn"
$env:IFCN_UI_SCREENSHOT_INPUT = $sample.FullName
$env:IFCN_UI_SCREENSHOT_VIEW = 'schematic'
$env:IFCN_UI_SCREENSHOT = "$evidence\windows-circuit.png"
& "$package\bin\fcnx_gui.exe"
if ($LASTEXITCODE -ne 0 -or !(Test-Path "$evidence\windows-circuit.png")) {
    throw 'Packaged GUI circuit rendering failed'
}

# The root launcher must also work after relocating the package into a path
# containing spaces; this is the executable users double-click.
$env:IFCN_UI_SCREENSHOT = "$evidence\windows-launcher.png"
& "$package\iFCN.exe" $sample.FullName
if ($LASTEXITCODE -ne 0) { throw 'Root Windows launcher failed' }
$deadline = (Get-Date).AddSeconds(60)
while (!(Test-Path "$evidence\windows-launcher.png") -and (Get-Date) -lt $deadline) {
    Start-Sleep -Milliseconds 200
}
if (!(Test-Path "$evidence\windows-launcher.png")) { throw 'Root launcher did not render the circuit' }
# Release file handles before moving the portable directory or upgrading in place.
Get-Process -Name fcnx_gui -ErrorAction SilentlyContinue |
    Where-Object { $_.Path -eq "$package\bin\fcnx_gui.exe" } |
    Wait-Process -Timeout 30
if ($InstallerPath) {
    $env:IFCN_UI_SCREENSHOT = "$evidence\windows-upgrade.png"
    $parent = Start-Process "$env:SystemRoot\System32\WindowsPowerShell\v1.0\powershell.exe" `
        -ArgumentList '-NoProfile', '-Command', 'Start-Sleep -Seconds 2' -PassThru -WindowStyle Hidden
    $upgrade = Start-Process -FilePath $InstallerPath -PassThru -Wait `
        -ArgumentList '/SP-', '/SILENT', '/NORESTART', '/NOCLOSEAPPLICATIONS', `
                      "/IFCNUPDATE=$($parent.Id)", "/DIR=`"$package`""
    if ($upgrade.ExitCode -ne 0 -or !$parent.HasExited) { throw 'In-place update failed' }
    $deadline = (Get-Date).AddSeconds(60)
    while (!(Test-Path $env:IFCN_UI_SCREENSHOT) -and (Get-Date) -lt $deadline) {
        Start-Sleep -Milliseconds 200
    }
    if (!(Test-Path $env:IFCN_UI_SCREENSHOT)) { throw 'Updated app did not relaunch' }
}
function Get-LayoutPaths([string]$Root) {
    Get-ChildItem -LiteralPath $Root -Recurse -File -Filter '*.ifcn' |
        ForEach-Object { [System.IO.Path]::GetRelativePath($Root, $_.FullName) }
}
$sourceResults = (Resolve-Path "$PSScriptRoot\..\..\..\results").Path
$expected = @(Get-LayoutPaths $sourceResults)
$installed = @(Get-LayoutPaths "$package\results")
if (Compare-Object $expected $installed) {
    throw 'Packaged layouts differ from the project results'
}
Write-Output 'Windows release runtime checks passed without MSYS2 on PATH.'
