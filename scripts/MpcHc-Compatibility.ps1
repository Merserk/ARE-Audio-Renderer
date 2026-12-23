# MPC-HC 2.8.6+ natively supports ARE Audio Renderer in its internal Audio
# Switcher. Older MPC-HC versions reject unconnected third-party renderers in
# the switcher and require disabling it. Never alter the player binary.
$script:AreMpcMoniker = '@device:sw:{E0F158E1-CB04-11D0-BD4E-00A0C911CE86}\{8A793BA1-CF7E-4F24-939F-288D13CA5787}'
$script:AreMpcNativeSwitcherMinVersion = [version]'2.8.6.0'

function Get-AreMpcVersion([string]$ExePath) {
    if (!$ExePath -or !(Test-Path -LiteralPath $ExePath -PathType Leaf)) { return $null }
    try {
        $info = (Get-Item -LiteralPath $ExePath).VersionInfo
        if ($info.FileMajorPart -gt 0 -or $info.FileMinorPart -gt 0 -or $info.FileBuildPart -gt 0) {
            return [version]::new($info.FileMajorPart, $info.FileMinorPart, $info.FileBuildPart, [Math]::Max(0, $info.FilePrivatePart))
        }
        foreach ($raw in @($info.FileVersion, $info.ProductVersion)) {
            if ($raw -and $raw -match '^\s*(\d+)\.(\d+)\.(\d+)(?:\.(\d+))?') {
                $rev = if ($Matches[4]) { [int]$Matches[4] } else { 0 }
                return [version]::new([int]$Matches[1], [int]$Matches[2], [int]$Matches[3], $rev)
            }
        }
    } catch { }
    return $null
}

function Read-AreIni([string]$Path) {
    $bytes = [IO.File]::ReadAllBytes($Path)
    $encoding = [Text.UTF8Encoding]::new($false)
    $offset = 0
    if ($bytes.Length -ge 2 -and $bytes[0] -eq 255 -and $bytes[1] -eq 254) { $encoding = [Text.Encoding]::Unicode; $offset = 2 }
    elseif ($bytes.Length -ge 2 -and $bytes[0] -eq 254 -and $bytes[1] -eq 255) { $encoding = [Text.Encoding]::BigEndianUnicode; $offset = 2 }
    elseif ($bytes.Length -ge 3 -and $bytes[0] -eq 239 -and $bytes[1] -eq 187 -and $bytes[2] -eq 191) { $encoding = [Text.UTF8Encoding]::new($true); $offset = 3 }
    [pscustomobject]@{ Text = $encoding.GetString($bytes, $offset, $bytes.Length - $offset); Encoding = $encoding }
}
function Get-AreIniSetting([string]$Text, [string]$Name) {
    $section = [regex]::Match($Text, '(?ms)^\[Settings\][ \t]*\r?\n(?<body>.*?)(?=^\[|\z)')
    if (!$section.Success) { return $null }
    $entry = [regex]::Match($section.Groups['body'].Value, '(?m)^[ \t]*' + [regex]::Escape($Name) + '[ \t]*=(?<value>[^\r\n]*)')
    if ($entry.Success) { return $entry.Groups['value'].Value }
    return $null
}
function Set-AreIniSetting([string]$Text, [string]$Name, $Value) {
    $newline = if ($Text.Contains("`r`n")) { "`r`n" } else { "`n" }
    $section = [regex]::Match($Text, '(?ms)^\[Settings\][ \t]*\r?\n(?<body>.*?)(?=^\[|\z)')
    if (!$section.Success) {
        if ($null -eq $Value) { return $Text }
        return $Text.TrimEnd("`r", "`n") + $newline + '[Settings]' + $newline + $Name + '=' + $Value + $newline
    }
    $body = $section.Groups['body'].Value
    $pattern = '(?m)^[ \t]*' + [regex]::Escape($Name) + '[ \t]*=[^\r\n]*(?:\r?\n|$)'
    $entry = [regex]::Match($body, $pattern)
    $replacement = if ($null -eq $Value) { '' } else { $Name + '=' + $Value + $newline }
    if ($entry.Success) { $body = $body.Remove($entry.Index,$entry.Length).Insert($entry.Index,$replacement) }
    elseif ($null -ne $Value) { $body = $body.TrimEnd("`r", "`n") + $newline + $replacement }
    $group = $section.Groups['body']
    return $Text.Remove($group.Index,$group.Length).Insert($group.Index,$body)
}

