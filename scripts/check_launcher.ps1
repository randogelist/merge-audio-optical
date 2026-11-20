#requires -Version 7.0
param(
    [Parameter(Mandatory = $true)][string]$LauncherPath,
    [Parameter(Mandatory = $true)][string]$ProbePath,
    [Parameter(Mandatory = $true)][string]$ReportPath
)
$ErrorActionPreference = 'Stop'
$launcherSource = (Resolve-Path -LiteralPath $LauncherPath).Path
$probeSource = (Resolve-Path -LiteralPath $ProbePath).Path
$reportFile = [IO.Path]::GetFullPath($ReportPath)
$fixtureRoot = Join-Path ([IO.Path]::GetTempPath()) ('OpticalAudio launcher regression ' + [Guid]::NewGuid().ToString('N'))
$appDirectory = Join-Path $fixtureRoot 'application with spaces'
$fakeUserProfile = Join-Path $fixtureRoot 'profile with spaces'
$fakeLocalAppData = Join-Path $fixtureRoot 'local application data'
$fakeTemp = Join-Path $fixtureRoot 'temporary files'
$testLauncher = Join-Path $appDirectory 'run.cmd'
$testProbe = Join-Path $appDirectory 'OpticalAudio.exe'
$script:CaseCount = 0
$script:Transcript = [Collections.Generic.List[string]]::new()
$legacyLock = $null
$explicitLock = $null
$failed = $false

function Write-Record([string]$Line) {
    $script:Transcript.Add($Line)
    Write-Output $Line
}
function Require([bool]$Condition, [string]$Reason) {
    if (-not $Condition) { throw $Reason }
}
function Record-Case([string]$Name) {
    $script:CaseCount += 1
    Write-Record "LAUNCHER_CASE=PASS NAME=$Name"
}
function Record-Run([string]$Name, $Run) {
    Write-Record "LAUNCHER_SUBPROCESS=$Name EXIT=$($Run.Code)"
    foreach ($line in ($Run.Stdout -split '\r?\n')) {
        if ($line.Length) { Write-Record $line }
    }
    foreach ($line in ($Run.Stderr -split '\r?\n')) {
        if ($line.Length) { Write-Record "STDERR: $line" }
    }
}
function Csv-Path($Run) {
    $found = [regex]::Matches($Run.Stdout, '(?m)^LAUNCHER_PROBE_CSV=([^\r\n]+)')
    Require ($found.Count -eq 1) 'Expected exactly one probe CSV path'
    return $found[0].Groups[1].Value
}
function Require-Default($Run, [string]$ExpectedRoot) {
    Require ($Run.Code -eq 0) 'Default launcher run failed'
    Require ($Run.Stdout -match '(?m)^LAUNCHER_PROBE_CSV_COUNT=1\r?$') 'Default CSV argument count changed'
    Require ($Run.Stdout -match '(?m)^LAUNCHER_PROBE_CSV_OPEN=PASS\r?$') 'Default CSV was not opened by original file helper'
    $csv = Csv-Path $Run
    $prefix = [IO.Path]::GetFullPath((Join-Path $ExpectedRoot 'OpticalAudio/Timings')) + [IO.Path]::DirectorySeparatorChar
    Require ($csv.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) 'Default CSV escaped the chosen per-user root'
    Require ([IO.Path]::GetFileName($csv) -eq 'timings.csv') 'Unexpected default CSV filename'
    Require ([IO.File]::ReadAllText($csv) -eq "launcher probe`r`n") 'The new CSV did not receive exactly this probe run'
}
function Invoke-CheckProcess([bool]$ThroughLauncher, [string[]]$Arguments, [string]$LocalRoot = $fakeLocalAppData) {
    $info = [Diagnostics.ProcessStartInfo]::new()
    $info.UseShellExecute = $false
    $info.WorkingDirectory = $appDirectory
    $info.RedirectStandardOutput = $true
    $info.RedirectStandardError = $true
    $info.RedirectStandardInput = $true
    $info.CreateNoWindow = $true
    # These changes affect only this child. No user or machine variables change.
    $info.Environment['USERPROFILE'] = $fakeUserProfile
    $info.Environment['LOCALAPPDATA'] = $LocalRoot
    $info.Environment['TEMP'] = $fakeTemp
    $info.Environment['TMP'] = $fakeTemp
    if ($ThroughLauncher) {
        $info.FileName = $env:ComSpec
        $command = '"' + $testLauncher + '"'
        foreach ($argument in $Arguments) {
            Require ($argument -notmatch '["\r\n]') 'Fixture argument cannot be safely quoted for CMD'
            $command += ' "' + $argument + '"'
        }
        # CMD /S strips the extra outer pair, preserving the quoted batch path.
        $info.Arguments = '/d /s /c "' + $command + '"'
    } else {
        $info.FileName = $testProbe
        foreach ($argument in $Arguments) { $info.ArgumentList.Add($argument) }
    }
    $process = [Diagnostics.Process]::new()
    $process.StartInfo = $info
    try {
        Require ($process.Start()) 'Could not start launcher regression subprocess'
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        # The real launcher pauses on exit. Supply Enter without a desktop.
        try { $process.StandardInput.WriteLine('') } catch { }
        try { $process.StandardInput.Close() } catch { }
        if (-not $process.WaitForExit(20000)) {
            $process.Kill($true)
            $process.WaitForExit()
            throw 'Launcher subprocess exceeded its 20-second timeout'
        }
        return [pscustomobject]@{
            Code = $process.ExitCode
            Stdout = $stdout.GetAwaiter().GetResult()
            Stderr = $stderr.GetAwaiter().GetResult()
        }
    } finally { $process.Dispose() }
}

