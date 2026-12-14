$target = "C:\Users\Admin\Documents\RemoteWorkspaces\PS2-BLE-Gamepad-ESP32C3\original_ino_test\MO-PS2-TESTER.cmd"
$desktop = [Environment]::GetFolderPath("Desktop")
$shortcut = Join-Path $desktop "TLA PS2 Button Tester.lnk"
$wsh = New-Object -ComObject WScript.Shell
$link = $wsh.CreateShortcut($shortcut)
$link.TargetPath = $target
$link.WorkingDirectory = Split-Path $target
$link.Description = "Live PS2 button check via ESP32-C3 COM4"
$link.Save()
Write-Output $shortcut
