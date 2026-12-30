# Starts the game on this drive whenever the drive is plugged into this PC.
# Windows doesn't run programs from a USB drive's autorun.inf, so this adds a
# scheduled task for the current user. -Remove deletes it.
param([switch]$Remove)
$ErrorActionPreference = 'Stop'

$name = 'Rock Band 3 drive'
if ($Remove) {
    if (Get-ScheduledTask -TaskName $name -ErrorAction SilentlyContinue) {
        Unregister-ScheduledTask -TaskName $name -Confirm:$false
    }
    Write-Host 'Auto-launch is off on this PC.'
    return
}

$partition = Get-Partition -DriveLetter $PSScriptRoot.Substring(0, 1)
$volumeId = (Get-Volume -DriveLetter $partition.DriveLetter).UniqueId
$log = 'Microsoft-Windows-Partition/Diagnostic'

# Windows logs event 1006 as a disk arrives, and again with no capacity as it
# leaves. The newest one for this disk's number is the drive's own arrival.
$arrival = Get-WinEvent -FilterXPath ("*[System[EventID=1006] and EventData[" +
    "Data[@Name='DiskNumber']='$($partition.DiskNumber)' and Data[@Name='Capacity']!='0']]") `
    -LogName $log -MaxEvents 1
$data = ([xml]$arrival.ToXml()).Event.EventData.Data
$serial = ($data | Where-Object Name -eq 'SerialNumber').'#text'
if (-not $serial) { throw "Windows gives this drive no serial number to recognize it by." }

# the letter can differ each time, so the task finds the volume by its ID, which
# takes a moment to mount
$command = @"
if (Get-Process band3 -ErrorAction SilentlyContinue) { exit }
foreach (`$try in 1..20) {
    `$letter = (Get-Volume -UniqueId '$volumeId' -ErrorAction SilentlyContinue).DriveLetter
    if (`$letter) { Start-Process "`${letter}:\Game\band3.exe" -WorkingDirectory "`${letter}:\Game"; exit }
    Start-Sleep 1
}
"@
$encoded = [Convert]::ToBase64String([Text.Encoding]::Unicode.GetBytes($command))
$query = "<QueryList><Query Path='$log'><Select Path='$log'>*[System[EventID=1006] and " +
    "EventData[Data[@Name='SerialNumber']='$serial' and Data[@Name='Capacity']!='0']]" +
    '</Select></Query></QueryList>'

$trigger = Get-CimClass -Namespace Root/Microsoft/Windows/TaskScheduler MSFT_TaskEventTrigger |
    New-CimInstance -ClientOnly -Property @{ Enabled = $true; Subscription = $query }
# conhost --headless: -WindowStyle Hidden alone still flashes a window
$action = New-ScheduledTaskAction -Execute 'conhost.exe' `
    -Argument "--headless powershell.exe -NoProfile -EncodedCommand $encoded"
$settings = New-ScheduledTaskSettingsSet -AllowStartIfOnBatteries -DontStopIfGoingOnBatteries `
    -ExecutionTimeLimit ([TimeSpan]::Zero)
Register-ScheduledTask -TaskName $name -Trigger $trigger -Action $action -Settings $settings -Force |
    Out-Null
Write-Host 'Auto-launch is on. Plug this drive into this PC to start Rock Band 3.'
