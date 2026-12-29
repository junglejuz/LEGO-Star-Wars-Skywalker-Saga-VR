@echo off
rem LEGO Star Wars: The Skywalker Saga VR - starts the game in VR through SteamVR, for this launch only
rem Steam must be running and the headset connected. Starting the game from Steam itself still runs it flat, without the mod.
cd /d "%~dp0"
if not exist "LEGOSTARWARSSKYWALKERSAGA_DX11.exe" echo This file belongs in the game's folder, next to LEGOSTARWARSSKYWALKERSAGA_DX11.exe & pause & exit /b 1
if not exist "legoswvr.dll" echo The VR mod is not installed: legoswvr.dll is missing. & pause & exit /b 1
"%SystemRoot%\System32\tasklist.exe" /fi "imagename eq steam.exe" | "%SystemRoot%\System32\find.exe" /i "steam.exe" >nul || (echo Starting Steam... & start "" steam:// & "%SystemRoot%\System32\timeout.exe" /t 12 /nobreak >nul)
set LEGOSWVR_VR=1
set SteamAppId=920210
set SteamGameId=920210
for /f "tokens=2,*" %%a in ('reg query "HKCU\Software\Valve\Steam" /v SteamPath 2^>nul') do set "ST=%%b"
if exist "%ST%\steamapps\common\SteamVR\steamxr_win64.json" set "XR_RUNTIME_JSON=%ST%\steamapps\common\SteamVR\steamxr_win64.json"
start "" "LEGOSTARWARSSKYWALKERSAGA_DX11.exe"