function Get-AreMpcExecutables([string]$MpcHcPath = '', [string]$Architecture = '') {
    $candidates = New-Object System.Collections.Generic.List[string]
    $addCandidate = {
        param([string]$Candidate)
        if (!$Candidate) { return }
        $trimmed = $Candidate.Trim().Trim('"')
        if (!$trimmed) { return }
        if (Test-Path -LiteralPath $trimmed -PathType Container) {
            $names = if ($Architecture -eq 'x86') { @('mpc-hc.exe', 'mpc-hc64.exe') } else { @('mpc-hc64.exe', 'mpc-hc.exe') }
            foreach ($n in $names) { $candidates.Add((Join-Path $trimmed $n)) }
        } else {
            $candidates.Add($trimmed)
        }
    }
    & $addCandidate $MpcHcPath

    $x64Paths = New-Object System.Collections.Generic.List[string]
    $x86Paths = New-Object System.Collections.Generic.List[string]
    if ($env:ProgramW6432) { $x64Paths.Add((Join-Path $env:ProgramW6432 'MPC-HC\mpc-hc64.exe')) }
    if ($env:ProgramFiles) {
        $x64Paths.Add((Join-Path $env:ProgramFiles 'MPC-HC\mpc-hc64.exe'))
        $x86Paths.Add((Join-Path $env:ProgramFiles 'MPC-HC\mpc-hc.exe'))
    }
    if (${env:ProgramFiles(x86)}) { $x86Paths.Add((Join-Path ${env:ProgramFiles(x86)} 'MPC-HC\mpc-hc.exe')) }

    foreach ($regPath in @('HKCU:\Software\MPC-HC\MPC-HC', 'HKLM:\Software\MPC-HC\MPC-HC', 'HKLM:\Software\WOW6432Node\MPC-HC\MPC-HC')) {
        if (Test-Path -LiteralPath $regPath) {
            $exeVal = (Get-Item -LiteralPath $regPath).GetValue('ExePath', $null)
            if ($exeVal) {
                if ([IO.Path]::GetFileName($exeVal) -ieq 'mpc-hc.exe') { $x86Paths.Add($exeVal) }
                else { $x64Paths.Add($exeVal) }
            }
        }
    }
    foreach ($hive in @('HKCU:', 'HKLM:')) {
        foreach ($entry in @(
            @{ Key = "$hive\Software\Microsoft\Windows\CurrentVersion\App Paths\mpc-hc64.exe"; List = $x64Paths },
            @{ Key = "$hive\Software\Microsoft\Windows\CurrentVersion\App Paths\mpc-hc.exe"; List = $x86Paths }
        )) {
            if (Test-Path -LiteralPath $entry.Key) {
                $val = (Get-Item -LiteralPath $entry.Key).GetValue('')
                if ($val) { $entry.List.Add($val) }
            }
        }
    }

    $ordered = if ($Architecture -eq 'x86') { @($x86Paths) + @($x64Paths) } else { @($x64Paths) + @($x86Paths) }
    foreach ($p in $ordered) { & $addCandidate $p }
    foreach ($procPath in @(Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('mpc-hc.exe','mpc-hc64.exe') } | Select-Object -ExpandProperty ExecutablePath)) {
        & $addCandidate $procPath
    }

    $seen = @{}
    foreach ($candidate in $candidates) {
        if (!(Test-Path -LiteralPath $candidate -PathType Leaf)) { continue }
        $full = [IO.Path]::GetFullPath($candidate)
        $key = $full.ToLowerInvariant()
        if ($seen.ContainsKey($key)) { continue }
        $seen[$key] = $true
        $full
    }
}

