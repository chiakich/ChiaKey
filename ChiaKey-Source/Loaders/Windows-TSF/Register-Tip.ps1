[CmdletBinding()]
param(
    [Parameter(Mandatory = $true)]
    [ValidateScript({ Test-Path -LiteralPath $_ -PathType Leaf })]
    [string] $DllPath,

    [switch] $Unregister
)

# Keep this file ASCII: Windows PowerShell 5 reads BOM-less UTF-8 as ANSI.
$ErrorActionPreference = 'Stop'
$resolvedDll = (Resolve-Path -LiteralPath $DllPath).Path

function Test-Administrator {
    $identity = [Security.Principal.WindowsIdentity]::GetCurrent()
    $principal = New-Object Security.Principal.WindowsPrincipal($identity)
    return $principal.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)
}

if (-not (Test-Administrator)) {
    $arguments = '-NoProfile -ExecutionPolicy Bypass -File "{0}" -DllPath "{1}"' `
        -f $PSCommandPath, $resolvedDll
    if ($Unregister) { $arguments += ' -Unregister' }
    $process = Start-Process -FilePath 'powershell.exe' -ArgumentList $arguments `
        -Verb RunAs -Wait -PassThru
    exit $process.ExitCode
}

if (-not $Unregister) {
    # AppContainer hosts (Start/Search, Store apps) must be able to read both
    $icacls = Join-Path ([Environment]::SystemDirectory) 'icacls.exe'
    $moduleDirectory = Split-Path -Parent $resolvedDll
    if (Test-Path -LiteralPath $resolvedDll -PathType Leaf) {
        & $icacls $resolvedDll /grant '*S-1-15-2-1:(RX)' /q | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "icacls failed for $resolvedDll" }
    }
    # the bundled lexicon package, inherited by its files
    # the x86 DLL lives in a subfolder and reads the package beside its parent
    $package = Join-Path $moduleDirectory 'LexiconV2'
    if (-not (Test-Path -LiteralPath $package -PathType Container)) {
        $package = Join-Path (Split-Path -Parent $moduleDirectory) 'LexiconV2'
    }
    if (Test-Path -LiteralPath $package -PathType Container) {
        & $icacls $package /grant '*S-1-15-2-1:(OI)(CI)(RX)' /T /q | Out-Null
        if ($LASTEXITCODE -ne 0) { throw "icacls failed for $package" }
    }
}

# no unregister before an upgrade: it raises a Simplified Chinese dictionary notice
$image = [IO.File]::ReadAllBytes($resolvedDll)
$peOffset = [BitConverter]::ToInt32($image, 0x3c)
$machine = [BitConverter]::ToUInt16($image, $peOffset + 4)
if ($machine -eq 0x8664) {
    $view = [Microsoft.Win32.RegistryView]::Registry64
    $systemFolder = if ([Environment]::Is64BitProcess) { 'System32' } else { 'Sysnative' }
} elseif ($machine -eq 0x14c) {
    $view = [Microsoft.Win32.RegistryView]::Registry32
    $systemFolder = if ([Environment]::Is64BitOperatingSystem) { 'SysWOW64' } else { 'System32' }
} else {
    throw 'Only x86 and x64 TIP DLLs are supported.'
}
$regsvr32 = Join-Path $env:SystemRoot ($systemFolder + '\regsvr32.exe')
$argumentString = '/s '
if ($Unregister) { $argumentString += '/u ' }
$argumentString += '"{0}"' -f $resolvedDll
$registration = Start-Process -FilePath $regsvr32 -ArgumentList $argumentString `
    -WindowStyle Hidden -Wait -PassThru
if ($registration.ExitCode -ne 0) {
    throw "regsvr32 failed with exit code $($registration.ExitCode)."
}

# Publish after registration succeeds. Use complete, separate build directories
# for updates: rebuilding a DLL in place still requires releasing that file.
$machineRegistry = [Microsoft.Win32.RegistryKey]::OpenBaseKey(
    [Microsoft.Win32.RegistryHive]::LocalMachine, $view)
try {
    $backendKey = $machineRegistry.CreateSubKey('Software\ChiaKey\Tsf')
    try {
        if ($Unregister) {
            if ($backendKey.GetValue('BackendPathV1') -eq $resolvedDll) {
                $backendKey.DeleteValue('BackendPathV1', $false)
            }
        } else {
            $backendKey.SetValue('BackendPathV1', $resolvedDll,
                [Microsoft.Win32.RegistryValueKind]::String)
        }
    } finally { $backendKey.Dispose() }
} finally { $machineRegistry.Dispose() }

$operation = if ($Unregister) { 'Unregistered' } else { 'Registered' }
Write-Host "$operation ChiaKey TSF: $resolvedDll"
