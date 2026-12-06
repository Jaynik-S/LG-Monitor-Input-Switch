$csc = "$env:WINDIR\Microsoft.NET\Framework64\v4.0.30319\csc.exe"
& $csc /nologo /target:winexe /platform:anycpu /out:"$PSScriptRoot\UltraFineSwitch.exe" /win32icon:"$PSScriptRoot\icon.ico" `
    /r:System.Windows.Forms.dll /r:System.Drawing.dll /r:System.Management.dll /r:System.dll "$PSScriptRoot\UltraFineSwitch.cs"

