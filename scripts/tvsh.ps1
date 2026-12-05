param(
    [string]$TV = "<TV_IP>",
    [int]$Port = 2327
)

# simple interactive TCP shell client for the TV root shell
try {
    $client = New-Object System.Net.Sockets.TcpClient
    $client.Connect($TV, $Port)
} catch {
    Write-Host "could not connect to ${TV}:${Port} - re-arm first on the phone with: tvarm" -ForegroundColor Red
    exit 1
}

$stream = $client.GetStream()
$writer = New-Object System.IO.StreamWriter($stream, (New-Object System.Text.UTF8Encoding($false)))
$writer.AutoFlush = $true
$buf = New-Object byte[] 4096
$line = ""

Write-Host "connected to ${TV}:${Port} - Ctrl+C to exit" -ForegroundColor Green
try {
    while ($true) {
        while ($stream.DataAvailable) {
            $n = $stream.Read($buf, 0, $buf.Length)
            if ($n -gt 0) { [Console]::Write([Text.Encoding]::UTF8.GetString($buf, 0, $n)) }
        }
        if ([Console]::KeyAvailable) {
            $k = [Console]::ReadKey($true)
            if ($k.Key -eq 'Enter') {
                [Console]::WriteLine()
                $writer.Write($line + "`n")
                $line = ""
            } elseif ($k.Key -eq 'Backspace') {
                if ($line.Length -gt 0) {
                    $line = $line.Substring(0, $line.Length - 1)
                    [Console]::Write("`b `b")
                }
            } elseif ($k.KeyChar -ne [char]0) {
                $line += $k.KeyChar
                [Console]::Write($k.KeyChar)
            }
        } else {
            Start-Sleep -Milliseconds 40
        }
    }
} finally {
    $writer.Close()
    $stream.Close()
    $client.Close()
}