function Get-AreMpcProfiles([string]$MpcHcPath = '', [string]$Architecture = '') {
    $exes = @(Get-AreMpcExecutables -MpcHcPath $MpcHcPath -Architecture $Architecture)
    $seenIni = @{}
    $nonPortableExes = New-Object System.Collections.Generic.List[string]
    foreach ($exe in $exes) {
        $hasIni = $false
        $ver = Get-AreMpcVersion $exe
        foreach ($ini in @([IO.Path]::ChangeExtension($exe, '.ini'), (Join-Path (Split-Path -Parent $exe) 'mpc-hc.ini')) | Select-Object -Unique) {
            if (Test-Path -LiteralPath $ini -PathType Leaf) {
                $hasIni = $true
                $fullIni = [IO.Path]::GetFullPath($ini)
                $iniKey = $fullIni.ToLowerInvariant()
                if (!$seenIni.ContainsKey($iniKey)) {
                    $seenIni[$iniKey] = $true
                    [pscustomobject]@{ Type = 'ini'; Path = $fullIni; ExePath = $exe; MpcVersion = $ver }
                }
            }
        }
        if (!$hasIni) { $nonPortableExes.Add($exe) }
    }
    $registry = 'HKCU:\Software\MPC-HC\MPC-HC\Settings'
    if (Test-Path -LiteralPath $registry) {
        $registryExe = $null
        $preferredName = if ($Architecture -eq 'x86') { 'mpc-hc.exe' } elseif ($Architecture -eq 'x64') { 'mpc-hc64.exe' } else { '' }
        if ($preferredName) {
            $registryExe = @($nonPortableExes | Where-Object { [IO.Path]::GetFileName($_) -ieq $preferredName } | Select-Object -First 1)[0]
        }
        if (!$registryExe -and $nonPortableExes.Count -gt 0) {
            $registryExe = $nonPortableExes[0]
        }
        $regVersion = if ($registryExe) { Get-AreMpcVersion $registryExe } else { $null }
        [pscustomobject]@{ Type = 'registry'; Path = $registry; ExePath = $registryExe; MpcVersion = $regVersion }
    }
}

function Resolve-AreProfileVersion($Profile) {
    if ($Profile.PSObject.Properties['MpcVersion'] -and $null -ne $Profile.MpcVersion) {
        if ($Profile.MpcVersion -is [version]) { return $Profile.MpcVersion }
        try { return [version]$Profile.MpcVersion } catch { }
    }
    if ($Profile.PSObject.Properties['ExePath'] -and $Profile.ExePath) {
        return Get-AreMpcVersion ([string]$Profile.ExePath)
    }
    return $null
}

