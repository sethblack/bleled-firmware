$ErrorActionPreference = 'Stop'
$watcher = New-Object 'Windows.Devices.Bluetooth.Advertisement.BluetoothLEAdvertisementWatcher,Windows.Devices.Bluetooth.Advertisement,ContentType=WindowsRuntime'
$watcher.ScanningMode = 'Active'
$source = 'CandleHubScan'
$subscription = Register-ObjectEvent -InputObject $watcher -EventName Received -SourceIdentifier $source
try {
    $watcher.Start()
    if ($watcher.Status -ne 'Started') { throw "BLE scanner state: $($watcher.Status)" }
    if ($args -contains 'check') {
        'Windows BLE scanner started.'
        return
    }
    $timer = [Diagnostics.Stopwatch]::StartNew()
    while ($timer.Elapsed.TotalSeconds -lt 9) {
        $advertisement = Wait-Event -SourceIdentifier $source -Timeout 1
        if (-not $advertisement) { continue }
        $data = $advertisement.SourceEventArgs
        Remove-Event -EventIdentifier $advertisement.EventIdentifier
        if ($data.Advertisement.LocalName -eq 'BLECandle Hub') {
            'Received a BLECandle Hub advertisement.'
            return
        }
    }
    throw 'No BLECandle Hub advertisement received within 9 seconds.'
}
finally {
    $watcher.Stop()
    Unregister-Event -SourceIdentifier $source
    Remove-Event -SourceIdentifier $source -ErrorAction SilentlyContinue
}
