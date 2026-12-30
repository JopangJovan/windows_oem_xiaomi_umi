@echo off
set F=C:\Windows\Microsoft.NET\FrameworkArm64\v4.0.30319
set W=C:\Windows\System32\WinMetadata
%F%\csc.exe /nologo /target:winexe /platform:anycpu /optimize+ /out:%~dp0Remote.exe /r:%F%\WPF\PresentationFramework.dll /r:%F%\WPF\PresentationCore.dll /r:%F%\WPF\WindowsBase.dll /r:%F%\System.Xaml.dll /r:%F%\System.Drawing.dll /r:%F%\System.Windows.Forms.dll /r:%F%\System.Runtime.dll /r:%F%\System.Runtime.InteropServices.WindowsRuntime.dll /r:%F%\System.Threading.Tasks.dll /r:%W%\Windows.Devices.winmd /r:%W%\Windows.Foundation.winmd /r:%F%\System.IO.Compression.dll %~dp0Remote.cs %~dp0Signal.cs %~dp0Scroller.cs %~dp0Air.cs
