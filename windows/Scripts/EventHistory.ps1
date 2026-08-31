# Prints what MacishType's event log channel kept: notice and above, which is
# everything the sink routes to disk. No elevation needed, unlike the live tail
# in EtwTail.ps1 -- that is the whole point of the channel. `make log-history`
# runs this.
param(
    [Parameter(Mandatory = $true)]
    [string]$Channel
)

$ErrorActionPreference = "Stop"

# Mirrors the level mapping in Common\EtwLogSink.cpp, where MacishType's own
# vocabulary is translated into the five ETW severities.
$levelLetter = @{ 1 = "F"; 2 = "E"; 3 = "N"; 4 = "I"; 5 = "D" }

try {
    $records = Get-WinEvent -LogName $Channel -Oldest -ErrorAction Stop
} catch [System.Diagnostics.Eventing.Reader.EventLogNotFoundException] {
    throw "$Channel is not registered ('make dev-install' first)"
}

foreach ($record in $records) {
    # Properties re-decodes the payload on every access, so read it once. The
    # strings sit at index 1, 3 and 5; layout in Common\EtwLogSink.cpp.
    $fields = $record.Properties
    "{0:yyyy-MM-dd HH:mm:ss.fff} {1} {2}[{3}] {4} {5}" -f $record.TimeCreated,
        $levelLetter[[int]$record.Level], $fields[1].Value, $record.ProcessId,
        $fields[3].Value, $fields[5].Value
}
