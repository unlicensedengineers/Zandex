# Puts a published Zandex image on this PC's EFI system partition as a live
# boot, "Zandex Live", from which the installer updates (or installs) the
# Zandex on this PC's disks. Run as Administrator (it asks for it):
#
#   powershell -ExecutionPolicy Bypass -File tools\install-live-esp.ps1 [-Version 0.1.0-alpha.N] [-Iso FILE] [-Next]
#
# 1. Gets the image: the newest alpha from pkg.zandex.org (or -Version, or a
#    local -Iso), checked against the published SHA-256, and takes iboot, the
#    kernel and the INITRD out of it with 7-Zip.
# 2. Backs up the whole EFI system partition to D:\InstantOS-ESP-backup\<time>.
# 3. Writes \EFI\ZandexLive\ only: iboot.efi, kernel.efi, initrd and an
#    iboot.cfg saying root=none (a live system: no disk is mounted as /) and
#    naming that kernel and INITRD. Nothing else on the partition changes: the
#    installed system's \EFI\InstantOS and Windows' files stay as they are.
#    (iboot reads the iboot.cfg beside itself from 0.1.0-alpha.17 on; older
#    images would boot the installed system instead, so they are refused.)
# 4. The installed system's boot files: when \EFI\InstantOS\iboot.cfg names
#    no kernel (an install made with install-limine-windows.ps1, which boots
#    \EFI\BOOT's INSTANTOS.EFI and INITRD), copies those two to
#    \EFI\InstantOS\kernel.efi and initrd and names them there, so it still
#    boots the same files, and an update (which writes \EFI\InstantOS's)
#    is what then starts.
# 5. The boot menu: with Limine (limine.conf in \EFI\Limine, \EFI\BOOT or
#    the root), a "/Zandex Live" entry (its old "/InstantOS (live,
#    installer)" entry is replaced by it: that would now start the installed
#    kernel); else
#    "Zandex Live" in the firmware's boot menu (bcdedit), and with -Next the
#    next restart goes there once.
#
# Then: restart, choose Zandex Live, sign in as Live; the installer opens and
# offers "Update Zandex" for the installed partition. After that the installed
# system updates itself (Settings > Updates). Run this again for a newer image.
# Everything is logged to D:\InstantOS-live-esp.log.

param(
    [string]$Version = "",
    [string]$Iso = "",
    [switch]$Next
)

$ErrorActionPreference = "Stop"
$principal = New-Object Security.Principal.WindowsPrincipal([Security.Principal.WindowsIdentity]::GetCurrent())
if (-not $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
    $argList = "-NoProfile -ExecutionPolicy Bypass -File `"$PSCommandPath`""
    if ($Version) { $argList += " -Version $Version" }
    if ($Iso) { $argList += " -Iso `"$Iso`"" }
    if ($Next) { $argList += " -Next" }
    Start-Process powershell -Verb RunAs -ArgumentList $argList
    exit
}

$log = "D:\InstantOS-live-esp.log"
Start-Transcript -Path $log -Force | Out-Null
$work = Join-Path $env:TEMP "zandex-live"
$sevenZip = @("$env:ProgramFiles\7-Zip\7z.exe", "${env:ProgramFiles(x86)}\7-Zip\7z.exe") | Where-Object { Test-Path $_ } | Select-Object -First 1
$entryName = "Zandex Live"
$dirName = "ZandexLive"

function Ask($question) {
    $answer = Read-Host "$question Type YES to go ahead"
    return $answer -eq "YES"
}

