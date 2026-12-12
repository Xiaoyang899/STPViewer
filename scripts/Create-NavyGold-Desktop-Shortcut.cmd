@echo off
setlocal
set "STP_NG_APP=%~dp0STPViewer-NavyGold.exe"
powershell.exe -NoProfile -Command "$ErrorActionPreference='Stop'; $appPath=$env:STP_NG_APP; if (!(Test-Path -LiteralPath $appPath -PathType Leaf)) { throw 'Extract the entire Navy Gold ZIP before making a shortcut.' }; $desktop=[Environment]::GetFolderPath('DesktopDirectory'); if (!(Test-Path -LiteralPath $desktop -PathType Container)) { throw 'Desktop folder unavailable.' }; $linkPath=Join-Path $desktop 'STP Viewer Navy Gold.lnk'; $shell=New-Object -ComObject WScript.Shell; $link=$shell.CreateShortcut($linkPath); if ((Test-Path -LiteralPath $linkPath) -and $link.TargetPath -ne $appPath) { throw 'A Navy Gold shortcut already points to a different folder. Rename that shortcut before creating this one.' }; $link.TargetPath=$appPath; $link.WorkingDirectory=Split-Path -Parent $appPath; $link.IconLocation=$appPath+',0'; $link.Description='STP Viewer V1.2.00 Navy Gold'; $link.Save(); Write-Host 'Desktop shortcut created: STP Viewer Navy Gold' "
if errorlevel 1 (
    if /i not "%~1"=="--no-pause" pause
    exit /b 1
)
if /i not "%~1"=="--no-pause" pause