function Set-AreMpcCompatibility([string]$MpcHcPath = '', $Profiles = $null, [string]$BackupPath = '', [string]$Architecture = '') {
    if ($null -eq $Profiles) {
        Assert-AreMpcClosed
        $Profiles = @(Get-AreMpcProfiles -MpcHcPath $MpcHcPath -Architecture $Architecture)
    }
    if (!$BackupPath) { $BackupPath = Join-Path $env:LOCALAPPDATA 'ARE Audio Renderer\MPC-HC-settings-backup.json' }
    $backup = @()
    if (Test-Path -LiteralPath $BackupPath) {
        $backup = @((Get-Content -LiteralPath $BackupPath -Raw | ConvertFrom-Json).Profiles | Where-Object { $null -ne $_ })
    }
    $backupChanged = $false
    foreach ($profile in @($Profiles | Sort-Object Type, Path -Unique)) {
        if ($profile.Type -eq 'registry') {
            $key = Get-Item -LiteralPath $profile.Path
            $renderer = $key.GetValue('AudioRendererType', $null)
            $switcher = $key.GetValue('EnableAudioSwitcher', $null)
        } else {
            $ini = Read-AreIni $profile.Path
            $renderer = Get-AreIniSetting $ini.Text 'AudioRendererType'
            $switcher = Get-AreIniSetting $ini.Text 'EnableAudioSwitcher'
        }

        $backupEntry = $null
        $hadExistingBackup = $false
        foreach ($entry in $backup) {
            if ($entry.Type -eq $profile.Type -and [string]::Equals([string]$entry.Path, [string]$profile.Path, [StringComparison]::OrdinalIgnoreCase)) {
                $backupEntry = $entry
                $hadExistingBackup = $true
                break
            }
        }
        if (!$hadExistingBackup) {
            $backupEntry = [pscustomobject]@{
                Type = $profile.Type
                Path = $profile.Path
                Renderer = $renderer
                Switcher = $switcher
                SwitcherDisabledByAre = $false
            }
            $backup += $backupEntry
            $backupChanged = $true
        }
        # Legacy backups from ARE <= 0.3.7 omitted SwitcherDisabledByAre and always disabled it.
        $wasDisabledByAre = $hadExistingBackup -and (
            (!$backupEntry.PSObject.Properties['SwitcherDisabledByAre']) -or [bool]$backupEntry.SwitcherDisabledByAre
        )
        $setDisabledFlag = {
            param([bool]$Flag)
            if ($backupEntry.PSObject.Properties['SwitcherDisabledByAre']) {
                if ([bool]$backupEntry.SwitcherDisabledByAre -ne $Flag) {
                    $backupEntry.SwitcherDisabledByAre = $Flag
                    $script:backupEntryDirty = $true
                }
            } else {
                $backupEntry | Add-Member -NotePropertyName 'SwitcherDisabledByAre' -NotePropertyValue $Flag -Force
                $script:backupEntryDirty = $true
            }
        }
        $script:backupEntryDirty = $false

        $mpcVersion = Resolve-AreProfileVersion $profile
        $verLabel = if ($null -ne $mpcVersion) { "$($mpcVersion.Major).$($mpcVersion.Minor).$($mpcVersion.Build)" } else { '' }
        $isCurrentlyDisabled = ($profile.Type -eq 'registry' -and $switcher -eq 0) -or ($profile.Type -ne 'registry' -and $switcher -eq '0')
        $originallyEnabled = ($null -eq $backupEntry.Switcher) -or ($backupEntry.Switcher -ne 0 -and $backupEntry.Switcher -ne '0')

        if ($null -ne $mpcVersion -and $mpcVersion -ge $script:AreMpcNativeSwitcherMinVersion) {
            # MPC-HC 2.8.6+ natively supports ARE Audio Renderer with Audio Switcher enabled.
            $reenabled = $false
            if ($profile.Type -eq 'registry') {
                New-ItemProperty -LiteralPath $profile.Path -Name AudioRendererType -Value $script:AreMpcMoniker -PropertyType String -Force | Out-Null
                if ($isCurrentlyDisabled -and $wasDisabledByAre -and $originallyEnabled) {
                    if ($null -eq $backupEntry.Switcher) { Remove-ItemProperty -LiteralPath $profile.Path -Name EnableAudioSwitcher -ErrorAction SilentlyContinue }
                    else { New-ItemProperty -LiteralPath $profile.Path -Name EnableAudioSwitcher -Value ([int]$backupEntry.Switcher) -PropertyType DWord -Force | Out-Null }
                    $reenabled = $true
                }
            } else {
                $text = Set-AreIniSetting $ini.Text 'AudioRendererType' $script:AreMpcMoniker
                if ($isCurrentlyDisabled -and $wasDisabledByAre -and $originallyEnabled) {
                    $text = Set-AreIniSetting $text 'EnableAudioSwitcher' $backupEntry.Switcher
                    $reenabled = $true
                }
                [IO.File]::WriteAllText($profile.Path, $text, $ini.Encoding)
            }
            & $setDisabledFlag $false
            if ($reenabled) {
                Write-Host "MPC-HC $verLabel configured for ARE Audio Renderer: $($profile.Path). Re-enabled internal Audio Switcher (natively supported in MPC-HC 2.8.6+)."
            } elseif ($isCurrentlyDisabled) {
                Write-Host "MPC-HC $verLabel configured for ARE Audio Renderer: $($profile.Path). Internal Audio Switcher is currently disabled in this profile; MPC-HC 2.8.6+ supports ARE natively with it enabled (Options -> Internal Filters -> Audio Switcher)."
            } else {
                Write-Host "MPC-HC $verLabel configured for ARE Audio Renderer: $($profile.Path). Internal Audio Switcher kept enabled (natively supported in MPC-HC 2.8.6+)."
            }
        } elseif ($null -ne $mpcVersion) {
            # MPC-HC older than 2.8.6: disable internal Audio Switcher to avoid Windows audio fallback.
            if ($profile.Type -eq 'registry') {
                New-ItemProperty -LiteralPath $profile.Path -Name AudioRendererType -Value $script:AreMpcMoniker -PropertyType String -Force | Out-Null
                New-ItemProperty -LiteralPath $profile.Path -Name EnableAudioSwitcher -Value 0 -PropertyType DWord -Force | Out-Null
            } else {
                $text = Set-AreIniSetting $ini.Text 'AudioRendererType' $script:AreMpcMoniker
                $text = Set-AreIniSetting $text 'EnableAudioSwitcher' '0'
                [IO.File]::WriteAllText($profile.Path, $text, $ini.Encoding)
            }
            & $setDisabledFlag $true
            Write-Host "MPC-HC $verLabel configured for direct ASIO playback: $($profile.Path). Internal Audio Switcher disabled for MPC-HC < 2.8.6 (MPC-HC 2.8.6+ supports ARE natively with Audio Switcher enabled)."
        } else {
            # Version could not be detected: do not disable Audio Switcher blindly.
            if ($profile.Type -eq 'registry') {
                New-ItemProperty -LiteralPath $profile.Path -Name AudioRendererType -Value $script:AreMpcMoniker -PropertyType String -Force | Out-Null
            } else {
                $text = Set-AreIniSetting $ini.Text 'AudioRendererType' $script:AreMpcMoniker
                [IO.File]::WriteAllText($profile.Path, $text, $ini.Encoding)
            }
            if (!$hadExistingBackup) { & $setDisabledFlag $false }
            Write-Host "MPC-HC configured for ARE Audio Renderer: $($profile.Path). MPC-HC version could not be detected, so internal Audio Switcher was left unchanged. If using MPC-HC older than 2.8.6, disable Options -> Internal Filters -> Audio Switcher -> Enable built-in audio switcher filter (or upgrade to MPC-HC 2.8.6+)."
        }

        if ($script:backupEntryDirty) { $backupChanged = $true }
    }
    if ($backupChanged) {
        New-Item -ItemType Directory -Path (Split-Path -Parent $BackupPath) -Force | Out-Null
        [IO.File]::WriteAllText($BackupPath, (@{ Profiles = @($backup) } | ConvertTo-Json -Depth 4), [Text.UTF8Encoding]::new($false))
    }
}
function Assert-AreMpcClosed([string]$Action = 'installing') {
    $players = @(Get-CimInstance Win32_Process | Where-Object { $_.Name -in @('mpc-hc.exe','mpc-hc64.exe') })
    if ($players.Count) { throw "Close MPC-HC before $Action, so it cannot overwrite the ASIO connection settings on exit." }
}
function Restore-AreMpcCompatibility([string]$BackupPath = '') {
    if (!$BackupPath) { $BackupPath = Join-Path $env:LOCALAPPDATA 'ARE Audio Renderer\MPC-HC-settings-backup.json' }
    if (!(Test-Path -LiteralPath $BackupPath)) { return }
    $backup = Get-Content -LiteralPath $BackupPath -Raw | ConvertFrom-Json
    foreach ($profile in $backup.Profiles) {
        if (!(Test-Path -LiteralPath $profile.Path)) { continue }
        $disabledByAre = (!$profile.PSObject.Properties['SwitcherDisabledByAre']) -or [bool]$profile.SwitcherDisabledByAre
        if ($profile.Type -eq 'registry') {
            $current = Get-Item -LiteralPath $profile.Path
            if ($current.GetValue('AudioRendererType') -ne $script:AreMpcMoniker) { continue }
            $renderer = if ($profile.Renderer -eq $script:AreMpcMoniker) { '' } else { $profile.Renderer }
            if ($null -eq $renderer) { Remove-ItemProperty -LiteralPath $profile.Path -Name AudioRendererType -ErrorAction SilentlyContinue }
            else { New-ItemProperty -LiteralPath $profile.Path -Name AudioRendererType -Value $renderer -PropertyType String -Force | Out-Null }
            if ($disabledByAre -and $current.GetValue('EnableAudioSwitcher') -eq 0) {
                if ($null -eq $profile.Switcher) { Remove-ItemProperty -LiteralPath $profile.Path -Name EnableAudioSwitcher -ErrorAction SilentlyContinue }
                else { New-ItemProperty -LiteralPath $profile.Path -Name EnableAudioSwitcher -Value ([int]$profile.Switcher) -PropertyType DWord -Force | Out-Null }
            }
        } else {
            $ini = Read-AreIni $profile.Path
            if ((Get-AreIniSetting $ini.Text 'AudioRendererType') -ne $script:AreMpcMoniker) { continue }
            $renderer = if ($profile.Renderer -eq $script:AreMpcMoniker) { '' } else { $profile.Renderer }
            $text = Set-AreIniSetting $ini.Text 'AudioRendererType' $renderer
            if ($disabledByAre -and (Get-AreIniSetting $ini.Text 'EnableAudioSwitcher') -eq '0') { $text = Set-AreIniSetting $text 'EnableAudioSwitcher' $profile.Switcher }
            [IO.File]::WriteAllText($profile.Path,$text,$ini.Encoding)
        }
    }
    [IO.File]::WriteAllText($BackupPath,(@{ Profiles = @() } | ConvertTo-Json),[Text.UTF8Encoding]::new($false))
}
