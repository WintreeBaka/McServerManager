<#
    Smoke test for the McServerManager backend (mcsm-cli).

    It exercises every code path that does not need a running Docker daemon:
    environment probing, schema/version metadata, manual install, config read /
    apply / expert / backup / rollback, world archiving, plugin listing and the
    start-failure diagnostics. Everything happens inside -DataRoot.

    Usage:
        .\tools\smoke-test.ps1
        .\tools\smoke-test.ps1 -DataRoot D:\tmp\mcsm-smoke -KeepData
#>
param(
    [string]$Exe = ".\build\bin\mcsm-cli.exe",
    [string]$DataRoot = ".\smoke-data",
    [string]$QtBin = "",
    [string]$MinGwBin = "",
    [switch]$KeepData
)

$ErrorActionPreference = "Stop"
# This suite builds quoted native argument strings that work with Windows
# PowerShell 5.1. PowerShell 7.3+ re-quotes native arguments by default, which
# changes the JSON passed through --params, so keep the legacy behavior here.
if (Get-Variable PSNativeCommandArgumentPassing -ErrorAction SilentlyContinue) {
    $PSNativeCommandArgumentPassing = "Legacy"
}
$projectRoot = Split-Path -Parent $PSScriptRoot
. (Join-Path $PSScriptRoot "script-common.ps1")
$projectVersion = Get-ProjectVersion -ProjectRoot $projectRoot
# mcsm-cli prints UTF-8 JSON. Without this, PowerShell decodes native output with
# the console code page (GBK) and every Chinese message turns into mojibake.
$utf8 = New-Object System.Text.UTF8Encoding($false)
[Console]::OutputEncoding = $utf8
$OutputEncoding = $utf8
$script:passed = 0
$script:failed = 0
$script:notes = @()

function Write-Result {
    param([string]$Name, [bool]$Ok, [string]$Detail = "")
    if ($Ok) {
        $script:passed++
        Write-Host ("  [PASS] " + $Name) -ForegroundColor Green
    } else {
        $script:failed++
        Write-Host ("  [FAIL] " + $Name + " -> " + $Detail) -ForegroundColor Red
    }
    if ($Detail -and $Ok) { Write-Verbose "    $Detail" }
}

# Runs the CLI and returns the parsed JSON envelope (never throws).
function Invoke-Cli {
    param([string[]]$Arguments, [switch]$AllowFailure, [string]$HomeDir = "")
    # the CLI mirrors warnings to stderr; with ErrorActionPreference=Stop that
    # native stderr output would abort the whole script, so relax it here
    $previous = $ErrorActionPreference
    $ErrorActionPreference = 'Continue'
    $targetHome = if ($HomeDir) { $HomeDir } else { $DataRoot }
    try {
        $raw = & $Exe --home $targetHome @Arguments 2>&1
    } finally {
        $ErrorActionPreference = $previous
    }
    $code = $LASTEXITCODE
    $text = ($raw | Out-String).Trim()
    $json = $null
    foreach ($line in ($text -split "`r?`n")) {
        $trimmed = $line.Trim()
        if ($trimmed.StartsWith("{")) {
            try { $json = $trimmed | ConvertFrom-Json } catch { }
        }
    }
    if (-not $json) {
        if (-not $AllowFailure) { throw "no JSON envelope from: mcsm-cli $($Arguments -join ' ')`n$text" }
        return [pscustomobject]@{ ok = $false; exitCode = $code; data = $null; error = @{ message = $text } }
    }
    $json | Add-Member -NotePropertyName exitCode -NotePropertyValue $code -Force
    return $json
}

function New-ConfirmChallenge {
    param([string]$Action, [string]$Target)
    $reply = Invoke-Cli @("confirm", "issue", "--action", $Action, "--target", $Target)
    if (-not $reply.ok -or $reply.data.token.Length -ne 32 -or $reply.data.code -notmatch '^\d{8}$') {
        throw "failed to issue deletion challenge for $Action / $Target"
    }
    return $reply.data
}

if (-not (Test-Path $Exe)) { throw "backend not found: $Exe (build first)" }
$Exe = (Resolve-Path $Exe).Path

if (Test-Path $DataRoot) {
    if ($KeepData) {
        Write-Host "reusing data root $DataRoot"
    } else {
        Write-Host "cleaning previous data root $DataRoot"
        Remove-ManagedDirectory -Path $DataRoot
    }
}
New-Item -ItemType Directory -Path $DataRoot -Force | Out-Null
Set-ManagedMarker -Path $DataRoot
$DataRoot = (Resolve-Path $DataRoot).Path

if (-not $QtBin -or -not $MinGwBin) {
    $qtKit = if ($QtBin) { Split-Path -Parent $QtBin } else { Find-QtKit -ProjectRoot $projectRoot }
    $runtime = Resolve-QtRuntime -QtKit $qtKit
    if (-not $QtBin) { $QtBin = $runtime.Bin }
    if (-not $MinGwBin) { $MinGwBin = $runtime.MinGwBin }
}
Add-RuntimePath @($QtBin, $MinGwBin)
$nodeAvailable = [bool](Get-Command node -ErrorAction SilentlyContinue)

Write-Host ""
Write-Host "McServerManager backend smoke test" -ForegroundColor Cyan
Write-Host "  backend : $Exe"
Write-Host "  data    : $DataRoot"
Write-Host ""

# ---------------------------------------------------------------- metadata ---
Write-Host "metadata" -ForegroundColor Cyan
$version = Invoke-Cli @("version")
Write-Result "version" ($version.ok -and $version.data.name -eq "mcsm-cli") $version.data.home
Write-Result "version matches CMakeLists" ($version.ok -and $version.data.version -eq $projectVersion) `
    ("expected " + $projectVersion + ", got " + $version.data.version)

$types = Invoke-Cli @("types")
Write-Result "types" ($types.ok -and $types.data.types.Count -ge 4) ("types=" + $types.data.types.Count)

$javaReleases = Invoke-Cli @("java", "--action", "releases") -AllowFailure
if ($javaReleases.ok) {
    $javaList = @($javaReleases.data.releases)
    Write-Result "official JDK release list" `
        ($javaList.Count -gt 0 -and $javaReleases.data.source -eq "Adoptium API" -and
            $javaList[0].image -match '^eclipse-temurin:[0-9]+-jre$') `
        ("count=" + $javaList.Count)
} else {
    Write-Host "  [SKIP] official JDK release list (network unavailable)" -ForegroundColor Yellow
    $script:notes += "JDK release list check skipped: $($javaReleases.error.message)"
}

$schema = Invoke-Cli @("config", "schema")
$fieldCount = $schema.data.fields.Count
Write-Result "config schema" ($schema.ok -and $fieldCount -ge 30) ("fields=" + $fieldCount)

$doctor = Invoke-Cli @("doctor")
$dockerRunning = [bool]$doctor.data.docker.daemonRunning
Write-Result "doctor" ($doctor.ok -and $null -ne $doctor.data.host) `
    ("docker=" + $(if ($dockerRunning) { "running" } else { "not running (ok for smoke test)" }))
$script:notes += "Docker daemon running: $dockerRunning"

$listEmpty = Invoke-Cli @("server", "list")
Write-Result "server list (empty)" ($listEmpty.ok -and $listEmpty.data.count -eq 0) `
    ("count=" + $listEmpty.data.count)

# ------------------------------------------------------------ manual setup ---
Write-Host ""
Write-Host "manual install (no docker)" -ForegroundColor Cyan
$assets = Join-Path $DataRoot "assets"
New-Item -ItemType Directory -Path $assets -Force | Out-Null
$fakeJar = Join-Path $assets "fake-server.jar"
[System.IO.File]::WriteAllBytes($fakeJar, (New-Object byte[] 8192))

$badLevel = Invoke-Cli @(
    "install", "--name", "bad level", "--type", "paper", "--manual", "true",
    "--jar", $fakeJar, "--image", "eclipse-temurin:17-jre", "--port", "25597",
    "--level-name", "../escape", "--skip-docker"
) -AllowFailure
Write-Result "levelName traversal rejected" `
    ((-not $badLevel.ok) -and $badLevel.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badLevel.error.code)

$newlineMotd = "safe`nunsafe"
$badMotd = Invoke-Cli @(
    "install", "--name", "bad motd", "--type", "paper", "--manual", "true",
    "--jar", $fakeJar, "--image", "eclipse-temurin:17-jre", "--port", "25597",
    "--motd", $newlineMotd, "--skip-docker"
) -AllowFailure
Write-Result "motd newline rejected" `
    ((-not $badMotd.ok) -and $badMotd.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badMotd.error.code)

$defaultEula = Invoke-Cli @(
    "install", "--name", "smoke eula default", "--id", "smoke-eula-default",
    "--type", "paper", "--manual", "true", "--jar", $fakeJar,
    "--image", "eclipse-temurin:17-jre", "--port", "25598",
    "--level-name", "world", "--skip-docker"
)
$defaultEulaDir = Join-Path $DataRoot "servers\smoke-eula-default"
$defaultEulaText = if (Test-Path (Join-Path $defaultEulaDir "eula.txt")) {
    Get-Content (Join-Path $defaultEulaDir "eula.txt") -Raw
} else {
    ""
}
Write-Result "EULA defaults to false" ($defaultEula.ok -and $defaultEulaText -match '(?m)^eula=false$') `
    ("eula.txt=" + $defaultEulaText.Trim())
