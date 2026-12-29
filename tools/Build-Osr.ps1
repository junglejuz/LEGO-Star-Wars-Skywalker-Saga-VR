# Build-Osr.ps1 - builds legoswvr's own ofxr_osr.dll from references\larp-vr-main (GPL-3.0 / LGPL-3.0, OFXR-Bridge) with the changes in
# third_party\osr\patch.py. third_party\osr\src is that source with the changes already in it.
$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot -Parent; $ref = "$root\..\references\larp-vr-main\vr-package\osr\src"
$vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -property installationPath
$out = "$root\build64\osr"; $env:TMP = $env:TEMP = "$root\tmp"; $src = "$out\src"; New-Item -ItemType Directory -Force $out | Out-Null
if (Test-Path $ref) { & python "$root\third_party\osr\patch.py" "$ref" "$src"; if ($LASTEXITCODE) { throw 'patch failed' } }
else { if (Test-Path $src) { Remove-Item $src -Recurse -Force }; Copy-Item "$root\third_party\osr\src" $src -Recurse }      # the source with our changes already in it
$h = "$src\adapter"; $d = "$src\d3d12"; $fx = "fxc.exe /nologo /T cs_5_1 /O3 /WX /Ges /Qstrip_debug /Qstrip_reflect /I `"$h`" /I `"$d`""; $edge = '/DXRFG_LARP_STILL_EDGE=1 /DXRFG_LARP_CABIN=1'
$shaders = @(
 @('ConvertOsrDepth', '', 'osr_depth_convert', 'osr_depth_convert'), @('CalibrateOsrDepth', '', 'osr_depth_calibrate', 'osr_depth_convert'),
 @('ScaleColor', '', 'osr_color_scale', 'osr_color_scale'), @('ComposeOsrSameEyeMotion', '', 'osr_compose_motion', 'osr_compose_motion'),
 @('OsrFullClear', $edge, 'osr_full_clear', 'osr_full_warp'), @('OsrFullSplat', '', 'osr_full_splat', 'osr_full_warp'),
 @('OsrFullSplatHistory', $edge, 'osr_full_splat_history', 'osr_full_warp'), @('OsrFullSplatOffset', $edge, 'osr_full_splat_offset', 'osr_full_warp'),
 @('OsrFullResolve', $edge, 'osr_full_resolve', 'osr_full_warp'), @('OsrFullInpaint', '/DXRFG_LARP_MOVED_FILL=1', 'osr_full_inpaint', 'osr_full_warp'))
Set-Content "$out\env.bat" "@call `"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul" -Encoding ascii
$jobs = foreach ($s in $shaders) { $b = "$out\sh_$($s[2]).bat"; Set-Content $b @("@call `"$out\env.bat`"", "cd /d `"$out`"", "$fx /E $($s[0]) $($s[1]) /Fh $($s[2])_shader.hpp /Vn g_xrfg_$($s[2])_shader `"$d\$($s[3]).hlsl`" > sh_$($s[2]).log 2>&1 || exit /b 1") -Encoding ascii
  Start-Process cmd -ArgumentList "/c `"$b`"" -PassThru -WindowStyle Hidden }
foreach ($j in $jobs) { $null = $j.Handle; $j.WaitForExit(); if ($j.ExitCode) { Get-Content "$out\sh_*.log" | Select-String error; throw 'shader build failed' } }
$fl = "/nologo /EHsc /std:c++20 /utf-8 /MD /O2 /D_DISABLE_CONSTEXPR_MUTEX_CONSTRUCTOR /DNOMINMAX /DWIN32_LEAN_AND_MEAN /DXRFG_LARP_CABIN=1 /I`"$src\include`" /I."
$bat = @("@call `"$out\env.bat`"", "cd /d `"$out`"", "cl $fl /DNDEBUG /LD `"$h\adapter.cpp`" `"$d\osr_renderer.cpp`" `"$src\capture\two_frame_capture.cpp`" /MP /Fe:ofxr_osr.dll /link d3d12.lib dxgi.lib user32.lib /OPT:REF,ICF /Brepro || exit /b 1",
 "cl $fl `"$h\guide_test.cpp`" ofxr_osr.lib /Fe:guide_test.exe || exit /b 1", '.\guide_test.exe || exit /b 1', '.\guide_test.exe --submit || exit /b 1')
Set-Content "$out\build.bat" $bat -Encoding ascii
& cmd /c "$out\build.bat"; if ($LASTEXITCODE) { throw "OSR build failed ($LASTEXITCODE)" }
Copy-Item "$out\ofxr_osr.dll" "$root\third_party\osr\ofxr_osr.dll" -Force; Copy-Item "$h\abi.h" "$root\third_party\osr\abi.h" -Force; 'OSR built'
