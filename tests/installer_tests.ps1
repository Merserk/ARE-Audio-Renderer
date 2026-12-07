param([Parameter(Mandatory)][string]$PackageDirectory, [Parameter(Mandatory)][string]$TestDirectory)
$ErrorActionPreference = 'Stop'
$package = (Resolve-Path -LiteralPath $PackageDirectory).ProviderPath
. (Join-Path $package 'Install-Support.ps1')
$architecture = Get-AreArchitecture (Join-Path $package 'ARE-Audio-Renderer.dll')
$version = (Get-Item -LiteralPath (Join-Path $package 'ARE-Audio-Renderer.dll')).VersionInfo.ProductVersion
$originalLocalAppData = $env:LOCALAPPDATA
$runKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$runName = "ARE Audio Renderer MPC-HC $architecture"
$settingsKey = "HKCU:\Software\ASIO Render Engine\$architecture"
$previousStartup = $null
$previousTask = $null
$previousHelpers = @()
$previousMpcIntegration = $null
$hadPreviousMpcIntegration = $false
$scheduler = New-Object -ComObject Schedule.Service
$scheduler.Connect()
$taskFolder = $scheduler.GetFolder('\')
$taskName = Get-AreIntegrationTaskName $architecture
function Integration-Task {
    try { return $taskFolder.GetTask($taskName) }
    catch { if ($_.Exception.HResult -ne -2147024894) { throw }; return $null }
}
function Register-LegacyTask([string]$HelperPath) {
    $task = $scheduler.NewTask(0)
    $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
    $task.Principal.UserId = $sid
    $task.Principal.LogonType = 3
    $task.Principal.RunLevel = 0
    $task.Settings.ExecutionTimeLimit = 'PT0S'
    $retry = $task.Triggers.Create(1)
    $retry.StartBoundary = (Get-Date).AddMinutes(10).ToString('yyyy-MM-ddTHH:mm:ss')
    $retry.Repetition.Interval = 'PT1M'
    $action = $task.Actions.Create(0)
    $action.Path = $HelperPath
    $action.Arguments = '--mpc-integration'
    $action.WorkingDirectory = Split-Path -Parent $HelperPath
    $taskFolder.RegisterTaskDefinition($taskName, $task, 6, $sid, $null, 3) | Out-Null
}
$view = if ($architecture -eq 'x64') { [Microsoft.Win32.RegistryView]::Registry64 } else { [Microsoft.Win32.RegistryView]::Registry32 }
function Registered-Dll {
    $base = [Microsoft.Win32.RegistryKey]::OpenBaseKey([Microsoft.Win32.RegistryHive]::CurrentUser, $view)
    try {
        $key = $base.OpenSubKey('Software\Classes\CLSID\{8A793BA1-CF7E-4F24-939F-288D13CA5787}\InprocServer32')
        if (!$key) { return '' }
        try { return [string]$key.GetValue('') } finally { $key.Dispose() }
    } finally { $base.Dispose() }
}
function MpcIntegration-Value {
    if (!(Test-Path -LiteralPath $settingsKey)) { return $null }
    $item = Get-ItemProperty -LiteralPath $settingsKey -Name 'MpcIntegration' -ErrorAction SilentlyContinue
    if ($null -eq $item) { return $null }
    return $item.MpcIntegration
}
function Require([bool]$Value, [string]$Reason) { if (!$Value) { throw $Reason } }
function Run-Wrapper([string]$File, [string]$Arguments = '') {
    if ((Split-Path -Leaf $File) -eq 'Install.cmd') { $Arguments += ' -NoMpcConfiguration' }
    $start = [Diagnostics.ProcessStartInfo]::new()
    $start.FileName = $env:ComSpec
    $start.Arguments = '/d /s /c ""' + $File + '" ' + $Arguments + '"'
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardInput = $true
    $start.RedirectStandardOutput = $true
    $start.RedirectStandardError = $true
    $process = [Diagnostics.Process]::Start($start)
    try {
        $process.StandardInput.WriteLine()
        $stdout = $process.StandardOutput.ReadToEndAsync()
        $stderr = $process.StandardError.ReadToEndAsync()
        Require ($process.WaitForExit(25000)) ('Wrapper did not finish: ' + $File)
        $output = $stdout.Result + $stderr.Result
        Require ($process.ExitCode -eq 0) ($File + ' returned ' + $process.ExitCode + ': ' + $output)
    } finally { $process.Dispose() }
}
$previousDll = ''
$snapshotTaken = $false
$mutex = [Threading.Mutex]::new($false, "Local\AREAudioRenderer.Validation.$architecture")
$locked = $false
$streams = @()
try {
    $locked = $mutex.WaitOne(30000)
    Require $locked 'Another renderer validation is still running.'
    $previousDll = Registered-Dll
    $previousStartup = (Get-ItemProperty -LiteralPath $runKey -Name $runName -ErrorAction SilentlyContinue).$runName
    $previousMpcIntegration = MpcIntegration-Value
    $hadPreviousMpcIntegration = $null -ne $previousMpcIntegration
    $task = Integration-Task
    if ($task) { $previousTask = $task.Xml }
    if ($previousDll) {
        $previousHelper = Join-Path (Split-Path -Parent $previousDll) 'ARE-Audio-Renderer-Settings.exe'
        $previousHelpers = @(Get-CimInstance Win32_Process -Filter "Name = 'ARE-Audio-Renderer-Settings.exe'" | Where-Object {
            $_.ExecutablePath -eq $previousHelper -and $_.CommandLine -match '--mpc-integration'
        })
    }
    $snapshotTaken = $true
    Remove-AreIntegrationTask $architecture
    Stop-AreIntegration $architecture
    $testRoot = Join-Path ([IO.Path]::GetFullPath($TestDirectory)) ($architecture + '-' + [guid]::NewGuid().ToString('N'))
    New-Item -ItemType Directory -Path $testRoot -Force | Out-Null
    $env:LOCALAPPDATA = Join-Path $testRoot 'LocalAppData'
    $install = Join-Path $package 'Install.cmd'
    Run-Wrapper $install '-NoSettings -NoMpcIntegration'
    Require (!(Integration-Task)) '-NoMpcIntegration left a recovery task.'
    Require (!((Get-ItemProperty -LiteralPath $runKey -Name $runName -ErrorAction SilentlyContinue).$runName)) '-NoMpcIntegration left a startup entry.'
    Require ($null -eq (MpcIntegration-Value)) '-NoMpcIntegration left a legacy MpcIntegration value.'
    $originalTarget = Registered-Dll
    Require ((Split-Path -Parent $originalTarget) -eq (Join-Path $env:LOCALAPPDATA "ARE Audio Renderer\$architecture\$version")) 'Clean install used an unexpected path.'
    $originalHash = Get-AreFileHash $originalTarget
    $streams += [IO.File]::Open($originalTarget, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    Run-Wrapper $install '-NoSettings -NoMpcIntegration'
    Require ((Registered-Dll) -eq $originalTarget) 'Identical reinstall did not reuse its loaded DLL.'
    Run-Wrapper (Join-Path $package 'Uninstall.bat')
    Require (!(Registered-Dll)) 'Uninstall left COM registration.'
    Require ($null -eq (MpcIntegration-Value)) 'Uninstall left MpcIntegration preference.'
    Run-Wrapper $install '-NoSettings -NoMpcIntegration'
    Require ((Registered-Dll) -eq $originalTarget) 'Uninstall/reinstall failed while the old DLL was locked.'
    Write-Output "${architecture}: identical DLL lock and uninstall/reinstall passed."

    # A harmless PE overlay gives another valid binary with the same version.
    $variant = Join-Path $testRoot 'variant-package'
    Copy-Item -LiteralPath $package -Destination $variant -Recurse
    $variantDll = Join-Path $variant 'ARE-Audio-Renderer.dll'
    $append = [IO.File]::Open($variantDll, [IO.FileMode]::Append)
    try { $marker = [Text.Encoding]::ASCII.GetBytes('ARE same-version installer regression'); $append.Write($marker, 0, $marker.Length) }
    finally { $append.Dispose() }
    Run-Wrapper (Join-Path $variant 'Install.cmd') '-NoSettings -NoMpcIntegration'
    $variantTarget = Registered-Dll
    Require ($variantTarget -ne $originalTarget -and (Split-Path -Leaf (Split-Path -Parent $variantTarget)) -like 'build-*') 'Changed same-version binary did not get another payload directory.'
    Require ((Get-AreFileHash $originalTarget) -eq $originalHash) 'Changed install overwrote the locked original binary.'
    Require (Test-AreSameFile $variantDll $variantTarget) 'Changed payload was not installed correctly.'
    $streams += [IO.File]::Open($variantTarget, [IO.FileMode]::Open, [IO.FileAccess]::Read, [IO.FileShare]::Read)
    Run-Wrapper (Join-Path $variant 'Install.cmd') '-NoSettings -NoMpcIntegration'
    Require ((Registered-Dll) -eq $variantTarget) 'Repeated changed-payload install did not reuse identical files.'
    Write-Output "${architecture}: changed same-version binary with the old DLL locked passed."

    # Simulate an upgrade from 0.3.3-0.3.6: legacy Run startup entry, scheduled
    # task, and MpcIntegration registry value must all be removed, and no
    # background settings process may run after install.
    $legacyHelper = Join-Path (Split-Path -Parent $originalTarget) 'ARE-Audio-Renderer-Settings.exe'
    if (!(Test-Path -LiteralPath $runKey)) { New-Item -Path $runKey -Force | Out-Null }
    New-ItemProperty -LiteralPath $runKey -Name $runName -Value ('"' + $legacyHelper + '" --mpc-integration') -PropertyType String -Force | Out-Null
    if (!(Test-Path -LiteralPath $settingsKey)) { New-Item -Path $settingsKey -Force | Out-Null }
    New-ItemProperty -LiteralPath $settingsKey -Name 'MpcIntegration' -Value 1 -PropertyType DWord -Force | Out-Null
    Register-LegacyTask $legacyHelper
    Require ([bool](Integration-Task)) 'Failed to stage legacy scheduled task.'

    Run-Wrapper $install '-NoSettings'
    $helperRoot = (Split-Path -Parent (Registered-Dll)) + '\'
    $helpers = @(Get-CimInstance Win32_Process -Filter "Name = 'ARE-Audio-Renderer-Settings.exe'" | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($helperRoot, [StringComparison]::OrdinalIgnoreCase) })
    Require ($helpers.Count -eq 0) 'Install left a background ARE-Audio-Renderer-Settings.exe process running.'
    Require (!(Integration-Task)) 'Upgrade install did not remove legacy recovery task.'
    Require (!((Get-ItemProperty -LiteralPath $runKey -Name $runName -ErrorAction SilentlyContinue).$runName)) 'Upgrade install did not remove legacy startup entry.'
    Require ($null -eq (MpcIntegration-Value)) 'Upgrade install did not remove legacy MpcIntegration value.'
    Write-Output "${architecture}: upgrade cleanup removed legacy startup/task/preference and launched zero background helpers."

    Run-Wrapper (Join-Path (Split-Path -Parent (Registered-Dll)) 'Uninstall.bat')
    Require (!(Registered-Dll)) 'Installed-folder uninstall left COM registration.'
    Require (!((Get-ItemProperty -LiteralPath $runKey -Name $runName -ErrorAction SilentlyContinue).$runName)) 'Uninstall left a startup entry.'
    Require (!(Integration-Task)) 'Uninstall left a recovery task.'
    Require ($null -eq (MpcIntegration-Value)) 'Uninstall left MpcIntegration preference.'
    $helpers = @(Get-CimInstance Win32_Process -Filter "Name = 'ARE-Audio-Renderer-Settings.exe'" | Where-Object { $_.ExecutablePath -and $_.ExecutablePath.StartsWith($helperRoot, [StringComparison]::OrdinalIgnoreCase) })
    Require ($helpers.Count -eq 0) 'Uninstall left a settings process running.'
    Run-Wrapper $install '-NoSettings -NoMpcIntegration'
    Require (Test-AreSameFile (Join-Path $package 'ARE-Audio-Renderer.dll') (Registered-Dll)) 'Final reinstall failed.'
    Write-Output "${architecture}: CMD flag forwarding, legacy cleanup, zero background process and installed-folder uninstall passed."
} finally {
    foreach ($stream in $streams) { $stream.Dispose() }
    if ($env:LOCALAPPDATA -ne $originalLocalAppData) {
        Remove-AreIntegrationTask $architecture
        Stop-AreIntegration $architecture
        Remove-AreIntegrationStartup $architecture
        & (Join-Path $package 'ARE-Audio-Renderer-Control.exe') --uninstall (Join-Path $package 'ARE-Audio-Renderer.dll') | Out-Null
    }
    $env:LOCALAPPDATA = $originalLocalAppData
    if ($previousDll) {
        & (Join-Path (Split-Path -Parent $previousDll) 'ARE-Audio-Renderer-Control.exe') --install $previousDll | Out-Null
        Require ($LASTEXITCODE -eq 0) 'Could not restore previous renderer registration.'
    }
    if ($snapshotTaken) {
        if ($previousTask) {
            $sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
            $taskFolder.RegisterTask($taskName, $previousTask, 6, $sid, $null, 3) | Out-Null
        }
        if ($previousStartup) { New-ItemProperty -LiteralPath $runKey -Name $runName -Value $previousStartup -PropertyType String -Force | Out-Null }
        else { Remove-ItemProperty -LiteralPath $runKey -Name $runName -ErrorAction SilentlyContinue }
        if ($hadPreviousMpcIntegration) {
            if (!(Test-Path -LiteralPath $settingsKey)) { New-Item -Path $settingsKey -Force | Out-Null }
            New-ItemProperty -LiteralPath $settingsKey -Name 'MpcIntegration' -Value ([int]$previousMpcIntegration) -PropertyType DWord -Force | Out-Null
        } else { Remove-AreMpcIntegrationPreference $architecture }
        foreach ($item in $previousHelpers) {
            Start-Process -FilePath $item.ExecutablePath -ArgumentList '--mpc-integration' -WindowStyle Hidden | Out-Null
        }
    }
    if ($locked) { $mutex.ReleaseMutex() }
    $mutex.Dispose()
}
