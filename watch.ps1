Add-Type -AssemblyName System.Windows.Forms
Add-Type -AssemblyName System.Drawing

# Prevent duplicate tray instances if the taskbar icon is clicked twice
$createdNew = $false
$mutex = New-Object System.Threading.Mutex($true, "Local\UltraFineUsbWatch_Mutex", [ref]$createdNew)
if (-not $createdNew) {
    exit
}

$config = @{
    Exe    = "D:\Jaynik\Other\Applications\nvAPI-i2c-writer\writeValueToDisplay.exe"
    Device = "VID_05AC&PID_024F"
}

Get-EventSubscriber | Where-Object { $_.SourceIdentifier -like "UltraFineSwitch*" } | Unregister-Event

$connectQuery = "SELECT * FROM __InstanceCreationEvent WITHIN 1 WHERE TargetInstance ISA 'Win32_PnPEntity' AND TargetInstance.PNPDeviceID LIKE 'USB\\VID_%' AND NOT TargetInstance.PNPDeviceID LIKE '%MI_%'"
$disconnectQuery = "SELECT * FROM __InstanceDeletionEvent WITHIN 1 WHERE TargetInstance ISA 'Win32_PnPEntity' AND TargetInstance.PNPDeviceID LIKE 'USB\\VID_%' AND NOT TargetInstance.PNPDeviceID LIKE '%MI_%'"

# USB connected to PC (Switch 1) -> Switch UltraFine to HDMI 1 (0x90)
Register-CimIndicationEvent -SourceIdentifier "UltraFineSwitch_ToPC" -Query $connectQuery -MessageData $config -Action {
    $id = $Event.SourceEventArgs.NewEvent.TargetInstance.PNPDeviceID
    $cfg = $Event.MessageData
    if ($id -like "*$($cfg.Device)*") {
        & $cfg.Exe 1 0x90 0xF4 0x50
    }
} | Out-Null

# USB disconnected from PC (Switch 2) -> Switch UltraFine to HDMI 2 (0x91)
Register-CimIndicationEvent -SourceIdentifier "UltraFineSwitch_ToLaptop" -Query $disconnectQuery -MessageData $config -Action {
    $id = $Event.SourceEventArgs.NewEvent.TargetInstance.PNPDeviceID
    $cfg = $Event.MessageData
    if ($id -like "*$($cfg.Device)*") {
        & $cfg.Exe 1 0x91 0xF4 0x50
    }
} | Out-Null

# Draw a 16x16 monitor icon for the System Tray
$bmp = New-Object System.Drawing.Bitmap(16, 16)
$g = [System.Drawing.Graphics]::FromImage($bmp)
$g.Clear([System.Drawing.Color]::FromArgb(0, 120, 215))
$g.FillRectangle([System.Drawing.Brushes]::White, 2, 3, 12, 8)
$g.FillRectangle([System.Drawing.Brushes]::White, 6, 12, 4, 2)
$g.Dispose()
$trayIconGraphic = [System.Drawing.Icon]::FromHandle($bmp.GetHicon())

# Build System Tray icon and right-click menu
$trayIcon = New-Object System.Windows.Forms.NotifyIcon
$trayIcon.Icon = $trayIconGraphic
$trayIcon.Text = "UltraFine USB Auto-Switch (Running)"
$trayIcon.Visible = $true

$menu = New-Object System.Windows.Forms.ContextMenuStrip

$toPcItem = $menu.Items.Add("Switch UltraFine to PC (HDMI 1)")
$toPcItem.Add_Click({ & $config.Exe 1 0x90 0xF4 0x50 })

$toLaptopItem = $menu.Items.Add("Switch UltraFine to Laptop (HDMI 2)")
$toLaptopItem.Add_Click({ & $config.Exe 1 0x91 0xF4 0x50 })

$menu.Items.Add("-") | Out-Null

$exitItem = $menu.Items.Add("Exit")
$exitItem.Add_Click({
    Get-EventSubscriber | Where-Object { $_.SourceIdentifier -like "UltraFineSwitch*" } | Unregister-Event
    $trayIcon.Visible = $false
    $trayIcon.Dispose()
    $mutex.ReleaseMutex()
    $mutex.Dispose()
    [System.Windows.Forms.Application]::Exit()
})

$trayIcon.ContextMenuStrip = $menu

# Keep the background process alive until Exit is clicked
[System.Windows.Forms.Application]::Run()