if ($defaultEula.ok) {
    $confirm = New-ConfirmChallenge "server.delete" "smoke-eula-default"
    Invoke-Cli @("server", "delete", "--id", "smoke-eula-default",
                 "--confirm-token", $confirm.token, "--confirm-code", $confirm.code) | Out-Null
}

$install = Invoke-Cli @(
    "install",
    "--name", "smoke server",
    "--type", "paper",
    "--manual", "true",
    "--jar", $fakeJar,
    "--image", "eclipse-temurin:17-jre",
    "--port", "25599",
    "--memory", "2G",
    "--level-name", "world",
    "--eula", "true",
    "--skip-docker"
)
Write-Result "install (manual, skip-docker)" $install.ok $install.error.message
$serverId = $install.data.id
if (-not $serverId) { throw "install did not return an id" }
$serverDir = Join-Path $DataRoot ("servers\" + $serverId)

$serverJson = Join-Path $serverDir "server.json"
$jarName = $install.data.jarName
$requiredFiles = @($jarName, "server.properties", "eula.txt", "start.sh", "docker-compose.yml",
                   "README-MCSM.txt")
$missingFiles = $requiredFiles | Where-Object { -not (Test-Path (Join-Path $serverDir $_)) }
Write-Result "generated files" ($missingFiles.Count -eq 0) ("missing=" + ($missingFiles -join ","))

$startScript = Get-Content (Join-Path $serverDir "start.sh") -Raw
$hasCrLf = $startScript.Contains("`r`n")
Write-Result "start.sh uses LF endings" (-not $hasCrLf) "CRLF found"

$detail = Invoke-Cli @("server", "get", "--id", $serverId)
# With the Docker daemon stopped the container state cannot be queried, so the
# honest answer is "unknown" (never "stopped" - see audit M5).
Write-Result "server get" `
    ($detail.ok -and ($detail.data.status -in @("stopped", "unknown"))) $detail.error.message
Write-Result "server get redacts RCON password" `
    (-not ($detail.data.PSObject.Properties.Name -contains "rconPassword")) `
    "rconPassword was returned"

$badUpdateLevel = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--level-name", "../escape"
) -AllowFailure
Write-Result "server update levelName traversal rejected" `
    ((-not $badUpdateLevel.ok) -and $badUpdateLevel.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badUpdateLevel.error.code)

$badUpdateMotd = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--motd", $newlineMotd
) -AllowFailure
Write-Result "server update motd newline rejected" `
    ((-not $badUpdateMotd.ok) -and $badUpdateMotd.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badUpdateMotd.error.code)

$badUpdateMemory = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--memory", "2GB"
) -AllowFailure
Write-Result "server update memory format rejected" `
    ((-not $badUpdateMemory.ok) -and $badUpdateMemory.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badUpdateMemory.error.code)

$sourceWithoutRecreate = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--type", "paper", "--mc-version", "1.20.4"
) -AllowFailure
Write-Result "server source change requires recreate" `
    ((-not $sourceWithoutRecreate.ok) -and
        $sourceWithoutRecreate.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $sourceWithoutRecreate.error.code)

$unsupportedSource = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--type", "not-a-server",
    "--mc-version", "1.20.4", "--recreate", "true"
) -AllowFailure
Write-Result "server update unsupported type rejected" `
    ((-not $unsupportedSource.ok) -and $unsupportedSource.error.code -eq "UNSUPPORTED_TYPE") `
    ("code=" + $unsupportedSource.error.code)

$sourceNoConfirm = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--type", "paper",
    "--mc-version", "1.20.4", "--recreate", "true"
) -AllowFailure
Write-Result "server source change requires confirmation" `
    ((-not $sourceNoConfirm.ok) -and $sourceNoConfirm.error.code -eq "CONFIRMATION_REQUIRED") `
    ("code=" + $sourceNoConfirm.error.code)

$badUpdateImage = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--image", "bad image;rm -rf /"
) -AllowFailure
Write-Result "server update image injection rejected" `
    ((-not $badUpdateImage.ok) -and $badUpdateImage.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badUpdateImage.error.code)

$customStartup = "echo smoke-custom-startup"
$updateStartup = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--start-script", $customStartup
)
$scriptWithCustomStartup = Get-Content (Join-Path $serverDir "start.sh") -Raw
Write-Result "server update writes custom startup commands" `
    ($updateStartup.ok -and $scriptWithCustomStartup.Contains($customStartup) -and
        $scriptWithCustomStartup.IndexOf($customStartup) -lt $scriptWithCustomStartup.IndexOf("exec java ")) `
    $updateStartup.error.message
Invoke-Cli @("server", "update", "--id", $serverId, "--start-script", "") | Out-Null

$recreateNoConfirm = Invoke-Cli @(
    "server", "update", "--id", $serverId, "--memory", "3G",
    "--image", "eclipse-temurin:21-jre", "--recreate", "true"
) -AllowFailure
Write-Result "container recreate requires backend confirmation" `
    ((-not $recreateNoConfirm.ok) -and $recreateNoConfirm.error.code -eq "CONFIRMATION_REQUIRED") `
    ("code=" + $recreateNoConfirm.error.code)

$afterRejectedRecreate = Invoke-Cli @("server", "get", "--id", $serverId)
Write-Result "rejected recreate leaves container settings unchanged" `
    ($afterRejectedRecreate.ok -and $afterRejectedRecreate.data.memory -eq "2G" -and
        $afterRejectedRecreate.data.image -eq "eclipse-temurin:17-jre") `
    ("memory=" + $afterRejectedRecreate.data.memory + " image=" + $afterRejectedRecreate.data.image)

# ----------------------------------------------------------------- config ----
Write-Host ""
Write-Host "configuration" -ForegroundColor Cyan
$read = Invoke-Cli @("config", "read", "--id", $serverId)
Write-Result "config read" ($read.ok -and $read.data.values.motd) $read.error.message
Write-Result "config managed rcon" ($read.data.values.'enable-rcon' -eq "true") `
    ("enable-rcon=" + $read.data.values.'enable-rcon')

$valuesFile = Join-Path $assets "values.json"
[System.IO.File]::WriteAllText($valuesFile,
    '{"motd":"smoke test","max-players":"42","view-distance":"8"}',
    (New-Object System.Text.UTF8Encoding($false)))
$apply = Invoke-Cli @(
    "config", "apply", "--id", $serverId,
    "--values-file", $valuesFile,
    "--note", "smoke apply"
)
Write-Result "config apply reports only real changes" ($apply.ok -and $apply.data.count -eq 3) `
    ("count=" + $apply.data.count + " " + $apply.error.message)

$rawAfterApply = Invoke-Cli @("config", "read", "--id", $serverId)
Write-Result "values persisted" ($rawAfterApply.data.values.motd -eq "smoke test" `
        -and $rawAfterApply.data.values.'max-players' -eq "42") `
    ("motd=" + $rawAfterApply.data.values.motd)

$properties = Get-Content (Join-Path $serverDir "server.properties") -Raw
Write-Result "comments preserved" ($properties -match "#") "no comment line survived"

$expertText = @"
# expert mode edit
motd=expert mode
max-players=30
view-distance=6
"@
$expertFile = Join-Path $assets "server.properties.expert"
[System.IO.File]::WriteAllText($expertFile, $expertText, (New-Object System.Text.UTF8Encoding($false)))
$expert = Invoke-Cli @("config", "raw", "--id", $serverId, "--file", $expertFile, "--note", "smoke expert")
Write-Result "config raw (expert)" $expert.ok $expert.error.message

$validate = Invoke-Cli @("config", "validate", "--id", $serverId)
Write-Result "config validate" ($validate.ok) $validate.error.message

$backups = Invoke-Cli @("config", "backups", "--id", $serverId)
Write-Result "config backups recorded" ($backups.ok -and $backups.data.count -ge 2) `
    ("count=" + $backups.data.count)

$rollbackId = $backups.data.backups[0].id
$rollback = Invoke-Cli @("config", "rollback", "--id", $serverId, "--backup", $rollbackId)
Write-Result "config rollback" ($rollback.ok) $rollback.error.message
$afterRollback = Invoke-Cli @("config", "read", "--id", $serverId)
Write-Result "rollback restored previous value" ($afterRollback.data.values.'max-players' -eq "20") `
    ("max-players=" + $afterRollback.data.values.'max-players')

$backupsAfterRollback = Invoke-Cli @("config", "backups", "--id", $serverId)
$configCountBeforeDelete = $backupsAfterRollback.data.count
$configTarget = $serverId + "/" + $rollbackId
$configNoConfirm = Invoke-Cli @(
    "config", "remove", "--id", $serverId, "--backup", $rollbackId
) -AllowFailure
Write-Result "config backup delete requires confirmation" `
    ((-not $configNoConfirm.ok) -and $configNoConfirm.error.code -eq "CONFIRMATION_REQUIRED") `
    ("code=" + $configNoConfirm.error.code)
$configConfirm = New-ConfirmChallenge "config.backup.delete" $configTarget
$configDelete = Invoke-Cli @(
    "config", "remove", "--id", $serverId, "--backup", $rollbackId,
    "--confirm-token", $configConfirm.token, "--confirm-code", $configConfirm.code
)
$configAfterDelete = Invoke-Cli @("config", "backups", "--id", $serverId)
Write-Result "config backup delete" `
    ($configDelete.ok -and $configAfterDelete.data.count -eq ($configCountBeforeDelete - 1)) `
    ("before=" + $configCountBeforeDelete + " after=" + $configAfterDelete.data.count)
$configReplay = Invoke-Cli @(
    "config", "remove", "--id", $serverId, "--backup", $rollbackId,
    "--confirm-token", $configConfirm.token, "--confirm-code", $configConfirm.code
) -AllowFailure
Write-Result "deletion confirmation is single-use" `
    ((-not $configReplay.ok) -and $configReplay.error.code -eq "CONFIRMATION_INVALID") `
    ("code=" + $configReplay.error.code)

# ----------------------------------------------------------------- backup ----
Write-Host ""
Write-Host "world backup" -ForegroundColor Cyan
$worldDir = Join-Path $serverDir "world"
New-Item -ItemType Directory -Path $worldDir -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $worldDir "level.dat"), "smoke level data")
New-Item -ItemType Directory -Path (Join-Path $serverDir "plugins") -Force | Out-Null
[System.IO.File]::WriteAllText((Join-Path $serverDir "plugins\FakePlugin.jar"), "fake plugin")

