# Tries a locally built kernel on this PC's installed Zandex, for one start.
#
#   powershell -ExecutionPolicy Bypass -File tools\try-kernel-windows.ps1 [-Kernel FILE] [-Restore]
#
# Replaces \EFI\InstantOS\kernel.efi on the EFI system partition with
# build\INSTANTOS.EFI. The one it replaces is kept in D:\InstantOS-ESP-backup
# and as kernel.efi.old, which Troubleshoot's "Go back" (F9 as Zandex starts)
# boots. It is a trial of one start: update-manager (0.1.0-alpha.27 on) sees
# that the kernel is not the installed system's and puts that one back for the
# next. -Restore does the same from Windows.

param(
    [string]$Kernel = "$PSScriptRoot\..\build\INSTANTOS.EFI",
    [switch]$Restore
)

$ErrorActionPreference = "Stop"
$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $argList = "-NoProfile -NoExit -ExecutionPolicy Bypass -File `"$PSCommandPath`" -Kernel `"$Kernel`""
    if ($Restore) { $argList += " -Restore" }
    Start-Process powershell -Verb RunAs -ArgumentList $argList
    exit
}

$letter = (68..90 | ForEach-Object { [char]$_ } | Where-Object { -not (Test-Path "$($_):\") } | Select-Object -Last 1)
$esp = "$($letter):"
mountvol $esp /S
if ($LASTEXITCODE -ne 0) { throw "mountvol could not mount the EFI system partition." }
try {
    $live = "$esp\EFI\InstantOS\kernel.efi"
    if (-not (Test-Path $live)) { throw "No $($live): Zandex is not installed on this EFI partition." }
    $source = if ($Restore) { "$live.old" } else { (Resolve-Path $Kernel).Path }
    if (-not (Test-Path $source)) { throw "No $source." }
    $size = (Get-Item $source).Length
    if ((Get-PSDrive $letter).Free -lt 2 * $size + 1MB) { throw "Too little room on the EFI partition." }

    $backup = "D:\InstantOS-ESP-backup\kernel-$(Get-Date -Format yyyyMMdd-HHmmss)"
    New-Item -ItemType Directory -Force $backup | Out-Null
    Copy-Item $live "$backup\kernel.efi"
    Copy-Item $source "$live.new" -Force
    if ((Get-FileHash $source).Hash -ne (Get-FileHash "$live.new").Hash) { throw "The copy differs; nothing was replaced." }
    if (-not $Restore) { Copy-Item $live "$live.old" -Force }
    Move-Item "$live.new" $live -Force
    Write-Host "\EFI\InstantOS\kernel.efi is now $source ($size bytes); the one before is in $backup."
} finally {
    mountvol $esp /D | Out-Null
}
