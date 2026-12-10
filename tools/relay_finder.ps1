# Cari pin GPIO relay pompa: nyalakan tiap pin 4 detik, satu per satu.
# Perhatikan pompa / bunyi KLIK relay, lalu catat nomor GPIO yang tampil saat itu.
$pins = 0, 1, 2, 3, 5, 6, 7, 8, 9, 10, 20, 21   # GPIO 4 = DHT22 (dilewati firmware)
$port = New-Object System.IO.Ports.SerialPort 'COM3', 115200
$port.DtrEnable = $true
$port.RtsEnable = $true
$port.NewLine = "`n"
$port.ReadTimeout = 50
$port.Open()

function Show-Serial {
  param([int]$ms)
  $end = (Get-Date).AddMilliseconds($ms)
  while ((Get-Date) -lt $end) {
    try {
      $l = $port.ReadLine().Trim()
      if ($l.StartsWith('INFO')) { Write-Host "   $l" -ForegroundColor DarkGray }
    } catch {}
  }
}

Write-Host ''
Write-Host '=== CARI PIN RELAY POMPA ===' -ForegroundColor Cyan
Write-Host 'Lihat pompa & dengarkan bunyi KLIK relay (kotak biru).'
Write-Host 'Tiap GPIO dinyalakan 4 detik. Catat nomor GPIO saat pompa menyala / relay klik.'
Write-Host ''
Read-Host 'Tekan ENTER untuk mulai'
Show-Serial 500

foreach ($p in $pins) {
  Write-Host ''
  Write-Host ("  >>> GPIO {0} ON  <<<   (pompa menyala sekarang?)" -f $p) -ForegroundColor Yellow
  $port.WriteLine("ON $p")
  Show-Serial 4000
  $port.WriteLine("OFF $p")
  Write-Host ("      GPIO {0} OFF" -f $p) -ForegroundColor DarkGray
  Show-Serial 2000
}

$port.WriteLine('RELAY_OFF')
Show-Serial 500
$port.Close()
Write-Host ''
Write-Host 'Selesai. Isi nomor GPIO saat pompa menyala ke relayPin di firmware.' -ForegroundColor Green