$backupCreate = Invoke-Cli @("backup", "create", "--id", $serverId, "--note", "smoke backup")
Write-Result "backup create" $backupCreate.ok ($backupCreate.error.message + " " + $backupCreate.error.detail)
$backupName = $backupCreate.data.name

if ($backupName) {
    $archivePath = Join-Path $serverDir ("backups\" + $backupName)
    $archiveOk = (Test-Path $archivePath) -and ((Get-Item $archivePath).Length -gt 100)
    Write-Result "archive exists" $archiveOk ("size=" + (Get-Item $archivePath).Length)

    # An archive created by the manager itself must pass the same path audit
    # used during restore. Command output is newline terminated, and treating
    # that final empty line as an archive member used to reject every tar.
    [System.IO.File]::WriteAllText((Join-Path $worldDir "level.dat"), "changed after backup")
    $ownRestore = Invoke-Cli @(
        "backup", "restore", "--id", $serverId, "--backup", $backupName,
        "--restart", "false"
    ) -AllowFailure
    $restoredLevel = Get-Content (Join-Path $worldDir "level.dat") -Raw
    Write-Result "backup created by manager can be restored" `
        ($ownRestore.ok -and $restoredLevel.Trim() -eq "smoke level data") `
        ($ownRestore.error.message + " " + $ownRestore.error.detail)
}

$backupList = Invoke-Cli @("backup", "list", "--id", $serverId)
Write-Result "backup list" ($backupList.ok -and $backupList.data.count -ge 1) `
    ("count=" + $backupList.data.count)

$badRemove = Invoke-Cli @(
    "backup", "remove", "--id", $serverId, "--backup", "../../outside.tar.gz"
) -AllowFailure
Write-Result "backup remove requires confirmation" `
    ((-not $badRemove.ok) -and $badRemove.error.code -eq "CONFIRMATION_REQUIRED") `
    ("code=" + $badRemove.error.code)
$badBackupTarget = $serverId + "/../../outside.tar.gz"
$badConfirm = New-ConfirmChallenge "backup.delete" $badBackupTarget
$badConfirmedRemove = Invoke-Cli @(
    "backup", "remove", "--id", $serverId, "--backup", "../../outside.tar.gz",
    "--confirm-token", $badConfirm.token, "--confirm-code", $badConfirm.code
) -AllowFailure
Write-Result "confirmed backup remove still rejects traversal" `
    ((-not $badConfirmedRemove.ok) -and $badConfirmedRemove.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badConfirmedRemove.error.code)

$badRestorePath = Join-Path $assets "outside.tar.gz"
$badRestore = Invoke-Cli @(
    "backup", "restore", "--id", $serverId, "--backup", $badRestorePath
) -AllowFailure
Write-Result "backup restore rejects absolute path" `
    ((-not $badRestore.ok) -and $badRestore.error.code -eq "INVALID_ARGUMENT") `
    ("code=" + $badRestore.error.code)

Add-Type -AssemblyName System.IO.Compression | Out-Null
Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null
$evilZipName = "evil-backup.zip"
$evilZip = Join-Path (Join-Path $serverDir "backups") $evilZipName
$evilArchive = [System.IO.Compression.ZipFile]::Open($evilZip, 'Create')
try {
    $entry = $evilArchive.CreateEntry("../backup-escape.txt")
    $writer = New-Object System.IO.StreamWriter($entry.Open())
    $writer.Write("escaped")
    $writer.Dispose()
} finally {
    $evilArchive.Dispose()
}
$evilRestore = Invoke-Cli @(
    "backup", "restore", "--id", $serverId, "--backup", $evilZipName
) -AllowFailure
Write-Result "backup restore rejects zip-slip" (-not $evilRestore.ok) ("code=" + $evilRestore.error.code)
Write-Result "zip-slip restore leaves no escaped file" `
    (-not (Test-Path (Join-Path $serverDir "backup-escape.txt"))) "escaped file was written"
Write-Result "zip-slip failure rolls world back" `
    (Test-Path (Join-Path $worldDir "level.dat")) "world data was not restored"

if ($backupName) {
    $backupConfirm = New-ConfirmChallenge "backup.delete" ($serverId + "/" + $backupName)
    $backupDelete = Invoke-Cli @(
        "backup", "remove", "--id", $serverId, "--backup", $backupName,
        "--confirm-token", $backupConfirm.token, "--confirm-code", $backupConfirm.code
    )
    Write-Result "world backup delete with backend confirmation" `
        ($backupDelete.ok -and -not (Test-Path $archivePath)) $backupDelete.error.message
}

$schedule = Invoke-Cli @("backup", "schedule", "--id", $serverId, "--enabled", "true",
                        "--interval", "10", "--keep", "3")
Write-Result "backup schedule" ($schedule.ok -and $schedule.data.schedule.enabled) $schedule.error.message

$tick = Invoke-Cli @("schedule", "tick")
Write-Result "scheduler tick" ($tick.ok) $tick.error.message

$scheduleStatus = Invoke-Cli @("schedule", "status")
Write-Result "schedule status" ($scheduleStatus.ok -and $scheduleStatus.data.servers.Count -eq 1) `
    $scheduleStatus.error.message

# ----------------------------------------------------------------- plugins ---
Write-Host ""
Write-Host "plugins" -ForegroundColor Cyan
$pluginSources = Invoke-Cli @("plugin", "sources")
Write-Result "plugin sources" ($pluginSources.ok -and $pluginSources.data.sources.Count -eq 3) `
    $pluginSources.error.message

$pluginList = Invoke-Cli @("plugin", "list", "--id", $serverId)
Write-Result "plugin list (local scan)" ($pluginList.ok -and $pluginList.data.count -eq 1) `
    ("count=" + $pluginList.data.count)

$toggle = Invoke-Cli @("plugin", "toggle", "--id", $serverId, "--file", "FakePlugin.jar",
                       "--enabled", "false")
Write-Result "plugin disable" ($toggle.ok) $toggle.error.message
$disabledOk = Test-Path (Join-Path $serverDir "plugins\FakePlugin.jar.disabled")
Write-Result "plugin renamed to .disabled" $disabledOk "file not renamed"

$httpInstall = Invoke-Cli @(
    "plugin", "install", "--id", $serverId, "--url", "http://example.com/plugin.jar",
    "--file", "remote.jar"
) -AllowFailure
Write-Result "plugin URL install requires HTTPS" `
    ((-not $httpInstall.ok) -and $httpInstall.error.code -eq "INSECURE_URL") `
    ("code=" + $httpInstall.error.code)

# ------------------------------------------------------- start diagnostics ---
Write-Host ""
Write-Host "start failure diagnostics" -ForegroundColor Cyan
$logs = Invoke-Cli @("server", "logs", "--id", $serverId, "--tail", "50")
Write-Result "server logs (no container yet)" ($logs.ok) $logs.error.message

$start = Invoke-Cli @("server", "start", "--id", $serverId, "--wait", "5") -AllowFailure
if ($dockerRunning) {
    Write-Result "start with fake jar reports an error" (-not $start.ok) "unexpectedly succeeded"
} else {
    $code = $start.error.code
    Write-Result "start without docker fails clearly" `
        ((-not $start.ok) -and ($code -eq "DOCKER_UNAVAILABLE" -or $code -eq "SERVER_START_FAILED")) `
        ("code=" + $code + " message=" + $start.error.message)
    Write-Result "failure carries a hint" ([bool]$start.data.hint -or [bool]$start.data.dockerUnavailable) `
        "no hint/dockerUnavailable in payload"
}

$missing = Invoke-Cli @("server", "get", "--id", "does-not-exist") -AllowFailure
Write-Result "unknown server returns NOT_FOUND" ((-not $missing.ok) -and $missing.error.code -eq "NOT_FOUND") `
    ("code=" + $missing.error.code)

$badAction = Invoke-Cli @("server", "explode", "--id", $serverId) -AllowFailure
Write-Result "unknown action rejected" ((-not $badAction.ok) -and $badAction.error.code -eq "UNKNOWN_ACTION") `
    ("code=" + $badAction.error.code)

# ------------------------------------------------------- plugin packages ----
# Extension packages: zip import, automatic scope detection, the JSON-line
# backend protocol, enable/disable and uninstall. No Docker and no Node/Python
# required - the probe backend is a .cmd script.
Write-Host ""
Write-Host "plugin packages" -ForegroundColor Cyan

$zipTool = "third_party\7zip\7za.exe"
if (Test-Path $zipTool) {
    # absolute path: a bare "third_party\..." is treated as a module name by PowerShell
    $zipTool = (Resolve-Path $zipTool).Path
} else {
    $systemZip = "C:\Program Files\7-Zip\7z.exe"
    if (Test-Path $systemZip) { $zipTool = $systemZip } else { $zipTool = $null }
}

function New-PluginZip {
    param(
        [string]$Id,
        [string]$Scope,
        [hashtable]$Extra,
        [string]$ZipPath,
        [string[]]$Permissions = @()
    )
    if (-not $zipTool) { return $false }
    $stage = Join-Path $Assets "plugin-$Id"
    if (Test-Path $stage) { Remove-ManagedDirectory -Path $stage }
    Set-ManagedMarker -Path $stage

    $manifest = [ordered]@{
        id          = $Id
        name        = "Smoke $Id"
        version     = "1.0.0"
        apiVersion  = 2
        permissions = $Permissions
        scope       = $Scope
        description = "smoke test plugin"
        author      = "smoke"
        license     = "MIT"
    }
    foreach ($key in $Extra.Keys) { $manifest[$key] = $Extra[$key] }
    $manifest | ConvertTo-Json -Depth 6 |
        Set-Content -Path (Join-Path $stage "plugin.json") -Encoding UTF8

    if ($Extra.Contains("frontend")) {
        New-Item -ItemType Directory -Path (Join-Path $stage "frontend") -Force | Out-Null
        Set-Content -Path (Join-Path $stage "frontend\index.js") `
            -Value 'mcsm.ui.registerPage({ id: "smoke", title: "Smoke" });' -Encoding UTF8
    }
    if ($Extra.Contains("backend")) {
        New-Item -ItemType Directory -Path (Join-Path $stage "backend") -Force | Out-Null
        @(
            'const readline = require("readline");',
            'readline.createInterface({ input: process.stdin }).on("line", (line) => {',
            '  const request = JSON.parse(line);',
            '  const patch = request.method === "server.beforeStart" ? { jvmArgs: ["-XX:+UseG1GC"], note: "smoke" } : undefined;',
            '  process.stdout.write(JSON.stringify({ ok: true, data: { probe: true }, patch }) + "\n");',
            '});'
        ) | Set-Content -Path (Join-Path $stage "backend\index.js") -Encoding UTF8
    }

    if (Test-Path $ZipPath) { Remove-Item -LiteralPath $ZipPath -Force }
    Push-Location $stage
    try { & $zipTool a -tzip $ZipPath "." -y -bso0 -bsp0 | Out-Null } finally { Pop-Location }
    return $true
}

if (-not $zipTool) {
    Write-Result "plugin zip tool available" $false "neither bundled 7za.exe nor 7-Zip found"
} else {
    $frontZip = Join-Path $Assets "smoke-frontend.zip"
    $backZip = Join-Path $Assets "smoke-backend.zip"
    $globalZip = Join-Path $Assets "smoke-global.zip"
    New-PluginZip -Id "smoke.ui" -Scope "auto" `
        -Extra @{ frontend = @{ entry = "frontend/index.js" } } -ZipPath $frontZip `
        -Permissions @("ui.pages", "servers.read") | Out-Null
    New-PluginZip -Id "smoke.backend" -Scope "auto" `
        -Extra @{ backend = @{ entry = "backend/index.js"; runtime = "node" };
                  hooks = @("server.beforeStart") } -ZipPath $backZip `
        -Permissions @("servers.read", "server.start.patch") | Out-Null
    New-PluginZip -Id "smoke.global" -Scope "auto" `
        -Extra @{ frontend = @{ entry = "frontend/index.js" };
                  backend = @{ entry = "backend/index.js"; runtime = "node" } } -ZipPath $globalZip | Out-Null

    $inspectFront = Invoke-Cli @("plugin", "package", "inspect", "--zip", $frontZip)
    Write-Result "plugin package inspect (frontend)" ($inspectFront.ok -and $inspectFront.data.scope -eq "frontend") `
        ("scope=" + $inspectFront.data.scope)

    $inspectBack = Invoke-Cli @("plugin", "package", "inspect", "--zip", $backZip)
    Write-Result "plugin package inspect (backend)" ($inspectBack.ok -and $inspectBack.data.scope -eq "backend") `
        ("scope=" + $inspectBack.data.scope)

    $inspectGlobal = Invoke-Cli @("plugin", "package", "inspect", "--zip", $globalZip)
    Write-Result "plugin package inspect auto detects global" `
        ($inspectGlobal.ok -and $inspectGlobal.data.scope -eq "global" -and $inspectGlobal.data.hasWeb -eq $false) `
        ("scope=" + $inspectGlobal.data.scope)

    $api = Invoke-Cli @("plugin", "api")
    Write-Result "plugin api manifest" `
        ($api.ok -and $api.data.apiVersion -eq 2 -and $api.data.apiRevision -eq "2.1" -and
            $api.data.scopes.global) `
        $api.error.message

    $installFront = Invoke-Cli @("plugin", "package", "install", "--zip", $frontZip,
                                 "--grant", "ui.pages,servers.read")
    Write-Result "plugin package install (frontend)" `
        ($installFront.ok -and $installFront.data.id -eq "smoke.ui" -and $installFront.data.scope -eq "frontend") `
        $installFront.error.message
    Write-Result "plugin files copied" `
        (Test-Path (Join-Path $DataRoot "plugins\smoke.ui\plugin.json")) `
        "plugin.json missing in the install directory"

    $reinstall = Invoke-Cli @("plugin", "package", "install", "--zip", $frontZip) -AllowFailure
    Write-Result "installing twice is refused" `
        ((-not $reinstall.ok) -and $reinstall.error.code -eq "PLUGIN_EXISTS") ("code=" + $reinstall.error.code)

    $forceInstall = Invoke-Cli @("plugin", "package", "install", "--zip", $frontZip, "--force",
                                 "--grant", "ui.pages,servers.read")
    Write-Result "--force replaces the plugin" ($forceInstall.ok -and $forceInstall.data.replaced -eq $true) `
        $forceInstall.error.message

    $installBack = Invoke-Cli @("plugin", "package", "install", "--zip", $backZip, "--disabled",
                                "--grant", "servers.read,server.start.patch")
    Write-Result "install --disabled keeps it off" ($installBack.ok -and $installBack.data.enabled -eq $false) `
        $installBack.error.message

    $packages = Invoke-Cli @("plugin", "packages")
    Write-Result "plugin packages list" ($packages.ok -and $packages.data.count -eq 2) `
        ("count=" + $packages.data.count)
    Write-Result "registry reports scopes" `
        (($packages.data.plugins | Where-Object { $_.id -eq "smoke.backend" }).scopeLabel.Length -gt 0) `
        "scopeLabel missing"

    $enable = Invoke-Cli @("plugin", "package", "enable", "--name", "smoke.backend")
    Write-Result "plugin package enable" ($enable.ok -and $enable.data.enabled -eq $true) $enable.error.message

    $call = Invoke-Cli @("plugin", "call", "--name", "smoke.backend", "--method", "server.beforeStart") -AllowFailure
    Write-Result "backend plugin JSON-line call" `
        ($call.ok -and $call.data.data.probe -eq $true -and $call.data.patch.jvmArgs[0] -eq "-XX:+UseG1GC") `
        ($call.error.message + " " + $call.error.detail)

    $info = Invoke-Cli @("plugin", "package", "info", "--name", "smoke.backend")
    Write-Result "plugin package info" ($info.ok -and $info.data.launchCommand) $info.error.message

    $disable = Invoke-Cli @("plugin", "package", "disable", "--name", "smoke.backend")
    Write-Result "plugin package disable" ($disable.ok -and $disable.data.enabled -eq $false) $disable.error.message

    $enabledOnly = Invoke-Cli @("plugin", "packages", "--enabled")
    Write-Result "--enabled filters disabled plugins" `
        ($enabledOnly.data.count -eq 1 -and $enabledOnly.data.enabledCount -eq 1) `
        ("count=" + $enabledOnly.data.count)

    $remove = Invoke-Cli @("plugin", "package", "remove", "--name", "smoke.ui")
    Write-Result "plugin package remove" ($remove.ok -and $remove.data.removed -eq "smoke.ui") $remove.error.message
    Write-Result "removed plugin directory is gone" `
        (-not (Test-Path (Join-Path $DataRoot "plugins\smoke.ui"))) "directory still exists"

    $missingPlugin = Invoke-Cli @("plugin", "package", "info", "--name", "smoke.none") -AllowFailure
    Write-Result "unknown plugin returns NOT_FOUND" `
        ((-not $missingPlugin.ok) -and $missingPlugin.error.code -eq "NOT_FOUND") `
        ("code=" + $missingPlugin.error.code)

    $badPackage = Invoke-Cli @("plugin", "package", "install", "--zip", $fakeJar) -AllowFailure
    Write-Result "non zip package rejected" `
        ((-not $badPackage.ok) -and $badPackage.error.code -eq "INVALID_PLUGIN_PACKAGE") `
        ("code=" + $badPackage.error.code)

    # ---------------------------------------------------- apiVersion 区间 -----
    Write-Host ""
    Write-Host "plugin api version + security" -ForegroundColor Cyan

    Add-Type -AssemblyName System.IO.Compression | Out-Null
    Add-Type -AssemblyName System.IO.Compression.FileSystem | Out-Null

    # 用 .NET 直接写 entry 名，才能造出 zip-slip / 绝对路径这种恶意包
    function New-RawZip {
        param([string]$Path, [hashtable]$Entries)
        if (Test-Path $Path) { Remove-Item -LiteralPath $Path -Force }
        $archive = [System.IO.Compression.ZipFile]::Open($Path, 'Create')
        try {
            foreach ($name in $Entries.Keys) {
                $entry = $archive.CreateEntry($name)
                $writer = New-Object System.IO.StreamWriter($entry.Open())
                $writer.Write($Entries[$name])
                $writer.Dispose()
            }
        } finally { $archive.Dispose() }
    }

    $manifestJson = '{"id":"smoke.raw","name":"raw","version":"1.0.0","apiVersion":2,"permissions":["ui.pages"]}'

    # apiVersion 越界 -> 拒绝
    $futureZip = Join-Path $Assets "smoke-future.zip"
    New-RawZip -Path $futureZip -Entries @{
        "plugin.json" = '{"id":"smoke.future","name":"future","version":"1.0.0","apiVersion":99}'
        "frontend/index.js" = 'mcsm.log("future");'
    }
    $future = Invoke-Cli @("plugin", "package", "inspect", "--zip", $futureZip) -AllowFailure
    Write-Result "apiVersion 超出区间被拒绝" `
        ((-not $future.ok) -and ($future.error.detail -match "apiVersion")) `
        ("code=" + $future.error.code + " detail=" + $future.error.detail)

    $oldZip = Join-Path $Assets "smoke-old.zip"
    New-RawZip -Path $oldZip -Entries @{
        "plugin.json" = '{"id":"smoke.old","name":"old","version":"1.0.0","apiVersion":0}'
        "frontend/index.js" = 'mcsm.log("old");'
    }
    $old = Invoke-Cli @("plugin", "package", "inspect", "--zip", $oldZip) -AllowFailure
    Write-Result "apiVersion 低于下限被拒绝" ((-not $old.ok) -and ($old.error.detail -match "apiVersion")) `
        ("detail=" + $old.error.detail)

    # 字符串形式仍然接受，但会提示改成整数
    $stringZip = Join-Path $Assets "smoke-stringapi.zip"
    New-RawZip -Path $stringZip -Entries @{
        "plugin.json" = '{"id":"smoke.stringapi","name":"stringapi","version":"1.0.0","apiVersion":"2","permissions":["ui.pages"]}'
        "frontend/index.js" = 'mcsm.log("string");'
    }
    $stringApi = Invoke-Cli @("plugin", "package", "inspect", "--zip", $stringZip)
    Write-Result "apiVersion 字符串形式兼容并给出提示" `
        ($stringApi.ok -and $stringApi.data.apiVersion -eq 2 -and $stringApi.warnings.Count -gt 0) `
        ("apiVersion=" + $stringApi.data.apiVersion + " warnings=" + $stringApi.warnings.Count)

    # minManagerVersion 只提示，不拦截
    $minVersionZip = Join-Path $Assets "smoke-minversion.zip"
    New-RawZip -Path $minVersionZip -Entries @{
        "plugin.json" = '{"id":"smoke.minversion","name":"minversion","version":"1.0.0","apiVersion":2,"minManagerVersion":"99.0.0","permissions":["ui.pages"]}'
        "frontend/index.js" = 'mcsm.log("min");'
    }
    $minVersion = Invoke-Cli @("plugin", "package", "inspect", "--zip", $minVersionZip)
    Write-Result "minManagerVersion 仅提示不拦截" `
        ($minVersion.ok -and $minVersion.warnings.Count -gt 0) `
        ("warnings=" + ($minVersion.warnings -join " / "))

    # zip-slip：../ 与绝对路径都必须被拒绝，且不能在目录外留下文件
    $slipZip = Join-Path $Assets "smoke-slip.zip"
    New-RawZip -Path $slipZip -Entries @{
        "plugin.json" = $manifestJson
        "../smoke-escaped.txt" = "escaped"
        "frontend/index.js" = 'mcsm.log("slip");'
    }
    $slip = Invoke-Cli @("plugin", "package", "install", "--zip", $slipZip) -AllowFailure
    Write-Result "zip-slip 路径被拒绝" (-not $slip.ok) ("code=" + $slip.error.code)
    Write-Result "目录外没有生成文件" (-not (Test-Path (Join-Path $DataRoot "smoke-escaped.txt"))) `
        "escaped file was written!"

    $absZip = Join-Path $Assets "smoke-absolute.zip"
    New-RawZip -Path $absZip -Entries @{
        "plugin.json" = $manifestJson
        "C:/Windows/Temp/mcsm-smoke-evil.txt" = "evil"
        "frontend/index.js" = 'mcsm.log("abs");'
    }
    $absolute = Invoke-Cli @("plugin", "package", "install", "--zip", $absZip) -AllowFailure
    Write-Result "绝对路径条目被拒绝" (-not $absolute.ok) ("code=" + $absolute.error.code)

    # 入口指向包外 -> 拒绝
    $escapeZip = Join-Path $Assets "smoke-entryescape.zip"
    New-RawZip -Path $escapeZip -Entries @{
        "plugin.json" = '{"id":"smoke.escape","name":"escape","version":"1.0.0","apiVersion":2,"permissions":[],"backend":{"entry":"../../evil.exe"}}'
    }
    $escape = Invoke-Cli @("plugin", "package", "inspect", "--zip", $escapeZip) -AllowFailure
    Write-Result "入口越界被拒绝" `
        ((-not $escape.ok) -and $escape.error.code -eq "INVALID_PLUGIN_PACKAGE" -and $escape.error.detail) `
        ("detail=" + $escape.error.detail)

    $apiInfo = Invoke-Cli @("plugin", "api")
    Write-Result "plugin api 暴露区间与安全策略" `
        ($apiInfo.ok -and $apiInfo.data.apiVersion -eq 2 -and $apiInfo.data.supportedMinApi -eq 2 `
            -and $apiInfo.data.supportedMaxApi -eq 2 -and $apiInfo.data.apiVersionPolicy.type -eq "integer" `
            -and $apiInfo.data.apiRevision -eq "2.1" `
            -and $apiInfo.data.apiVersionPolicy.revision -eq "2.1" `
            -and $apiInfo.data.security.installRootPolicy -and $apiInfo.data.permissions.Count -ge 10) `
        "missing apiVersionPolicy/security in plugin api output"

    Write-Result "插件目录外的安装被拒绝" `
        ((Invoke-Cli @("plugin", "package", "install", "--zip", $frontZip, "--expect", "../evil") -AllowFailure).ok -eq $false) `
        "expected an id mismatch / unsafe path rejection"

    # ------------------------------------------------ permission model -------
    Write-Host ""
    Write-Host "plugin permission model" -ForegroundColor Cyan

    if ($nodeAvailable) {
        $permissionBackend = @'
const fs = require("fs");
const cp = require("child_process");
const path = require("path");
const readline = require("readline");
readline.createInterface({ input: process.stdin }).on("line", (line) => {
  let request;
  try {
    request = JSON.parse(line);
    const params = request.params || {};
    const pluginData = process.env.MCSM_PLUGIN_DATA || "";
    const home = pluginData ? path.resolve(pluginData, "../../..") : "";
    const serverDir = home ? path.join(home, "servers") : "";
    let data = {};
    let response = null;
    if (request.method === "read")
      data = { text: fs.readFileSync(params.path || path.join(serverDir, "permission-probe.txt"), "utf8") };
    else if (request.method === "write") {
      fs.writeFileSync(params.path || path.join(serverDir, "permission-written.txt"),
        params.text || "allowed");
      data = { written: true };
    } else if (request.method === "spawn")
      data = { text: cp.execFileSync(process.execPath,
        ["-e", "process.stdout.write('spawned')"], { encoding: "utf8" }) };
    else if (request.method === "env")
      data = {
        backend: process.env.MCSM_BACKEND || "",
        home: process.env.MCSM_HOME || "",
        granted: process.env.MCSM_GRANTED_PERMISSIONS || ""
      };
    else if (request.method === "snapshot") {
      const first = (request.servers || [])[0] || {};
      data = {
        count: (request.servers || []).length,
        serversDir: request.serversDir || "",
        apiRevision: request.apiRevision || "",
        firstHasPassword: Object.prototype.hasOwnProperty.call(first, "rconPassword")
      };
    } else if (request.method === "register" || request.method === "register-escape" ||
               request.method === "register-root") {
      const escape = request.method === "register-escape";
      const root = request.method === "register-root";
      const id = escape ? "porter-unsafe" : (root ? "porter-root" : "porter-smoke");
      const staging = escape
        ? path.join(pluginData, "exports", "register-escape", "server")
        : (root ? path.join(pluginData, "tmp")
                : path.join(pluginData, "tmp", "register-fixture", "server"));
      fs.mkdirSync(staging, { recursive: true });
      fs.writeFileSync(path.join(staging, "server.properties"), "server-port=26011\n");
      data = { staged: true };
      response = {
        registerServer: {
          id,
          name: "Porter Smoke",
          type: "paper",
          mcVersion: "1.21.4",
          build: "fixture",
          jarName: "server.jar",
          image: "eclipse-temurin:21-jre",
          runtime: "docker",
          memory: "2G",
          memoryLimit: "3G",
          port: 26011,
          rconPort: 26012,
          rconPassword: "porterSmokePassword01",
          motd: "fixture",
          levelName: "world",
          dir: path.join(request.serversDir || "", id),
          eulaAccepted: true,
          autoRestart: false,
          autoStart: false,
          manualInstall: false,
          status: "running",
          lastError: "must be cleared",
          lastStartAt: new Date().toISOString(),
          jdkHome: "C:\\unsafe\\jdk",
          extraJavaOptions: "-Dunsafe=true"
        },
        importStagingDir: staging,
        cleanupDir: path.dirname(staging)
      };
    } else if (request.method === "export") {
      const source = path.join(pluginData, "exports", "host-export.txt");
      fs.mkdirSync(path.dirname(source), { recursive: true });
      fs.writeFileSync(source, "exported through host");
      data = { source };
      response = { exportFile: { source, target: params.target || "" } };
    } else if (request.method === "export-many") {
      const target = params.target || "";
      const sources = ["first.txt", "second.txt"].map((name) => {
        const source = path.join(pluginData, "exports", name);
        fs.mkdirSync(path.dirname(source), { recursive: true });
        fs.writeFileSync(source, "batch: " + name);
        return source;
      });
      data = { sources };
      response = {
        exportFiles: sources.map((source) => ({
          source,
          target: path.join(target, path.basename(source))
        }))
      };
    }
    else
      data = { called: request.method };
    process.stdout.write(JSON.stringify(Object.assign({ ok: true, data }, response || {})) + "\n");
  } catch (error) {
    process.stdout.write(JSON.stringify({
      ok: false,
      error: { code: error.code || "PLUGIN_ERROR", message: error.message }
    }) + "\n");
  }
});
'@
        $permissionManifest = @{
            id = "smoke.permission"
            name = "Snow permission boundary"
            version = "1.0.0"
            apiVersion = 2
            scope = "backend"
            permissions = @(
                "filesystem.server.read",
                "filesystem.server.write",
                "process.spawn",
                "servers.read",
                "config.write",
                "server.import",
                "filesystem.export"
            )
            backend = @{ entry = "backend/index.js"; runtime = "node"; timeoutMs = 10000 }
            hooks = @("server.beforeStart")
        } | ConvertTo-Json -Depth 6
        $permissionZip = Join-Path $Assets "smoke-permission.zip"
        New-RawZip -Path $permissionZip -Entries @{
            "plugin.json" = $permissionManifest
            "backend/index.js" = $permissionBackend
        }

        $permissionTargetDir = Join-Path $DataRoot "servers"
        New-Item -ItemType Directory -Force -Path $permissionTargetDir | Out-Null
        $permissionTarget = Join-Path $permissionTargetDir "permission-probe.txt"
        Set-Content -Path $permissionTarget -Value "protected" -Encoding UTF8
        $permissionWriteTarget = Join-Path $permissionTargetDir "permission-written.txt"

        $permissionInstall = Invoke-Cli @(
            "plugin", "package", "install", "--zip", $permissionZip)
        Write-Result "API 2 install defaults to zero grants" `
            ($permissionInstall.ok -and $permissionInstall.data.grantedPermissions.Count -eq 0) `
            $permissionInstall.error.message

        $permissionView = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission")
        Write-Result "permission view does not mutate grants" `
            ($permissionView.ok -and $permissionView.data.grantedPermissions.Count -eq 0) `
            $permissionView.error.message

        $unknownGrant = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission",
            "--grant", "unknown.permission") -AllowFailure
        Write-Result "unknown permission is rejected" `
            ((-not $unknownGrant.ok) -and $unknownGrant.error.code -eq "INVALID_PERMISSIONS") `
            ($unknownGrant.error.code + " " + $unknownGrant.error.detail)

        $undeclaredGrant = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission",
            "--grant", "server.delete") -AllowFailure
        Write-Result "undeclared permission is rejected" `
            ((-not $undeclaredGrant.ok) -and $undeclaredGrant.error.code -eq "INVALID_PERMISSIONS") `
            ($undeclaredGrant.error.code + " " + $undeclaredGrant.error.detail)

        $deniedHostImport = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "register") -AllowFailure
        Write-Result "server import host action requires server.import" `
            ((-not $deniedHostImport.ok) -and $deniedHostImport.error.code -eq "PERMISSION_DENIED") `
            ($deniedHostImport.error.code + " " + $deniedHostImport.error.message)

        $deniedExportTarget = Join-Path $Assets "denied-host-export.txt"
        $deniedExportParams = @{ target = $deniedExportTarget } | ConvertTo-Json -Compress
        $deniedExportArg = '"' + $deniedExportParams.Replace('"', '\"') + '"'
        $deniedHostExport = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "export",
            "--params", $deniedExportArg) -AllowFailure
        Write-Result "file export host action requires filesystem.export" `
            ((-not $deniedHostExport.ok) -and $deniedHostExport.error.code -eq "PERMISSION_DENIED" -and
                -not (Test-Path $deniedExportTarget)) `
            ($deniedHostExport.error.code + " " + $deniedHostExport.error.message)

        $deniedRead = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "read") -AllowFailure
        Write-Result "zero-grant plugin cannot read server files" `
            ((-not $deniedRead.ok) -and $deniedRead.error.code -eq "ERR_ACCESS_DENIED") `
            ($deniedRead.error.code + " " + $deniedRead.error.message)

        $deniedWrite = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "write") -AllowFailure
        Write-Result "zero-grant plugin cannot write server files" `
            ((-not $deniedWrite.ok) -and (-not (Test-Path $permissionWriteTarget))) `
            ($deniedWrite.error.code + " " + $deniedWrite.error.message)

        $deniedSpawn = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "spawn") -AllowFailure
        Write-Result "zero-grant plugin cannot spawn processes" `
            ((-not $deniedSpawn.ok) -and $deniedSpawn.error.code -eq "ERR_ACCESS_DENIED") `
            ($deniedSpawn.error.code + " " + $deniedSpawn.error.message)

        $deniedHook = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission",
            "--method", "server.beforeStart") -AllowFailure
        Write-Result "server hooks require servers.read" `
            ((-not $deniedHook.ok) -and $deniedHook.error.code -eq "PERMISSION_DENIED" -and
                $deniedHook.error.detail -match "servers.read") `
            ($deniedHook.error.code + " " + $deniedHook.error.detail)

        $readGrant = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission",
            "--grant", "filesystem.server.read")
        $allowedRead = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "read") -AllowFailure
        Write-Result "granting filesystem.server.read enables reads" `
            ($readGrant.ok -and $allowedRead.ok -and $allowedRead.data.data.text.Trim() -eq "protected") `
            ($allowedRead.error.code + " " + $allowedRead.error.message)

        $writeStillDenied = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "write") -AllowFailure
        Write-Result "read grant does not imply write" `
            ((-not $writeStillDenied.ok) -and (-not (Test-Path $permissionWriteTarget))) `
            ($writeStillDenied.error.code + " " + $writeStillDenied.error.message)

        $broadGrant = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission",
            "--grant", "filesystem.server.read,filesystem.server.write,process.spawn,servers.read")
        $allowedWrite = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "write") -AllowFailure
        Write-Result "filesystem.server.write enables writes" `
            ($broadGrant.ok -and $allowedWrite.ok -and $allowedWrite.data.data.written -eq $true) `
            ($allowedWrite.error.code + " " + $allowedWrite.error.message)

        $allowedSpawn = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "spawn") -AllowFailure
        Write-Result "process.spawn enables child processes" `
            ($allowedSpawn.ok -and $allowedSpawn.data.data.text -eq "spawned") `
            ($allowedSpawn.error.code + " " + $allowedSpawn.error.message)

        $allowedHook = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission",
            "--method", "server.beforeStart") -AllowFailure
        Write-Result "servers.read enables server hooks" `
            ($allowedHook.ok -and $allowedHook.data.data.called -eq "server.beforeStart") `
            ($allowedHook.error.code + " " + $allowedHook.error.message)

        $environment = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "env") -AllowFailure
        Write-Result "plugin environment omits manager control paths" `
            ($environment.ok -and $environment.data.data.backend -eq "" -and
                $environment.data.data.home -eq "") `
            ("backend=" + $environment.data.data.backend + " home=" + $environment.data.data.home)

        $snapshot = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "snapshot") -AllowFailure
        $snapshotServersDir = if ($snapshot.data.data.serversDir) {
            $snapshot.data.data.serversDir.Replace("/", "\")
        } else {
            ""
        }
        Write-Result "servers.read injects a redacted server snapshot" `
            ($snapshot.ok -and $snapshot.data.data.count -ge 1 -and
                $snapshotServersDir -eq (Join-Path $DataRoot "servers") -and
                $snapshot.data.data.apiRevision -eq "2.1" -and
                -not $snapshot.data.data.firstHasPassword) `
            ($snapshot.error.code + " " + $snapshot.error.message)

        $hostGrant = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission",
            "--grant", "filesystem.server.read,filesystem.server.write,process.spawn,servers.read,server.import,filesystem.export")
        $escapeImport = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "register-escape") -AllowFailure
        $unsafePorterDir = Join-Path $DataRoot "servers\porter-unsafe"
        Write-Result "server.import rejects staging outside the plugin tmp directory" `
            ((-not $escapeImport.ok) -and
                $escapeImport.error.code -eq "PLUGIN_SERVER_IMPORT_INVALID" -and
                -not (Test-Path $unsafePorterDir)) `
            ($escapeImport.error.code + " " + $escapeImport.error.message)

        $rootImport = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "register-root") -AllowFailure
        $rootPorterDir = Join-Path $DataRoot "servers\porter-root"
        Write-Result "server.import rejects the plugin tmp root itself" `
            ((-not $rootImport.ok) -and
                $rootImport.error.code -eq "PLUGIN_SERVER_IMPORT_INVALID" -and
                -not (Test-Path $rootPorterDir)) `
            ($rootImport.error.code + " " + $rootImport.error.message)

        $register = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "register") -AllowFailure
        $registered = $register.data.data.registeredServer
        $porterServerDir = Join-Path $DataRoot "servers\porter-smoke"
        $registeredServerDir = if ($registered.dir) {
            [System.IO.Path]::GetFullPath($registered.dir).TrimEnd("\")
        } else {
            ""
        }
        $porterServers = Invoke-Cli @("server", "list")
        Write-Result "server.import registers a validated managed server" `
            ($hostGrant.ok -and $register.ok -and $registered.id -eq "porter-smoke" -and
                $registeredServerDir -eq $porterServerDir.TrimEnd("\") -and
                $registered.status -eq "stopped" -and $registered.jdkHome -eq "" -and
                $registered.extraJavaOptions -eq "" -and $registered.lastError -eq "" -and
                -not ($registered.PSObject.Properties.Name -contains "rconPassword") -and
                (Test-Path (Join-Path $porterServerDir "server.properties")) -and
                @($porterServers.data.servers | Where-Object id -eq "porter-smoke").Count -eq 1) `
            ($register.error.code + " " + $register.error.message + " " + $register.error.detail)

        $duplicateRegister = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "register") -AllowFailure
        $porterAfterDuplicate = Invoke-Cli @("server", "list")
        Write-Result "duplicate host import is rejected without an extra record" `
            ((-not $duplicateRegister.ok) -and
                $duplicateRegister.error.code -eq "PLUGIN_SERVER_IMPORT_FAILED" -and
                @($porterAfterDuplicate.data.servers | Where-Object id -eq "porter-smoke").Count -eq 1) `
            ($duplicateRegister.error.code + " " + $duplicateRegister.error.message)

        $exportTarget = Join-Path $Assets "porter-host-export.txt"
        $exportParams = @{ target = $exportTarget } | ConvertTo-Json -Compress
        $exportArg = '"' + $exportParams.Replace('"', '\"') + '"'
        $hostExport = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "export",
            "--params", $exportArg) -AllowFailure
        $exportedPath = if ($hostExport.data.data.exportedFile) {
            [System.IO.Path]::GetFullPath($hostExport.data.data.exportedFile).TrimEnd("\")
        } else {
            ""
        }
        Write-Result "filesystem.export copies plugin data to the requested target" `
            ($hostExport.ok -and $exportedPath -eq $exportTarget.TrimEnd("\") -and
                (Test-Path $exportTarget) -and
                (Get-Content -LiteralPath $exportTarget -Raw) -eq "exported through host") `
            ($hostExport.error.code + " " + $hostExport.error.message)

        $exportDir = Join-Path $Assets "porter-many"
        New-Item -ItemType Directory -Force -Path $exportDir | Out-Null
        $exportManyParams = @{ target = $exportDir } | ConvertTo-Json -Compress
        $exportManyArg = '"' + $exportManyParams.Replace('"', '\"') + '"'
        $hostExportMany = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "export-many",
            "--params", $exportManyArg) -AllowFailure
        $exportedMany = @($hostExportMany.data.data.exportedFiles)
        $firstExport = Join-Path $exportDir "first.txt"
        $secondExport = Join-Path $exportDir "second.txt"
        Write-Result "filesystem.export copies every requested batch target" `
            ($hostExportMany.ok -and $exportedMany.Count -eq 2 -and
                (Test-Path $firstExport) -and (Test-Path $secondExport) -and
                (Get-Content -LiteralPath $firstExport -Raw) -eq "batch: first.txt" -and
                (Get-Content -LiteralPath $secondExport -Raw) -eq "batch: second.txt") `
            ($hostExportMany.error.code + " " + $hostExportMany.error.message)

        $porterConfirm = New-ConfirmChallenge "server.delete" "porter-smoke"
        $porterDelete = Invoke-Cli @(
            "server", "delete", "--id", "porter-smoke", "--purge", "true",
            "--confirm-token", $porterConfirm.token, "--confirm-code", $porterConfirm.code)
        Write-Result "host-registered server can be deleted normally" `
            ($porterDelete.ok -and -not (Test-Path $porterServerDir)) `
            $porterDelete.error.message

        $upgradeManifest = @{
            id = "smoke.permission"
            name = "Snow permission boundary"
            version = "1.1.0"
            apiVersion = 2
            scope = "backend"
            permissions = @(
                "filesystem.server.read",
                "filesystem.server.write",
                "process.spawn",
                "servers.read",
                "config.write",
                "server.import",
                "filesystem.export"
            )
            backend = @{ entry = "backend/index.js"; runtime = "node"; timeoutMs = 10000 }
            hooks = @("server.beforeStart")
        } | ConvertTo-Json -Depth 6
        $upgradeZip = Join-Path $Assets "smoke-permission-upgrade.zip"
        New-RawZip -Path $upgradeZip -Entries @{
            "plugin.json" = $upgradeManifest
            "backend/index.js" = $permissionBackend
        }
        $upgrade = Invoke-Cli @(
            "plugin", "package", "install", "--zip", $upgradeZip, "--force")
        $upgradeGrants = @($upgrade.data.grantedPermissions)
        Write-Result "upgrade preserves old grants and withholds new permissions" `
            ($upgrade.ok -and $upgrade.data.version -eq "1.1.0" -and
                $upgradeGrants -contains "filesystem.server.read" -and
                $upgradeGrants -contains "servers.read" -and
                -not ($upgradeGrants -contains "config.write")) `
            ("grants=" + ($upgradeGrants -join ","))

        $revokeAll = Invoke-Cli @(
            "plugin", "package", "permissions", "--name", "smoke.permission", "--revoke-all")
        $readAfterRevoke = Invoke-Cli @(
            "plugin", "call", "--name", "smoke.permission", "--method", "read") -AllowFailure
        Write-Result "revoke-all immediately removes capabilities" `
            ($revokeAll.ok -and $revokeAll.data.grantedPermissions.Count -eq 0 -and
                (-not $readAfterRevoke.ok) -and $readAfterRevoke.error.code -eq "ERR_ACCESS_DENIED") `
            ($readAfterRevoke.error.code + " " + $readAfterRevoke.error.message)
    }

    # -------------------------------------------------- official plugin -------
    $officialDir = Join-Path (Split-Path -Parent $PSScriptRoot) "plugins\official\player-admin"
    if (Test-Path (Join-Path $officialDir "plugin.json")) {
        $officialZip = Join-Path $Assets "official-player-admin.zip"
        Push-Location $officialDir
        try { & $zipTool a -tzip $officialZip "." -y -bso0 -bsp0 | Out-Null } finally { Pop-Location }
        $official = Invoke-Cli @("plugin", "package", "inspect", "--zip", $officialZip) -AllowFailure
        $officialPerms = @($official.data.permissions)
        Write-Result "official player-admin package is API 2/global" `
            ($official.ok -and $official.data.version -eq "2.0.1" -and
                $official.data.apiVersion -eq 2 -and $official.data.scope -eq "global" -and
                $officialPerms -contains "filesystem.server.read" -and
                $officialPerms -contains "filesystem.server.write" -and
                -not ($officialPerms -contains "filesystem.data")) `
            ("version=" + $official.data.version + " apiVersion=" + $official.data.apiVersion +
                " scope=" + $official.data.scope + " code=" + $official.error.code)
    }

    # ------------------------------------------------- audit regressions -----
    Write-Host ""
    Write-Host "audit regressions (1.1.3)" -ForegroundColor Cyan

    $auditHome = Join-Path $DataRoot "audit-home"
    New-Item -ItemType Directory -Force -Path (Join-Path $auditHome "assets") | Out-Null
    $auditJar = Join-Path $auditHome "assets\fake.jar"
    [System.IO.File]::WriteAllBytes($auditJar, (New-Object byte[] 8192))

    $badRcon = Invoke-Cli @("install", "--name", "audit-rcon", "--manual", "true",
                            "--jar", $auditJar, "--port", "25611", "--rcon-port", "70000",
                            "--skip-docker", "true") -AllowFailure -HomeDir $auditHome
    Write-Result "invalid rcon port is rejected" `
        ((-not $badRcon.ok) -and $badRcon.error.code -eq "PORT_IN_USE") ("code=" + $badRcon.error.code)

    $samePort = Invoke-Cli @("install", "--name", "audit-same", "--manual", "true",
                             "--jar", $auditJar, "--port", "25612", "--rcon-port", "25612",
                             "--skip-docker", "true") -AllowFailure -HomeDir $auditHome
    Write-Result "game and rcon port must differ" `
        ((-not $samePort.ok) -and $samePort.error.code -eq "PORT_IN_USE") ("code=" + $samePort.error.code)

    $brokenHome = Join-Path $DataRoot "audit-broken-store"
    New-Item -ItemType Directory -Force -Path $brokenHome | Out-Null
    Set-Content -Path (Join-Path $brokenHome "servers.json") -Value '{ broken' -Encoding UTF8
    $brokenStore = Invoke-Cli @("server", "list") -AllowFailure -HomeDir $brokenHome
    $brokenBackup = Get-ChildItem $brokenHome -Filter "servers.json.broken-*" -ErrorAction SilentlyContinue
    Write-Result "corrupt servers.json is reported, not cleared" `
        ((-not $brokenStore.ok) -and $brokenStore.error.code -eq "STORE_CORRUPT") `
        ("code=" + $brokenStore.error.code)
    Write-Result "corrupt servers.json is backed up" ($null -ne $brokenBackup) "no .broken backup"

    if ($nodeAvailable) {
        $slowDir = Join-Path $DataRoot "audit-slow"
        New-Item -ItemType Directory -Force -Path $slowDir | Out-Null
        $slowManifest = @{
            id = "com.smoke.slow"; name = "slow"; version = "1.0.0"; apiVersion = 2
            scope = "backend"; license = "MIT"
            permissions = @("servers.read")
            backend = @{ entry = "backend/index.js"; runtime = "node"; timeoutMs = 250 }
            hooks = @("server.beforeStart")
        } | ConvertTo-Json -Depth 5
        $slowZip = Join-Path $slowDir "slow.zip"
        New-RawZip -Path $slowZip -Entries @{
            "plugin.json" = $slowManifest
            "backend/index.js" = "setTimeout(function(){process.stdout.write(JSON.stringify({ok:true,data:{}})+'\n');},2000);"
        }
        $installSlow = Invoke-Cli @("plugin", "package", "install", "--zip", $slowZip,
                                    "--grant", "servers.read") -HomeDir $auditHome
        $slowCall = Invoke-Cli @("plugin", "call", "--name", "com.smoke.slow",
                                 "--method", "server.beforeStart") -AllowFailure -HomeDir $auditHome
        Write-Result "backend.timeoutMs is honoured" `
            ($installSlow.ok -and (-not $slowCall.ok) -and $slowCall.error.code -eq "PLUGIN_TIMEOUT") `
            ("code=" + $slowCall.error.code)
    }
}