try {
    if (-not $sevenZip) { throw "7-Zip is needed to unpack the image (winget install 7zip.7zip)." }
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    New-Item -ItemType Directory -Force $work | Out-Null

    # ---- 1. the image ------------------------------------------------------------
    if (-not $Iso) {
        $index = Invoke-RestMethod "https://pkg.zandex.org/releases/index.json"
        $release = if ($Version) { $index | Where-Object { $_.version -eq $Version } | Select-Object -First 1 }
                   else { $index | Where-Object { $_.channel -eq "alpha" } | Select-Object -First 1 }
        if (-not $release) { throw "No published image $Version." }
        $file = $release.files | Where-Object { $_.name -like "*.iso" } | Select-Object -First 1
        $Iso = Join-Path $work $file.name
        Write-Host "Downloading Zandex $($release.version) ($([math]::Round($file.size / 1MB)) MB)..."
        Invoke-WebRequest "https://pkg.zandex.org/releases/$($release.version)/$($file.name)" -OutFile $Iso -UseBasicParsing
        $sum = (Get-FileHash $Iso -Algorithm SHA256).Hash.ToLower()
        if ($sum -ne $file.sha256) { throw "The download's SHA-256 is $sum, not the published $($file.sha256)." }
        Write-Host "Checked: SHA-256 $sum"
        $Version = $release.version
    }
    & $sevenZip e -y "-o$work\iso" $Iso "EFI\BOOT\efiboot.img" | Out-Null
    & $sevenZip e -y "-o$work\boot" "$work\iso\efiboot.img" "EFI\BOOT\BOOTX64.EFI" "EFI\BOOT\INSTANTOS.EFI" "EFI\BOOT\INITRD" | Out-Null
    foreach ($f in "BOOTX64.EFI", "INSTANTOS.EFI", "INITRD") {
        if (-not (Test-Path "$work\boot\$f")) { throw "The image has no EFI\BOOT\$f." }
    }
    # An iboot that reads the iboot.cfg beside itself says so in its log line
    # "[iBoot] iboot.cfg beside iboot read." (UTF-16 in the file).
    $bytes = [IO.File]::ReadAllBytes("$work\boot\BOOTX64.EFI")
    $hex = [BitConverter]::ToString($bytes)
    $mark = [BitConverter]::ToString([Text.Encoding]::Unicode.GetBytes("iboot.cfg beside iboot"))
    if (-not $hex.Contains($mark)) {
        throw "This image's iboot ($Version) reads only \EFI\InstantOS\iboot.cfg, so its live boot would start the installed system. Use 0.1.0-alpha.17 or newer."
    }

    # ---- 2. + 3. the EFI system partition ---------------------------------------
    $letter = (68..90 | ForEach-Object { [char]$_ } | Where-Object { -not (Test-Path "$($_):\") } | Select-Object -Last 1)
    mountvol "$($letter):" /S
    if ($LASTEXITCODE -ne 0) { throw "mountvol could not mount the EFI system partition." }
    $esp = "$($letter):"
    try {
        Write-Host "EFI system partition on $esp; it holds:"
        Get-ChildItem "$esp\EFI" | Format-Table Name, LastWriteTime -AutoSize | Out-String | Write-Host
        $free = (Get-PSDrive $letter).Free
        $need = (Get-ChildItem "$work\boot" | Measure-Object Length -Sum).Sum
        $installedCfg = "$esp\EFI\InstantOS\iboot.cfg"
        $seed = (Test-Path $installedCfg) -and -not ((Get-Content $installedCfg -Raw) -match '(?m)^\s*kernel=') -and
                (Test-Path "$esp\EFI\BOOT\INSTANTOS.EFI") -and (Test-Path "$esp\EFI\BOOT\INITRD")
        if ($seed) { $need += (Get-Item "$esp\EFI\BOOT\INSTANTOS.EFI").Length + (Get-Item "$esp\EFI\BOOT\INITRD").Length }
        $limine = @("$esp\EFI\Limine\limine.conf", "$esp\EFI\BOOT\limine.conf", "$esp\limine.conf", "$esp\boot\limine\limine.conf") |
                  Where-Object { Test-Path $_ } | Select-Object -First 1
        $old = Get-ChildItem "$esp\EFI\$dirName" -ErrorAction SilentlyContinue | Measure-Object Length -Sum
        if ($free + $old.Sum -lt $need + 1MB) { throw "The EFI partition has $([math]::Round($free / 1MB)) MB free; this needs $([math]::Round($need / 1MB)) MB." }

        $backup = "D:\InstantOS-ESP-backup\$(Get-Date -Format yyyyMMdd-HHmmss)"
        # Windows keeps its live boot store locked; bcdedit /export saves it.
        robocopy "$esp\" $backup /E /COPY:DT /R:1 /W:1 /NFL /NDL /NJH /NP /XF BCD BCD.LOG BCD.LOG1 BCD.LOG2 | Out-Null
        if ($LASTEXITCODE -ge 8) { throw "Backing up the EFI partition failed (robocopy $LASTEXITCODE)." }
        bcdedit /export "$backup\BCD-export" | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "bcdedit /export failed." }
        Write-Host "Backed up to $backup"

        $dir = "$esp\EFI\$dirName"
        New-Item -ItemType Directory -Force $dir | Out-Null
        # Each file written beside and then renamed over, so a failure leaves
        # the old one.
        foreach ($pair in @(@("BOOTX64.EFI", "iboot.efi"), @("INSTANTOS.EFI", "kernel.efi"), @("INITRD", "initrd"))) {
            Copy-Item "$work\boot\$($pair[0])" "$dir\$($pair[1]).new" -Force
            Move-Item "$dir\$($pair[1]).new" "$dir\$($pair[1])" -Force
        }
        $cfg = "# Zandex Live ($Version), written by tools\install-live-esp.ps1`r`n" +
               "root=none`r`nkernel=\EFI\$dirName\kernel.efi`r`ninitrd=\EFI\$dirName\initrd`r`n"
        [IO.File]::WriteAllText("$dir\iboot.cfg", $cfg, (New-Object Text.ASCIIEncoding))
        Write-Host "Wrote \EFI\$dirName ($Version):"
        Get-ChildItem $dir | Format-Table Name, Length -AutoSize | Out-String | Write-Host

        # ---- 4. the installed system's boot files ---------------------------------
        if ($seed) {
            foreach ($pair in @(@("INSTANTOS.EFI", "kernel.efi"), @("INITRD", "initrd"))) {
                if (-not (Test-Path "$esp\EFI\InstantOS\$($pair[1])")) {
                    Copy-Item "$esp\EFI\BOOT\$($pair[0])" "$esp\EFI\InstantOS\$($pair[1]).new" -Force
                    Move-Item "$esp\EFI\InstantOS\$($pair[1]).new" "$esp\EFI\InstantOS\$($pair[1])" -Force
                }
            }
            $text = (Get-Content $installedCfg -Raw).TrimEnd() + "`r`nkernel=\EFI\InstantOS\kernel.efi`r`ninitrd=\EFI\InstantOS\initrd`r`n"
            [IO.File]::WriteAllText("$installedCfg.new", $text, (New-Object Text.ASCIIEncoding))
            Move-Item "$installedCfg.new" $installedCfg -Force
            Write-Host "\EFI\InstantOS now names its own kernel and INITRD (copied from \EFI\BOOT); iboot.cfg:"
            Write-Host $text
        }

        # ---- 5. the boot menu: Limine ---------------------------------------------
        if ($limine) {
            $conf = [IO.File]::ReadAllText($limine)
            $nl = if ($conf.Contains("`r`n")) { "`r`n" } else { "`n" }
            $entry = "/$entryName$nl" +
                     "    comment: Zandex $Version from its initrd alone, no disk mounted: update or install from here$nl" +
                     "    protocol: efi$nl" +
                     "    path: boot():/EFI/$dirName/iboot.efi$nl" +
                     "    cmdline: root=none kernel=/EFI/$dirName/kernel.efi initrd=/EFI/$dirName/initrd$nl"
            # The old live entry (or ours from a run before) is replaced where it
            # stands, so default_entry's numbers still name the same entries.
            $pattern = [regex]'(?ms)^/(Zandex Live|InstantOS \(live, installer\))[ \t]*\r?\n.*?(?=^/[^/]|\z)'
            if ($pattern.IsMatch($conf)) {
                $conf = $pattern.Replace($conf, ($entry + $nl).Replace('$', '$$'), 1)
                $conf = $pattern.Replace($conf, '', -1, $pattern.Match($conf).Index + $entry.Length)
            } else {
                $conf = $conf.TrimEnd() + "$nl$nl" + $entry
            }
            [IO.File]::WriteAllText("$limine.new", $conf, (New-Object Text.ASCIIEncoding))
            Move-Item "$limine.new" $limine -Force
            Write-Host "Limine's menu ($($limine.Substring(2))) now reads:"
            Write-Host $conf
        }
    } finally {
        mountvol $esp /D | Out-Null
    }

    # ---- 5. the boot menu without Limine: a firmware entry ---------------------
    if ($limine) {
        Write-Host "Done. Restart and choose $entryName in Limine's menu; sign in as Live and the installer offers Update Zandex."
        return
    }
    $id = $null
    $current = $null
    foreach ($line in (bcdedit /enum firmware)) {
        if ($line -match '^identifier\s+(\{[0-9a-fA-F-]+\})') { $current = $Matches[1] }
        elseif ($line -match "^path\s+\\EFI\\$dirName\\iboot\.efi" -and $current) { $id = $current; break }
    }
    if ($id) {
        Write-Host "The firmware boot menu already has $entryName ($id)."
    } elseif (Ask "Add '$entryName' to the firmware boot menu (bcdedit)?") {
        $copy = bcdedit /copy "{bootmgr}" /d $entryName
        $id = [regex]::Match($copy, "\{[0-9a-fA-F-]+\}").Value
        if (-not $id) { throw "bcdedit /copy failed: $copy" }
        bcdedit /set $id path "\EFI\$dirName\iboot.efi" | Out-Null
        bcdedit /set "{fwbootmgr}" displayorder $id /addlast | Out-Null
        Write-Host "Added boot entry $id (remove: bcdedit /delete $id)."
    }

    # the next restart
    if ($Next -and $id) {
        bcdedit /set "{fwbootmgr}" bootsequence $id | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "bcdedit could not set the next boot." }
        Write-Host "The next restart starts $entryName once."
    }
    Write-Host "Done. Restart and choose $entryName in the boot menu; sign in as Live and the installer offers Update Zandex."
} catch {
    Write-Host "ERROR: $_" -ForegroundColor Red
} finally {
    Remove-Item -Recurse -Force $work -ErrorAction SilentlyContinue
    Stop-Transcript | Out-Null
    Read-Host "Press Enter to close"
}
