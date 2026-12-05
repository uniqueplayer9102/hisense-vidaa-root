param(
    [string]$Dir = "<PROJECT_DIR>\tvdump",
    [int[]]$Ports = @(9002, 9003, 9004),
    [switch]$Gz
)
# Receiver for the TV disk dump. For each port, accept one connection and write it to a file.
New-Item -ItemType Directory -Force -Path $Dir | Out-Null
$ext = if ($Gz) { ".gz" } else { "" }
$names = @{ 9002 = "mmcblk0.img$ext"; 9003 = "mmcblk0boot0.img$ext"; 9004 = "mmcblk0boot1.img$ext" }
foreach ($p in $Ports) {
    $l = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Any, $p)
    $l.Start()
    Write-Host "listening on $p for $($names[$p])"
    $c = $l.AcceptTcpClient()
    $path = Join-Path $Dir $names[$p]
    $ns = $c.GetStream()
    $fs = [System.IO.File]::Create($path)
    $ns.CopyTo($fs)
    $fs.Close(); $ns.Close(); $c.Close(); $l.Stop()
    $size = (Get-Item $path).Length
    Write-Host "received $($names[$p]): $size bytes"
}
Write-Host "all done"