# ------------------------------------------------- maintenance cleanup -------
Write-Host ""
Write-Host "maintenance cleanup" -ForegroundColor Cyan
$cleanupCache = Join-Path $DataRoot "cache\smoke-cache.tmp"
$cleanupRotatedLog = Join-Path $DataRoot "logs\backend.log.1"
$cleanupConsole = Join-Path $serverDir "logs\console.log"
$cleanupWorld = Join-Path $serverDir "world\cleanup-sentinel.txt"
$cleanupConfig = Join-Path $serverDir "server.properties"
$cleanupBackup = Join-Path $serverDir "backups\cleanup-sentinel.txt"
foreach ($path in @($cleanupCache, $cleanupRotatedLog, $cleanupConsole,
                    $cleanupWorld, $cleanupConfig, $cleanupBackup)) {
    New-Item -ItemType Directory -Force -Path (Split-Path -Parent $path) | Out-Null
    Set-Content -LiteralPath $path -Value "smoke cleanup sentinel" -Encoding UTF8
}
$cleanup = Invoke-Cli @("maintenance", "clean")
Write-Result "maintenance clean succeeds" ($cleanup.ok) $cleanup.error.message
Write-Result "maintenance clean removes cache and rotated logs" `
    ((-not (Test-Path $cleanupCache)) -and (-not (Test-Path $cleanupRotatedLog))) `
    "cache or rotated log still exists"
