param(
    [string]$Config = "Debug",
    [switch]$UpdateGolden
)

# Regression test: run every case with --frames 2 --screenshot, compare to tests/golden/<Case>.png
$ErrorActionPreference = "Stop"
Add-Type -AssemblyName System.Drawing
Add-Type -TypeDefinition @"
using System;
using System.Drawing;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class ImageDiff {
    // Compare RGB pixels (ignore alpha); return null if match, otherwise a description.
    public static string Compare(string goldenPath, string actualPath, int tolerance) {
        using (var a = new Bitmap(goldenPath))
        using (var b = new Bitmap(actualPath)) {
            if (a.Width != b.Width || a.Height != b.Height) {
                return string.Format("size mismatch: golden {0}x{1}, actual {2}x{3}",
                                     a.Width, a.Height, b.Width, b.Height);
            }
            int w = a.Width, h = a.Height;
            var rect = new Rectangle(0, 0, w, h);
            var da = a.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            var db = b.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
            try {
                byte[] rowA = new byte[w * 4];
                byte[] rowB = new byte[w * 4];
                long badPixels = 0;
                int maxDelta = 0;
                for (int y = 0; y < h; y++) {
                    Marshal.Copy(new IntPtr(da.Scan0.ToInt64() + (long)y * da.Stride), rowA, 0, w * 4);
                    Marshal.Copy(new IntPtr(db.Scan0.ToInt64() + (long)y * db.Stride), rowB, 0, w * 4);
                    for (int x = 0; x < w; x++) {
                        int o = x * 4;
                        for (int c = 0; c < 3; c++) {
                            int d = Math.Abs(rowA[o + c] - rowB[o + c]);
                            if (d > maxDelta) maxDelta = d;
                            if (d > tolerance) { badPixels++; break; }
                        }
                    }
                }
                if (badPixels > 0) {
                    return string.Format("{0} pixels differ (> tolerance {1}), max channel delta {2}",
                                         badPixels, tolerance, maxDelta);
                }
                return null;
            } finally {
                a.UnlockBits(da);
                b.UnlockBits(db);
            }
        }
    }
}
"@ -ReferencedAssemblies System.Drawing

$repoRoot  = Split-Path -Parent $PSScriptRoot
$exeDir    = Join-Path $repoRoot "build/$Config"
$goldenDir = Join-Path $PSScriptRoot "golden"
$outDir    = Join-Path $repoRoot "build/regression_out"
New-Item -ItemType Directory -Force -Path $goldenDir, $outDir | Out-Null

$cases = @("Triangle", "DrawInstanced", "ExecuteIndirect", "MultiViewports", "BezierSurface")
$tolerance = 2
$failures = @()

$env:DX12_NO_MESSAGEBOX = "1"

foreach ($case in $cases) {
    $exe = Join-Path $exeDir "$case.exe"
    $out = Join-Path $outDir "$case.png"
    $golden = Join-Path $goldenDir "$case.png"

    if (-not (Test-Path $exe)) {
        Write-Host "[SKIP] $case : $exe not found (build first)"
        $failures += $case
        continue
    }
    if (Test-Path $out) { Remove-Item $out -Force }

    $p = Start-Process -FilePath $exe -ArgumentList @("--frames", "2", "--screenshot", "`"$out`"") -PassThru -Wait
    if ($p.ExitCode -ne 0 -or -not (Test-Path $out)) {
        Write-Host "[FAIL] $case : run failed (exit $($p.ExitCode), screenshot exists: $(Test-Path $out))"
        $failures += $case
        continue
    }

    if ($UpdateGolden -or -not (Test-Path $golden)) {
        Copy-Item $out $golden -Force
        Write-Host "[GOLD] $case : golden written to tests/golden/$case.png"
        continue
    }

    $diff = [ImageDiff]::Compare($golden, $out, $tolerance)
    if ($null -eq $diff) {
        Write-Host "[PASS] $case"
    } else {
        Write-Host "[FAIL] $case : $diff"
        $failures += $case
    }
}

if ($failures.Count -gt 0) {
    Write-Host "Regression failed: $($failures -join ', ')"
    exit 1
}
Write-Host "Regression passed: $($cases.Count) cases"
