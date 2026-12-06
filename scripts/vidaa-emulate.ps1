[CmdletBinding()]
param(
    [string]$DumpDirectory = 'G:\tvdump',
    [ValidateSet('Shell', 'Boot')]
    [string]$Mode = 'Shell',
    [ValidateSet('a', 'b')]
    [string]$Slot = 'b',
    [string]$Distro = 'Ubuntu',
    [string]$QemuDirectory,
    [ValidateSet('none', 'gtk', 'sdl')]
    [string]$Display = 'none',
    [string]$SerialLog
)

$ErrorActionPreference = 'Stop'

if (!$QemuDirectory) {
    $qemu = Get-Command qemu-system-arm.exe -CommandType Application -ErrorAction SilentlyContinue |
        Select-Object -First 1
    if ($qemu) {
        $QemuDirectory = Split-Path -Parent $qemu.Source
    } else {
        $QemuDirectory = Join-Path $env:ProgramFiles 'qemu'
    }
}

$qemuSystem = Join-Path $QemuDirectory 'qemu-system-arm.exe'
$qemuImg = Join-Path $QemuDirectory 'qemu-img.exe'
foreach ($program in @($qemuSystem, $qemuImg)) {
    if (!(Test-Path -LiteralPath $program -PathType Leaf)) {
        throw "QEMU executable missing: $program. Set -QemuDirectory to the Windows QEMU installation."
    }
}

$flash = Get-Item -LiteralPath (Join-Path $DumpDirectory 'mmcblk0.img')
if ($flash.PSIsContainer) { throw 'Expected an uncompressed mmcblk0.img file.' }
$dump = $flash.Directory.FullName
if (!(Test-Path -LiteralPath (Join-Path $dump 'parts.csv') -PathType Leaf)) {
    throw "Partition map missing: $dump\parts.csv"
}
$Slot = $Slot.ToLowerInvariant()

$cache = Join-Path $env:LOCALAPPDATA 'vidaa-emulator\cache'
$run = Join-Path ([IO.Path]::GetTempPath()) ('vidaa-qemu-' + [guid]::NewGuid().ToString('N'))
$overlay = Join-Path $run 'flash.qcow2'
$kernel = Join-Path $run 'kernel'
$initramfs = Join-Path $run 'initramfs.gz'
$serial = 'stdio,id=serial,mux=on,signal=off'
if ($SerialLog) {
    $logPath = $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($SerialLog)
    $serial += ',logappend=on,logfile=' + $logPath.Replace(',', ',,')
}

[void][IO.Directory]::CreateDirectory($run)
try {
    & wsl.exe --distribution $Distro --cd $PSScriptRoot --exec python3 ./vidaa-qemu/prepare.py $dump $cache $run $Slot
    if ($LASTEXITCODE -ne 0) { throw 'Could not prepare the VIDAA VM. Check the WSL output above.' }

    # Only the backing file's spelling changes: /mnt/g/... becomes G:\...
    & $qemuImg rebase -u -f qcow2 -F raw -b $flash.FullName $overlay
    if ($LASTEXITCODE -ne 0) { throw 'Could not set the Windows backing path for the temporary eMMC overlay.' }

    $bootFlag = [int]($Slot -eq 'b')
    $cmdline = 'console=ttyAMA0,115200 loglevel=4 selinux=0 panic=1 platform=mi ' +
        "BOOT_MODE=EMMC FLASH_TYPE=EMMC MW_FLOW=enable bootflag=$bootFlag otaflag=85 vidaa.mode=$($Mode.ToLowerInvariant())"
    $disk = 'if=none,id=flash,format=qcow2,file=' + $overlay.Replace(',', ',,')
    $videoArgs = @()
    if ($Display -ne 'none') {
        # virtio-gpu gives the guest a /dev/fb0 (DRM_VIRTIO_GPU in the 4.19 kernel).
        $videoArgs = @('-device', 'virtio-gpu-pci')
    }
    $qemuArgs = @(
        '-machine', 'virt,highmem=off', '-cpu', 'cortex-a15', '-smp', '4', '-m', '1536',
        '-kernel', $kernel, '-initrd', $initramfs, '-append', $cmdline,
        '-drive', $disk, '-global', 'virtio-mmio.force-legacy=off',
        '-device', 'virtio-blk-device,drive=flash', '-nic', 'none',
        '-display', $Display, '-chardev', $serial, '-serial', 'chardev:serial',
        '-monitor', 'none', '-no-reboot'
    ) + $videoArgs

    if ($SerialLog) {
        $logFile = [IO.File]::Open($logPath, [IO.FileMode]::CreateNew)
        $logFile.Dispose()
    }
    Write-Host "Starting VIDAA slot $Slot in $Mode mode. Exit QEMU with Ctrl+A, then X."
    & $qemuSystem @qemuArgs
    if ($LASTEXITCODE -ne 0) { throw "QEMU exited with status $LASTEXITCODE." }
} finally {
    Remove-Item -LiteralPath $run -Recurse -Force -ErrorAction Continue
}