Write-Result "maintenance clean removes stopped server console log" `
    (-not (Test-Path $cleanupConsole)) "console.log still exists"
Write-Result "maintenance clean preserves world, config and backups" `
    ((Test-Path $cleanupWorld) -and (Test-Path $cleanupConfig) -and (Test-Path $cleanupBackup)) `
    "a protected server sentinel was removed"
Write-Result "maintenance clean reports reclaimed bytes" `
    ($cleanup.ok -and $cleanup.data.deletedFiles -ge 3 -and $cleanup.data.deletedBytes -gt 0) `
    ("files=" + $cleanup.data.deletedFiles + " bytes=" + $cleanup.data.deletedBytes)

# ----------------------------------------------------------------- cleanup ----
Write-Host ""
Write-Host "cleanup" -ForegroundColor Cyan
$deleteWithoutConfirm = Invoke-Cli @("server", "delete", "--id", $serverId, "--purge", "true") -AllowFailure
Write-Result "server delete requires backend confirmation" `
    ((-not $deleteWithoutConfirm.ok) -and $deleteWithoutConfirm.error.code -eq "CONFIRMATION_REQUIRED") `
    ("code=" + $deleteWithoutConfirm.error.code)
$deleteConfirm = New-ConfirmChallenge "server.delete" $serverId
$delete = Invoke-Cli @("server", "delete", "--id", $serverId, "--purge", "true",
                       "--delete-backups", "true", "--confirm-token", $deleteConfirm.token,
                       "--confirm-code", $deleteConfirm.code)
Write-Result "server delete" ($delete.ok) $delete.error.message
Write-Result "server delete reports backup cleanup" `
    ($delete.ok -and $delete.data.backupsDeleted) ("backupsDeleted=" + $delete.data.backupsDeleted)
Write-Result "server directory removed" (-not (Test-Path $serverDir)) "directory still exists"

$finalList = Invoke-Cli @("server", "list")
Write-Result "server list empty again" ($finalList.data.count -eq 0) ("count=" + $finalList.data.count)

Write-Host ""
Write-Host ("passed: " + $script:passed + "   failed: " + $script:failed) `
    -ForegroundColor $(if ($script:failed -eq 0) { "Green" } else { "Red" })
foreach ($note in $script:notes) { Write-Host ("note: " + $note) -ForegroundColor DarkGray }

if (-not $KeepData) {
    Remove-ManagedDirectory -Path $DataRoot
    Write-Host "removed smoke data root"
} else {
    Write-Host "kept smoke data root: $DataRoot"
}

exit $script:failed
