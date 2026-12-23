param([string]$SourceDirectory = (Split-Path -Parent $PSScriptRoot), [string]$TestDirectory = (Join-Path (Split-Path -Parent $PSScriptRoot) 'out\compatibility-tests'))
$ErrorActionPreference = 'Stop'
. (Join-Path $SourceDirectory 'scripts\MpcHc-Compatibility.ps1')
function Require([bool]$Value, [string]$Reason) { if (!$Value) { throw $Reason } }
$root = Join-Path ([IO.Path]::GetFullPath($TestDirectory)) ([guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $root -Force | Out-Null
$key = 'HKCU:\Software\ARE-MPC-Compatibility-Test-' + [guid]::NewGuid().ToString('N')
try {
    # 1. Version metadata helper checks.
    Require ($null -eq (Get-AreMpcVersion (Join-Path $root 'missing.exe'))) 'Missing executable returned a version'
    $cmdExe = Join-Path $env:SystemRoot 'System32\cmd.exe'
    Require ($null -ne (Get-AreMpcVersion $cmdExe)) 'Valid PE version metadata was not parsed'

    # 2. Legacy MPC-HC (< 2.8.6) registry profile: disables Audio Switcher and restores on uninstall.
    New-Item -Path $key -Force | Out-Null
    New-ItemProperty -LiteralPath $key -Name AudioRendererType -Value 'Old renderer' -PropertyType String | Out-Null
    New-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 1 -PropertyType DWord | Out-Null
    $legacyProfile = [pscustomobject]@{ Type = 'registry'; Path = $key; MpcVersion = [version]'2.8.5.0' }
    $backup = Join-Path $root 'registry-backup.json'
    Set-AreMpcCompatibility -Profiles @($legacyProfile) -BackupPath $backup
    Require ((Get-ItemProperty -LiteralPath $key).AudioRendererType -eq $script:AreMpcMoniker) 'ARE was not selected (< 2.8.6)'
    Require ((Get-ItemProperty -LiteralPath $key).EnableAudioSwitcher -eq 0) 'Blocking audio switcher was not disabled for MPC-HC < 2.8.6'
    New-ItemProperty -LiteralPath $key -Name Volume -Value 77 -PropertyType DWord | Out-Null
    Set-AreMpcCompatibility -Profiles @($legacyProfile) -BackupPath $backup
    Restore-AreMpcCompatibility -BackupPath $backup
    $settings = Get-ItemProperty -LiteralPath $key
    Require ($settings.AudioRendererType -eq 'Old renderer' -and $settings.EnableAudioSwitcher -eq 1 -and $settings.Volume -eq 77) 'Reinstall lost original settings or uninstall overwrote unrelated preferences'
    Set-AreMpcCompatibility -Profiles @($legacyProfile) -BackupPath $backup
    Set-ItemProperty -LiteralPath $key -Name AudioRendererType -Value 'New user choice'
    Restore-AreMpcCompatibility -BackupPath $backup
    Require ((Get-ItemProperty -LiteralPath $key).AudioRendererType -eq 'New user choice') 'Uninstall overwrote a later user choice'

    # 3. Modern MPC-HC (>= 2.8.6) registry profile: keeps Audio Switcher enabled.
    Set-ItemProperty -LiteralPath $key -Name AudioRendererType -Value 'Old renderer'
    Set-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 1
    $modernProfile = [pscustomobject]@{ Type = 'registry'; Path = $key; MpcVersion = [version]'2.8.6.0' }
    $modernBackup = Join-Path $root 'modern-backup.json'
    Set-AreMpcCompatibility -Profiles @($modernProfile) -BackupPath $modernBackup
    $settings = Get-ItemProperty -LiteralPath $key
    Require ($settings.AudioRendererType -eq $script:AreMpcMoniker) 'ARE was not selected (2.8.6+)'
    Require ($settings.EnableAudioSwitcher -eq 1) 'Audio Switcher was disabled on MPC-HC 2.8.6+'
    # If the user later disables Audio Switcher themselves on 2.8.6+, uninstall must not overwrite that choice.
    Set-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 0
    Restore-AreMpcCompatibility -BackupPath $modernBackup
    $settings = Get-ItemProperty -LiteralPath $key
    Require ($settings.AudioRendererType -eq 'Old renderer' -and $settings.EnableAudioSwitcher -eq 0) 'Uninstall overwrote user Audio Switcher preference on 2.8.6+'

    # 4. Upgrade from ARE <= 0.3.7 on MPC-HC 2.8.7: re-enables Audio Switcher previously disabled by ARE.
    Set-ItemProperty -LiteralPath $key -Name AudioRendererType -Value $script:AreMpcMoniker
    Set-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 0
    $upgradeBackup = Join-Path $root 'upgrade-legacy-backup.json'
    # Simulate exact 0.3.7 backup format (no SwitcherDisabledByAre property).
    [IO.File]::WriteAllText($upgradeBackup, (@{ Profiles = @(@{ Type = 'registry'; Path = $key; Renderer = 'Old renderer'; Switcher = 1 }) } | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
    $upgradeProfile = [pscustomobject]@{ Type = 'registry'; Path = $key; MpcVersion = [version]'2.8.7.0' }
    Set-AreMpcCompatibility -Profiles @($upgradeProfile) -BackupPath $upgradeBackup
    $settings = Get-ItemProperty -LiteralPath $key
    Require ($settings.AudioRendererType -eq $script:AreMpcMoniker -and $settings.EnableAudioSwitcher -eq 1) 'Upgrading from older ARE on MPC-HC 2.8.7 did not re-enable Audio Switcher'

    # 5. Upgrade on MPC-HC 2.8.7 when user already had Audio Switcher disabled before ARE: preserve user's 0.
    Set-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 0
    $userDisabledBackup = Join-Path $root 'user-disabled-backup.json'
    [IO.File]::WriteAllText($userDisabledBackup, (@{ Profiles = @(@{ Type = 'registry'; Path = $key; Renderer = 'Old renderer'; Switcher = 0 }) } | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
    Set-AreMpcCompatibility -Profiles @($upgradeProfile) -BackupPath $userDisabledBackup
    Require ((Get-ItemProperty -LiteralPath $key).EnableAudioSwitcher -eq 0) 'Installer overrode pre-existing user EnableAudioSwitcher=0'

    # 6. Unknown MPC-HC version: do NOT disable Audio Switcher blindly.
    Set-ItemProperty -LiteralPath $key -Name AudioRendererType -Value 'Old renderer'
    Set-ItemProperty -LiteralPath $key -Name EnableAudioSwitcher -Value 1
    $unknownProfile = [pscustomobject]@{ Type = 'registry'; Path = $key; MpcVersion = $null }
    $unknownBackup = Join-Path $root 'unknown-backup.json'
    Set-AreMpcCompatibility -Profiles @($unknownProfile) -BackupPath $unknownBackup
    $settings = Get-ItemProperty -LiteralPath $key
    Require ($settings.AudioRendererType -eq $script:AreMpcMoniker -and $settings.EnableAudioSwitcher -eq 1) 'Unknown MPC-HC version disabled Audio Switcher blindly'
    Restore-AreMpcCompatibility -BackupPath $unknownBackup
    Require ((Get-ItemProperty -LiteralPath $key).AudioRendererType -eq 'Old renderer') 'Unknown version profile was not restored on uninstall'

    # 7. Portable .ini profiles across encodings for < 2.8.6, >= 2.8.6, upgrade re-enable, and unknown version.
    foreach ($encoding in @([Text.Encoding]::Unicode, [Text.UTF8Encoding]::new($true), [Text.UTF8Encoding]::new($false))) {
        # Legacy < 2.8.6 portable INI.
        $path = Join-Path $root ('mpc-legacy-' + [guid]::NewGuid().ToString('N') + '.ini')
        $text = "[Other]`r`nName=Unicode " + [char]0x03a9 + "`r`n[Settings]`r`nVolume=77`r`nAudioRendererType=Old renderer`r`n[Last]`r`nKeep=1`r`n"
        [IO.File]::WriteAllText($path, $text, $encoding)
        $iniBackup = $path + '.json'
        Set-AreMpcCompatibility -Profiles @([pscustomobject]@{ Type = 'ini'; Path = $path; MpcVersion = [version]'2.8.5.0' }) -BackupPath $iniBackup
        $modified = Read-AreIni $path
        Require ((Get-AreIniSetting $modified.Text 'EnableAudioSwitcher') -eq '0') 'Portable audio switcher remained enabled for < 2.8.6'
        Require ($modified.Text.Contains('Name=Unicode ' + [char]0x03a9)) 'Portable Unicode settings changed'
        # Upgrade that portable INI to MPC-HC 2.8.6+: must remove EnableAudioSwitcher=0 (restoring default enabled).
        Set-AreMpcCompatibility -Profiles @([pscustomobject]@{ Type = 'ini'; Path = $path; MpcVersion = [version]'2.8.6.0' }) -BackupPath $iniBackup
        $upgraded = Read-AreIni $path
        Require ($null -eq (Get-AreIniSetting $upgraded.Text 'EnableAudioSwitcher')) 'Portable upgrade to 2.8.6+ did not re-enable default Audio Switcher'
        Restore-AreMpcCompatibility -BackupPath $iniBackup
        Require ([IO.File]::ReadAllText($path) -eq $text) 'Portable settings were not restored exactly'

        # Fresh 2.8.6+ portable INI: must leave EnableAudioSwitcher untouched.
        $modernIni = Join-Path $root ('mpc-modern-' + [guid]::NewGuid().ToString('N') + '.ini')
        $modernText = "[Settings]`r`nAudioRendererType=Old renderer`r`nEnableAudioSwitcher=1`r`n"
        [IO.File]::WriteAllText($modernIni, $modernText, $encoding)
        $modernIniBackup = $modernIni + '.json'
        Set-AreMpcCompatibility -Profiles @([pscustomobject]@{ Type = 'ini'; Path = $modernIni; MpcVersion = [version]'2.8.6.0' }) -BackupPath $modernIniBackup
        $modernModified = Read-AreIni $modernIni
        Require ((Get-AreIniSetting $modernModified.Text 'AudioRendererType') -eq $script:AreMpcMoniker) 'Portable 2.8.6+ did not select ARE'
        Require ((Get-AreIniSetting $modernModified.Text 'EnableAudioSwitcher') -eq '1') 'Portable 2.8.6+ disabled Audio Switcher'
        Restore-AreMpcCompatibility -BackupPath $modernIniBackup
        Require ([IO.File]::ReadAllText($modernIni) -eq $modernText) 'Portable 2.8.6+ settings were not restored exactly'

        # Unknown version portable INI: must leave EnableAudioSwitcher untouched.
        $unknownIni = Join-Path $root ('mpc-unknown-' + [guid]::NewGuid().ToString('N') + '.ini')
        [IO.File]::WriteAllText($unknownIni, $modernText, $encoding)
        $unknownIniBackup = $unknownIni + '.json'
        Set-AreMpcCompatibility -Profiles @([pscustomobject]@{ Type = 'ini'; Path = $unknownIni; MpcVersion = $null }) -BackupPath $unknownIniBackup
        $unknownModified = Read-AreIni $unknownIni
        Require ((Get-AreIniSetting $unknownModified.Text 'EnableAudioSwitcher') -eq '1') 'Portable unknown version disabled Audio Switcher blindly'
    }
    Write-Output 'MPC-HC compatibility: version detection, 2.8.6+ native switcher preservation/upgrade re-enable, <2.8.6 disable/restore, unknown-version safety, Unicode preservation and user-choice protection passed.'
} finally {
    # A dedicated single registry leaf created by this test; never a user profile.
    if (Test-Path -LiteralPath $key) { Remove-Item -LiteralPath $key }
}
