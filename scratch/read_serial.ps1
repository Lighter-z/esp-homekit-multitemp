param(
    [string]$PortName = "COM4",
    [int]$BaudRate = 115200,
    [int]$DurationSec = 6,
    [bool]$SendReset = $false
)

[Console]::OutputEncoding = [System.Text.Encoding]::UTF8

try {
    $port = New-Object System.IO.Ports.SerialPort $PortName, $BaudRate
    $port.ReadTimeout = 1000
    $port.DtrEnable = $true
    $port.RtsEnable = $true
    $port.Open()
    Write-Host "[INFO] 成功打开 $PortName (波特率: $BaudRate)"

    if ($SendReset) {
        Write-Host "[INFO] 发送硬件复位脉冲 (DTR/RTS)..."
        $port.DtrEnable = $false
        $port.RtsEnable = $true
        Start-Sleep -Milliseconds 100
        $port.DtrEnable = $true
        $port.RtsEnable = $false
        Start-Sleep -Milliseconds 200
    }

    Write-Host "[INFO] 开始捕获串口输出 (持续 $DurationSec 秒)..."
    $start = [System.DateTime]::Now
    $buffer = ""

    while (([System.DateTime]::Now - $start).TotalSeconds -lt $DurationSec) {
        $count = $port.BytesToRead
        if ($count -gt 0) {
            $bytes = New-Object byte[] $count
            $read = $port.Read($bytes, 0, $count)
            $text = [System.Text.Encoding]::UTF8.GetString($bytes, 0, $read)
            Write-Host -NoNewline $text
            $buffer += $text
        } else {
            Start-Sleep -Milliseconds 50
        }
    }

    $port.Close()
    Write-Host ""
    Write-Host "[INFO] 串口捕获结束，共捕获 $($buffer.Length) 字符"
} catch {
    Write-Host "[ERROR] 串口操作失败: $($_.Exception.Message)"
}