try {
    foreach ($directory in @($appDirectory, $fakeUserProfile, $fakeLocalAppData, $fakeTemp)) {
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
    }
    Copy-Item -LiteralPath $launcherSource -Destination $testLauncher
    Copy-Item -LiteralPath $probeSource -Destination $testProbe
    Write-Record 'LAUNCHER_CHECK_PLATFORM=external-native-Windows ORIGINAL_APPEND_HELPER=yes ENGINES_OPENED=0'

    $legacy = Join-Path $fakeUserProfile 'OpticalAudio_Timings.csv'
    $legacyContents = "Existing timing data must survive.`r`n"
    [IO.File]::WriteAllText($legacy, $legacyContents)
    $legacyLock = [IO.File]::Open($legacy, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    $run = Invoke-CheckProcess -ThroughLauncher $false -Arguments @('--csv', $legacy)
    Record-Run 'locked_legacy_reproduction' $run
    Require ($run.Code -eq 23 -and $run.Stderr -match 'LAUNCHER_PROBE_CSV_OPEN=FAIL') 'Original file helper did not reproduce the locked CSV failure'
    Record-Case 'locked_legacy_reproduction'

    $first = Invoke-CheckProcess -ThroughLauncher $true -Arguments @()
    Record-Run 'first_default_with_legacy_locked' $first
    Require-Default $first $fakeLocalAppData
    Record-Case 'first_default_with_legacy_locked'
    $second = Invoke-CheckProcess -ThroughLauncher $true -Arguments @()
    Record-Run 'second_unique_default_with_legacy_locked' $second
    Require-Default $second $fakeLocalAppData
    Require ((Csv-Path $first) -ne (Csv-Path $second)) 'Two launches reused a timing file'
    $legacyLock.Dispose()
    $legacyLock = $null
    Require ([IO.File]::ReadAllText($legacy) -eq $legacyContents) 'The old log was changed'
    Record-Case 'second_unique_default_with_legacy_locked'

    $explicit = Join-Path $fixtureRoot 'explicit timing file.csv'
    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--csv', $explicit)
    Record-Run 'explicit_csv_preserved' $run
    Require ($run.Code -eq 0 -and (Csv-Path $run) -eq $explicit) 'Explicit CSV was redirected'
    Require ($run.Stdout -match '(?m)^LAUNCHER_PROBE_CSV_COUNT=1\r?$') 'Launcher injected a CSV despite an explicit choice'
    Record-Case 'explicit_csv_preserved'
    $explicitContents = [IO.File]::ReadAllText($explicit)
    $explicitLock = [IO.File]::Open($explicit, [IO.FileMode]::Open, [IO.FileAccess]::ReadWrite, [IO.FileShare]::None)
    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--csv', $explicit)
    Record-Run 'locked_explicit_csv_failure_preserved' $run
    Require ($run.Code -eq 23 -and (Csv-Path $run) -eq $explicit) 'Locked explicit CSV was redirected or its error status was swallowed'
    Require ($run.Stderr -match 'LAUNCHER_PROBE_CSV_OPEN=FAIL') 'Locked explicit path did not fail at the original helper'
    $explicitLock.Dispose()
    $explicitLock = $null
    Require ([IO.File]::ReadAllText($explicit) -eq $explicitContents) 'Locked explicit file changed'
    Record-Case 'locked_explicit_csv_failure_preserved'

    $blockedLocalRoot = Join-Path $fixtureRoot 'localappdata blocked by a file'
    [IO.File]::WriteAllText($blockedLocalRoot, 'A directory cannot be created below this file.')
    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @() -LocalRoot $blockedLocalRoot
    Record-Run 'temp_fallback' $run
    Require-Default $run $fakeTemp
    Record-Case 'temp_fallback'

    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--help')
    Record-Run 'help_passthrough' $run
    Require ($run.Code -eq 0 -and $run.Stdout -match '(?m)^LAUNCHER_PROBE_MODE=help\r?$') 'Help arguments were changed'
    Require ($run.Stdout -notmatch 'LAUNCHER_PROBE_CSV=') 'Help unexpectedly opened a timing file'
    Record-Case 'help_passthrough'

    $preview = Join-Path $fixtureRoot 'preview directory with spaces'
    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--ui-check', $preview)
    Record-Run 'ui_check_passthrough' $run
    Require ($run.Code -eq 0 -and $run.Stdout -match '(?m)^LAUNCHER_PROBE_MODE=ui-check\r?$') 'UI-check arguments were changed'
    Require ($run.Stdout.Contains('LAUNCHER_PROBE_UI_DIRECTORY=' + $preview)) 'UI-check directory did not survive argument quoting'
    Record-Case 'ui_check_passthrough'

    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--scout', '--quick')
    Record-Run 'scout_first_argument' $run
    Require-Default $run $fakeLocalAppData
    Require ($run.Stdout -match '(?m)^LAUNCHER_PROBE_MODE=scout\r?$') '--scout was not preserved as the first argument'
    Record-Case 'scout_first_argument'

    $run = Invoke-CheckProcess -ThroughLauncher $true -Arguments @('--probe-exit', '37')
    Record-Run 'subprocess_exit_status' $run
    Require ($run.Code -eq 37 -and $run.Stdout -match '(?m)^LAUNCHER_PROBE_CSV_OPEN=PASS\r?$') 'Launcher changed the subprocess exit status'
    Record-Case 'subprocess_exit_status'
    Require ($script:CaseCount -eq 10) 'Incomplete launcher case set'
    Write-Record "LAUNCHER_CHECK=PASS CASES=$script:CaseCount"
} catch {
    $failed = $true
    Write-Record ('LAUNCHER_CHECK=FAIL DETAIL=' + $_.Exception.Message)
} finally {
    if ($legacyLock) { $legacyLock.Dispose() }
    if ($explicitLock) { $explicitLock.Dispose() }
    $reportDirectory = [IO.Path]::GetDirectoryName($reportFile)
    New-Item -ItemType Directory -Path $reportDirectory -Force | Out-Null
    $script:Transcript | Set-Content -LiteralPath $reportFile -Encoding utf8
    if (Test-Path -LiteralPath $fixtureRoot) { Remove-Item -LiteralPath $fixtureRoot -Recurse -Force }
}
if ($failed) { exit 1 }
