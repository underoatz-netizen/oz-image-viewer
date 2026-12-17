<#
.SYNOPSIS
  Pack and sign the PikaView MSIX from an already-built Release x64 payload.

.DESCRIPTION
  Packaging boundary only: this script never builds, patches, or rebuilds
  ozviewer.exe. It consumes

    <PayloadDir>\ozviewer.exe, heif.dll, libde265.dll, THIRD-PARTY-NOTICES.md

  (THIRD-PARTY-NOTICES.md / packaging\portable-package.json:licenseFiles may
  also live at the repo root; the payload copy wins, the root copy is a
  readonly fallback and is staged after makepri)

  and produces a signed MSIX. Two isolated modes:

    -SelfSign   Dev sideload identity (Identity/Publisher = "CN=OZ Lab"),
                staging in build\msix-staging, output PikaView_<ver>_x64.msix
                plus a .cer, .msix.sha256 and SHA256SUMS.txt.
    -Store      Store submission identity (rewrites ONLY the staged manifest
                Identity/@Name, Identity/@Publisher and
                Properties/PublisherDisplayName), staging in
                build\msix-staging-store, output
                PikaView_<ver>_x64_Store.msix. No .cer is exported.

  Pipeline (order matters):

    1. copy payload exe + Assets\*.png + AppxManifest.xml into staging
       (Store mode rewrites the three identity fields of the STAGED copy only);
    2. makepri.exe new -> resources.pri (assets only, see priconfig.xml);
    3. stage heif.dll, libde265.dll, the four MSVC CRT DLLs and
       THIRD-PARTY-NOTICES.md AFTER makepri and BEFORE makeappx, and verify
       every staged PE is machine 0x8664;
    4. makeappx.exe pack -> temp .msix on the same volume as -OutDir;
    5. verify the packed AppxManifest.xml (inside the .msix) matches the
       expected identity/version and every StartupTask is Enabled="false";
    6. throwaway self-signed CodeSigning cert, .pfx written ONLY to %TEMP%
       with a random password, signtool sign /fd SHA256, then verify the
       signer thumbprint; .pfx and the temp cert are always removed in finally;
    7. atomic publish into -OutDir with SHA-256 sidecars.

.PARAMETER SelfSign
  Build the Dev sideload MSIX (mutually exclusive with -Store).

.PARAMETER Store
  Build the Store-identity MSIX staging (mutually exclusive with -SelfSign).

.PARAMETER StoreName
  Store Identity/@Name (required with -Store).

.PARAMETER StorePublisher
  Store Identity/@Publisher, must start with "CN=" (required with -Store).

.PARAMETER StorePublisherDisplayName
  Store Properties/PublisherDisplayName (required with -Store).

.PARAMETER PayloadDir
  Release x64 payload directory. Defaults to
  build\vs2022-msix\src\viewer\Release.

.PARAMETER OutDir
  Publish directory. Defaults to dist.

.PARAMETER Version
  4-part MSIX version; the 4th part must be 0. Defaults to 0.2.0.0.

.PARAMETER RuntimeDir
  Explicit MSVC CRT redist x64 directory (contains MSVCP140.dll etc.).
  Omit to auto-discover through vswhere / CMAKE_GENERATOR_INSTANCE.

.PARAMETER ManifestPath
  Manifest source. Defaults to packaging\msix\AppxManifest.xml.

.PARAMETER PriConfigPath
  PRI config source. Defaults to packaging\msix\priconfig.xml.

.NOTES
  Exit codes: 0 = published, 1 = build/pack/sign failure, 2 = usage error.
  Self-signed output installs only after the exported .cer is trusted in
  LocalMachine\Root + TrustedPeople; that trust step is deliberately manual.
#>
[CmdletBinding()]
param(
  [switch]$SelfSign,
  [switch]$Store,
  [string]$StoreName = '',
  [string]$StorePublisher = '',
  [string]$StorePublisherDisplayName = '',
  [string]$PayloadDir = 'build\vs2022-msix\src\viewer\Release',
  [string]$OutDir = 'dist',
  [string]$Version = '0.2.0.0',
  [string]$RuntimeDir = '',
  [string]$ManifestPath = '',
  [string]$PriConfigPath = ''
)

Set-StrictMode -Version Latest
$ErrorActionPreference = 'Stop'

$RepoRoot = [IO.Path]::GetDirectoryName([IO.Path]::GetDirectoryName($PSCommandPath))
$AppName = 'PikaView'
$PayloadDlls = @('heif.dll', 'libde265.dll')
$RunnerDlls = @('MSVCP140.dll', 'MSVCP140_ATOMIC_WAIT.dll', 'VCRUNTIME140.dll', 'VCRUNTIME140_1.dll')
$NoticeFiles = @('THIRD-PARTY-NOTICES.md')
$LogoAssets = @('StoreLogo.png', 'Square44x44Logo.png', 'Square150x150Logo.png')
$ExpectedMachine = 0x8664
$PfxPath = $null
$Cert = $null
$TempDir = $null
$BuildMutex = $null
$BuildMutexHeld = $false
$SavedModulePath = $env:PSModulePath

function Fail([string]$Message, [int]$Code = 1) {
  Write-Host "ERROR: $Message" -ForegroundColor Red
  exit $Code
}

function Step([string]$Message) {
  Write-Host "==> $Message"
}

function Resolve-RepoPath([string]$Path, [string]$Base) {
  if ([string]::IsNullOrWhiteSpace($Path)) { throw 'Empty path.' }
  if ([IO.Path]::IsPathRooted($Path)) { return [IO.Path]::GetFullPath($Path) }
  return [IO.Path]::GetFullPath((Join-Path $Base $Path))
}

function Get-Sha256([string]$Path) {
  $sha = [Security.Cryptography.SHA256]::Create()
  $stream = [IO.File]::OpenRead($Path)
  try {
    return ([BitConverter]::ToString($sha.ComputeHash($stream))).Replace('-', '').ToUpperInvariant()
  } finally {
    $stream.Dispose()
    $sha.Dispose()
  }
}

function Get-PeInfo([string]$Path) {
  $stream = [IO.File]::OpenRead($Path)
  try {
    if ($stream.Length -lt 0x40) {
      throw "PE invalid: $Path is too small ($($stream.Length) bytes) to hold a DOS header."
    }
    $reader = New-Object IO.BinaryReader($stream)
    if ($reader.ReadUInt16() -ne 0x5A4D) { throw "PE invalid: $Path has no MZ signature." }
    $stream.Position = 0x3C
    $lfanew = [int]$reader.ReadInt32()
    # COFF header = 4-byte signature + 20 bytes; read SizeOfOptionalHeader
    # (offset +20) and validate the optional header BEFORE trusting Machine.
    if ($lfanew -lt 0x40 -or ([long]$lfanew + 24) -gt $stream.Length) {
      throw ("PE invalid: {0} has out-of-range e_lfanew 0x{1:X} (file is {2} bytes)." -f $Path, $lfanew, $stream.Length)
    }
    $stream.Position = $lfanew
    if ($reader.ReadUInt32() -ne 0x00004550) { throw "PE invalid: $Path has no PE\0\0 signature." }
    $stream.Position = $lfanew + 20
    $optSize = [int]$reader.ReadUInt16()
    if ($optSize -lt 0xF0) {
      throw ("PE invalid: {0} SizeOfOptionalHeader 0x{1:X} is below the PE32+ minimum 0xF0." -f $Path, $optSize)
    }
    $optOffset = [long]$lfanew + 24
    if (($optOffset + $optSize) -gt $stream.Length) {
      throw ("PE invalid: {0} optional header (0x{1:X} bytes at 0x{2:X}) runs past the end of the file ({3} bytes)." -f $Path, $optSize, $optOffset, $stream.Length)
    }
    $stream.Position = $optOffset
    $magic = $reader.ReadUInt16()
    if ($magic -ne 0x20B) {
      throw ("PE invalid: {0} optional header magic 0x{1:X3} is not PE32+ (0x20B)." -f $Path, $magic)
    }
    $major = [int]$reader.ReadByte()
    $minor = [int]$reader.ReadByte()
    $stream.Position = $lfanew + 4
    $machine = [int]$reader.ReadUInt16()
    return [pscustomobject]@{ Machine = $machine; LinkerVersion = ('{0}.{1}' -f $major, $minor) }
  } finally {
    $stream.Dispose()
  }
}

function Get-PeMachine([string]$Path) {
  return (Get-PeInfo $Path).Machine
}

function Get-PeLinkerVersion([string]$Path) {
  return (Get-PeInfo $Path).LinkerVersion
}

function Get-AppxNode {
  param([System.Xml.XmlDocument]$Xml, [string]$XPath)
  $ns = New-Object System.Xml.XmlNamespaceManager($Xml.NameTable)
  $ns.AddNamespace('a', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
  return $Xml.SelectSingleNode($XPath, $ns)
}

function Invoke-Native([string]$Exe, [string[]]$ArgList, [string]$Label) {
  $log = Join-Path $TempDir ($Label + '.log')
  & $Exe @ArgList *> $log
  $code = $LASTEXITCODE
  if ($code -ne 0) {
    $tail = ''
    if (Test-Path -LiteralPath $log) { $tail = Get-Content -LiteralPath $log -Raw }
    throw ("{0} failed (exit {1})." -f $Label, $code) + [Environment]::NewLine + $tail
  }
  return $log
}

try {
  # ---- 0. usage gates -------------------------------------------------
  if (([bool]$SelfSign) -eq ([bool]$Store)) {
    Fail 'Exactly one of -SelfSign or -Store is required.' 2
  }
  if ($Store) {
    if ([string]::IsNullOrWhiteSpace($StoreName)) { Fail '-Store requires -StoreName.' 2 }
    if ([string]::IsNullOrWhiteSpace($StorePublisher) -or -not $StorePublisher.StartsWith('CN=')) {
      Fail '-Store requires -StorePublisher starting with "CN=".' 2
    }
    if ([string]::IsNullOrWhiteSpace($StorePublisherDisplayName)) { Fail '-Store requires -StorePublisherDisplayName.' 2 }
  }
  if ($Version -notmatch '^[0-9]+\.[0-9]+\.[0-9]+\.[0-9]+$') { Fail "-Version must be 4 numeric parts (got '$Version')." 2 }
  $versionParts = $Version.Split('.')
  foreach ($part in $versionParts) {
    $partValue = 0
    if (-not [int]::TryParse($part, [ref]$partValue) -or $partValue -lt 0 -or $partValue -gt 65535) {
      Fail "-Version part '$part' must be 0-65535 (got '$Version')." 2
    }
  }
  if ($versionParts[3] -ne '0') { Fail "-Version 4th part must be 0 (got '$Version')." 2 }

  $payload = Resolve-RepoPath $PayloadDir $RepoRoot
  $outPath = Resolve-RepoPath $OutDir $RepoRoot
  $manifestSrc = Resolve-RepoPath ($(if ($ManifestPath) { $ManifestPath } else { 'packaging\msix\AppxManifest.xml' })) $RepoRoot
  $priSrc = Resolve-RepoPath ($(if ($PriConfigPath) { $PriConfigPath } else { 'packaging\msix\priconfig.xml' })) $RepoRoot
  $assetsSrc = Join-Path $RepoRoot 'packaging\msix\Assets'
  $exePath = Join-Path $payload 'ozviewer.exe'

  foreach ($required in @($exePath, $manifestSrc, $priSrc, $assetsSrc)) {
    if (-not (Test-Path -LiteralPath $required)) { throw "Missing required input: $required" }
  }
  foreach ($name in $PayloadDlls) {
    if (-not (Test-Path -LiteralPath (Join-Path $payload $name))) { throw "Payload DLL missing: $(Join-Path $payload $name)" }
  }
  # Notices resolve from -PayloadDir first, else fall back to the repo root
  # (packaging\portable-package.json:licenseFiles extends the default list).
  $noticeNames = New-Object System.Collections.Generic.List[string]
  foreach ($name in $NoticeFiles) { $noticeNames.Add($name) }
  $portableJson = Join-Path $RepoRoot 'packaging\portable-package.json'
  if (Test-Path -LiteralPath $portableJson) {
    $portableText = [IO.File]::ReadAllText($portableJson)
    if ($portableText.Length -gt 0) {
      $portable = $portableText | ConvertFrom-Json
      $licenseProp = $portable.PSObject.Properties['licenseFiles']
      if ($licenseProp -and $licenseProp.Value) {
        foreach ($entry in @($licenseProp.Value)) {
          if ($entry -and -not $noticeNames.Contains([string]$entry)) { $noticeNames.Add([string]$entry) }
        }
      }
    }
  }
  $NoticeSources = @()
  foreach ($name in $noticeNames) {
    $fromPayload = Join-Path $payload $name
    if (Test-Path -LiteralPath $fromPayload) { $NoticeSources += $fromPayload; continue }
    $fromRoot = Resolve-RepoPath $name $RepoRoot
    if (Test-Path -LiteralPath $fromRoot) {
      Write-Host "WARN: notice '$name' not in payload dir; using repo root copy." -ForegroundColor Yellow
      $NoticeSources += $fromRoot
      continue
    }
    throw "Notice file missing: $fromPayload"
  }
  foreach ($name in $LogoAssets) {
    if (-not (Test-Path -LiteralPath (Join-Path $assetsSrc $name))) { throw "MSIX asset missing: $(Join-Path $assetsSrc $name)" }
  }

  if ((Get-PeMachine $exePath) -ne $ExpectedMachine) {
    throw "Payload $exePath is not PE machine 0x8664."
  }
  $exeFileVersion = (Get-Item -LiteralPath $exePath).VersionInfo.FileVersionRaw
  if ($null -eq $exeFileVersion -or $exeFileVersion.ToString() -cne $Version) {
    throw "Payload $exePath FileVersionRaw '$exeFileVersion' does not match -Version '$Version'."
  }

  # ---- 1. staging layout ---------------------------------------------
  $modeTag = $(if ($Store) { 'Store' } else { 'SelfSign' })
  $BuildMutex = New-Object Threading.Mutex($false, ('OZLab-PikaView-MsixBuild-' + $modeTag))
  try {
    try { $BuildMutexHeld = $BuildMutex.WaitOne(600000) }
    catch [Threading.AbandonedMutexException] { $BuildMutexHeld = $true }
  } catch {
    $BuildMutex.Dispose()
    $BuildMutex = $null
    throw
  }
  if (-not $BuildMutexHeld) { throw "Timed out waiting for build mutex 'OZLab-PikaView-MsixBuild-$modeTag'." }
  $staging = Resolve-RepoPath ($(if ($Store) { 'build\msix-staging-store' } else { 'build\msix-staging' })) $RepoRoot
  if (Test-Path -LiteralPath $staging) { Remove-Item -LiteralPath $staging -Recurse -Force }
  $null = New-Item -ItemType Directory -Path (Join-Path $staging 'Assets') -Force

  # Temp work dir lives on the same volume as -OutDir so the final publish is a
  # same-volume move (no cross-device copy); -OutDir is created first.
  if (-not (Test-Path -LiteralPath $outPath)) { $null = New-Item -ItemType Directory -Path $outPath -Force }
  $TempDir = Join-Path $outPath ('.msix-tmp-' + [Guid]::NewGuid().ToString('N'))
  $null = New-Item -ItemType Directory -Path $TempDir -Force

  Step "Staging $AppName $Version into $staging"
  Copy-Item -LiteralPath $exePath -Destination (Join-Path $staging 'ozviewer.exe') -Force
  foreach ($name in $LogoAssets) {
    Copy-Item -LiteralPath (Join-Path $assetsSrc $name) -Destination (Join-Path $staging ('Assets\' + $name)) -Force
  }

  $manifestText = [IO.File]::ReadAllText($manifestSrc)
  $manifestXml = [xml]$manifestText
  $identity = Get-AppxNode $manifestXml '/a:Package/a:Identity'
  if ($null -eq $identity) { throw 'AppxManifest.xml has no Package/Identity element.' }
  if ($identity.GetAttribute('Version') -cne $Version) {
    throw "Manifest version '$($identity.GetAttribute('Version'))' does not match -Version '$Version'."
  }
  if ($identity.GetAttribute('ProcessorArchitecture') -cne 'x64') { throw 'Manifest ProcessorArchitecture must be x64.' }

  $expectedName = $identity.GetAttribute('Name')
  $expectedPublisher = $identity.GetAttribute('Publisher')
  $publisherDisplayNode = Get-AppxNode $manifestXml '/a:Package/a:Properties/a:PublisherDisplayName'
  if ($null -eq $publisherDisplayNode) { throw 'AppxManifest.xml has no Properties/PublisherDisplayName element.' }
  $expectedPublisherDisplay = $publisherDisplayNode.InnerText
  if ($Store) {
    $expectedName = $StoreName
    $expectedPublisher = $StorePublisher
    $expectedPublisherDisplay = $StorePublisherDisplayName
    # Rewrite raw text only (never [xml].Save(): BOM/indent breaks makepri).
    $pairs = @(
      @{ Pattern = '(<Identity\b[^>]*?\bName=")[^"]*(")'; Value = $StoreName; Label = 'Identity/@Name' },
      @{ Pattern = '(<Identity\b[^>]*?\bPublisher=")[^"]*(")'; Value = $StorePublisher; Label = 'Identity/@Publisher' },
      @{ Pattern = '(<PublisherDisplayName>)[^<]*(</PublisherDisplayName>)'; Value = $StorePublisherDisplayName; Label = 'Properties/PublisherDisplayName' }
    )
    foreach ($pair in $pairs) {
      $matchesCount = ([regex]::Matches($manifestText, $pair.Pattern)).Count
      if ($matchesCount -ne 1) { throw "Store rewrite expected exactly one $($pair.Label), found $matchesCount." }
      $escaped = [Security.SecurityElement]::Escape($pair.Value)
      # MatchEvaluator, never '$1$2' template substitution: a Store value that
      # contains '$' would otherwise be read as a replacement group reference.
      $manifestText = [regex]::Replace($manifestText, $pair.Pattern, [System.Text.RegularExpressions.MatchEvaluator]{
        param($m) $m.Groups[1].Value + $escaped + $m.Groups[2].Value
      })
    }
    $check = [xml]$manifestText
    $checkIdentity = Get-AppxNode $check '/a:Package/a:Identity'
    if ($null -eq $checkIdentity) { throw 'Rewritten AppxManifest.xml has no Package/Identity element.' }
    $checkDisplayNode = Get-AppxNode $check '/a:Package/a:Properties/a:PublisherDisplayName'
    if ($null -eq $checkDisplayNode) { throw 'Rewritten AppxManifest.xml has no Properties/PublisherDisplayName element.' }
    if ($checkIdentity.GetAttribute('Name') -cne $StoreName) { throw 'Store rewrite of Identity/@Name did not stick.' }
    if ($checkIdentity.GetAttribute('Publisher') -cne $StorePublisher) { throw 'Store rewrite of Identity/@Publisher did not stick.' }
    if ($checkDisplayNode.InnerText -cne $StorePublisherDisplayName) { throw 'Store rewrite of Properties/PublisherDisplayName did not stick.' }
  }
  $stagedManifest = Join-Path $staging 'AppxManifest.xml'
  [IO.File]::WriteAllText($stagedManifest, $manifestText, [Text.UTF8Encoding]::new($false))

  # ---- 2. tool discovery (Windows SDK + MSVC CRT) ---------------------
  $programFilesX86 = ${env:ProgramFiles(x86)}
  if (-not $programFilesX86) { $programFilesX86 = 'C:\Program Files (x86)' }
  $kitsBin = Join-Path $programFilesX86 'Windows Kits\10\bin'
  if (-not (Test-Path -LiteralPath $kitsBin)) { throw "Windows 10/11 SDK bin not found: $kitsBin" }
  $sdkDir = Get-ChildItem -LiteralPath $kitsBin -Directory |
    Where-Object { $_.Name -match '^\d+\.\d+\.\d+\.\d+$' } |
    Sort-Object { [version]$_.Name } -Descending |
    Where-Object {
      (Test-Path -LiteralPath (Join-Path $_.FullName 'x64\makepri.exe')) -and
      (Test-Path -LiteralPath (Join-Path $_.FullName 'x64\makeappx.exe')) -and
      (Test-Path -LiteralPath (Join-Path $_.FullName 'x64\signtool.exe'))
    } |
    Select-Object -First 1
  if (-not $sdkDir) { throw "No SDK x64 bin with makepri/makeappx/signtool under $kitsBin." }
  $sdkBin = Join-Path $sdkDir.FullName 'x64'
  $makepri = Join-Path $sdkBin 'makepri.exe'
  $makeappx = Join-Path $sdkBin 'makeappx.exe'
  $signtool = Join-Path $sdkBin 'signtool.exe'
  Step "SDK: $($sdkDir.Name)"

  if ($RuntimeDir) {
    $crtDir = Resolve-RepoPath $RuntimeDir $RepoRoot
    if (-not (Test-Path -LiteralPath $crtDir)) { throw "RuntimeDir not found: $crtDir" }
  } else {
    $roots = New-Object System.Collections.Generic.List[string]
    if ($env:CMAKE_GENERATOR_INSTANCE) { $roots.Add($env:CMAKE_GENERATOR_INSTANCE.Trim()) }
    $vswhere = Join-Path $programFilesX86 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
      $found = @(& $vswhere -latest -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath 2>$null)
      foreach ($line in $found) {
        if ($line -and $line.Trim()) { $roots.Add($line.Trim()) }
      }
    }
    $candidates = @()
    foreach ($root in ($roots | Select-Object -Unique)) {
      $redist = Join-Path $root 'VC\Redist\MSVC'
      if (-not (Test-Path -LiteralPath $redist)) { continue }
      foreach ($verDir in (Get-ChildItem -LiteralPath $redist -Directory)) {
        # Real VS2022 layout: <ver>\x64\Microsoft.VC*.CRT
        # Legacy layout:     <ver>\Microsoft.VC*.CRT\x64
        $x64Dirs = New-Object System.Collections.Generic.List[string]
        $directX64 = Join-Path $verDir.FullName 'x64'
        if (Test-Path -LiteralPath $directX64) {
          foreach ($crt in (Get-ChildItem -LiteralPath $directX64 -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue)) {
            $x64Dirs.Add($crt.FullName)
          }
        }
        foreach ($crt in (Get-ChildItem -LiteralPath $verDir.FullName -Directory -Filter 'Microsoft.VC*.CRT' -ErrorAction SilentlyContinue)) {
          $legacyX64 = Join-Path $crt.FullName 'x64'
          if (Test-Path -LiteralPath $legacyX64) { $x64Dirs.Add($legacyX64) }
        }
        foreach ($x64 in ($x64Dirs | Select-Object -Unique)) {
          $complete = $true
          foreach ($name in $RunnerDlls) {
            if (-not (Test-Path -LiteralPath (Join-Path $x64 $name))) { $complete = $false; break }
          }
          if ($complete) {
            $candidates += [pscustomobject]@{ Path = $x64; Version = $verDir.Name }
          }
        }
      }
    }
    if ($candidates.Count -eq 0) {
      throw 'No MSVC x64 CRT redist found (vswhere/CMAKE_GENERATOR_INSTANCE). Pass -RuntimeDir explicitly.'
    }
    $linker = Get-PeLinkerVersion $exePath
    $preferred = @()
    if ($linker) {
      $preferred = @($candidates | Where-Object { $_.Version.StartsWith($linker + '.') } |
        Sort-Object { [version]$_.Version } -Descending)
    }
    if ($preferred.Count -gt 0) {
      $crtDir = $preferred[0].Path
    } else {
      $crtDir = ($candidates | Sort-Object { [version]$_.Version } -Descending)[0].Path
      Write-Host "WARN: no MSVC CRT matching linker $linker; using highest available." -ForegroundColor Yellow
    }
  }
  foreach ($name in $RunnerDlls) {
    if (-not (Test-Path -LiteralPath (Join-Path $crtDir $name))) {
      throw "CRT DLL missing in ${crtDir}: $name"
    }
  }
  Step "MSVC CRT: $crtDir"

  # ---- 3. resources.pri (assets only) --------------------------------
  Step 'makepri new -> resources.pri'
  $null = Invoke-Native $makepri @(
    'new', '/pr', $staging, '/cf', $priSrc, '/mn', $stagedManifest,
    '/of', (Join-Path $staging 'resources.pri'), '/o'
  ) 'makepri'
  $priOut = Join-Path $staging 'resources.pri'
  if (-not (Test-Path -LiteralPath $priOut) -or (Get-Item -LiteralPath $priOut).Length -le 0) {
    throw 'makepri produced no resources.pri.'
  }

  # ---- 4. stage runtime DLLs AFTER makepri, BEFORE makeappx -----------
  Step 'Staging runtime DLLs, CRT, notices'
  foreach ($name in $PayloadDlls) {
    Copy-Item -LiteralPath (Join-Path $payload $name) -Destination (Join-Path $staging $name) -Force
  }
  foreach ($name in $RunnerDlls) {
    Copy-Item -LiteralPath (Join-Path $crtDir $name) -Destination (Join-Path $staging $name) -Force
  }
  foreach ($notice in $NoticeSources) {
    Copy-Item -LiteralPath $notice -Destination (Join-Path $staging ([IO.Path]::GetFileName($notice))) -Force
  }

  $stagedPes = @(Get-ChildItem -LiteralPath $staging -File | Where-Object { $_.Extension -in @('.exe', '.dll') })
  $expectedPes = 1 + $PayloadDlls.Count + $RunnerDlls.Count
  if ($stagedPes.Count -ne $expectedPes) {
    throw "Unexpected staged PE count $($stagedPes.Count); expected $expectedPes."
  }
  foreach ($pe in $stagedPes) {
    $machine = Get-PeMachine $pe.FullName
    if ($machine -ne $ExpectedMachine) {
      throw ("Staged PE {0} has machine 0x{1:X4}, expected 0x8664." -f $pe.Name, $machine)
    }
  }

  # ---- 5. pack -------------------------------------------------------
  $tempMsix = Join-Path $TempDir 'PikaView.msix'
  Step 'makeappx pack'
  $null = Invoke-Native $makeappx @('pack', '/o', '/d', $staging, '/p', $tempMsix) 'makeappx'

  # ---- 6. verify the packed manifest ---------------------------------
  Add-Type -AssemblyName System.IO.Compression.FileSystem
  $zip = [IO.Compression.ZipFile]::OpenRead($tempMsix)
  try {
    $entry = $zip.Entries | Where-Object { $_.FullName -ceq 'AppxManifest.xml' } | Select-Object -First 1
    if (-not $entry) { throw 'Packed MSIX has no AppxManifest.xml.' }
    $reader = New-Object IO.StreamReader($entry.Open())
    try { $packedText = $reader.ReadToEnd() } finally { $reader.Dispose() }
  } finally {
    $zip.Dispose()
  }
  $packed = [xml]$packedText
  $packedIdentity = Get-AppxNode $packed '/a:Package/a:Identity'
  if ($null -eq $packedIdentity) { throw 'Packed MSIX has no Package/Identity element.' }
  $packedDisplayNode = Get-AppxNode $packed '/a:Package/a:Properties/a:PublisherDisplayName'
  if ($null -eq $packedDisplayNode) { throw 'Packed MSIX has no Properties/PublisherDisplayName element.' }
  if ($packedIdentity.GetAttribute('Name') -cne $expectedName) { throw 'Packed Identity/@Name mismatch.' }
  if ($packedIdentity.GetAttribute('Publisher') -cne $expectedPublisher) { throw 'Packed Identity/@Publisher mismatch.' }
  if ($packedIdentity.GetAttribute('Version') -cne $Version) { throw 'Packed Identity/@Version mismatch.' }
  if ($packedDisplayNode.InnerText -cne $expectedPublisherDisplay) { throw 'Packed PublisherDisplayName mismatch.' }
  $startupTasks = @($packed.SelectNodes("//*[local-name()='StartupTask']"))
  if ($startupTasks.Count -eq 0) { throw 'Packed MSIX has no startupTask extension.' }
  foreach ($task in $startupTasks) {
    if ($task.GetAttribute('Enabled') -cne 'false') { throw 'StartupTask must be Enabled="false".' }
  }

  # ---- 7. throwaway cert, sign, verify -------------------------------
  Step "Signing as $expectedPublisher"
  if (-not (Get-Command New-SelfSignedCertificate -ErrorAction SilentlyContinue)) {
    $env:PSModulePath = Join-Path $env:SystemRoot 'System32\WindowsPowerShell\v1.0\Modules'
    Import-Module PKI -ErrorAction Stop
  }
  $Cert = New-SelfSignedCertificate -Type CodeSigningCert -Subject $expectedPublisher `
    -KeyExportPolicy Exportable -KeyUsage DigitalSignature -KeyAlgorithm RSA -KeyLength 2048 `
    -HashAlgorithm SHA256 -NotAfter (Get-Date).AddYears(2) -CertStoreLocation 'Cert:\CurrentUser\My'

  $pwdBytes = New-Object byte[] 24
  $rng = [Security.Cryptography.RandomNumberGenerator]::Create()
  try { $rng.GetBytes($pwdBytes) } finally { $rng.Dispose() }
  $pfxPlain = [Convert]::ToBase64String($pwdBytes)
  $pfxSecure = ConvertTo-SecureString -String $pfxPlain -AsPlainText -Force
  $PfxPath = Join-Path $env:TEMP ('pikaview-' + [Guid]::NewGuid().ToString('N') + '.pfx')
  Export-PfxCertificate -Cert $Cert -FilePath $PfxPath -Password $pfxSecure | Out-Null

  $null = Invoke-Native $signtool @('sign', '/fd', 'SHA256', '/f', $PfxPath, '/p', $pfxPlain, $tempMsix) 'signtool'
  $signature = Get-AuthenticodeSignature -FilePath $tempMsix
  if (-not $signature.SignerCertificate) { throw 'Signed MSIX reports no signer certificate.' }
  if ($signature.SignerCertificate.Thumbprint -cne $Cert.Thumbprint) {
    throw 'Signed MSIX signer thumbprint does not match the temporary certificate.'
  }
  # A throwaway self-signed root normally reports UnknownError. Accept that ONLY
  # when the certificate chain builds with untrusted-root allowed, i.e. the sole
  # defect is the untrusted self-signed root. Every other status is a failure.
  if ($signature.Status -notin @('Valid', 'UnknownError')) {
    throw ("MSIX signature status '{0}' is not valid (expected 'Valid')." -f $signature.Status)
  }
  if ($signature.Status -eq 'UnknownError') {
    $chain = New-Object System.Security.Cryptography.X509Certificates.X509Chain
    try {
      $chain.ChainPolicy.RevocationMode = [System.Security.Cryptography.X509Certificates.X509RevocationMode]::NoCheck
      $chain.ChainPolicy.VerificationFlags = [System.Security.Cryptography.X509Certificates.X509VerificationFlags]::AllowUnknownCertificateAuthority
      $chainOk = $chain.Build($signature.SignerCertificate)
      if (-not $chainOk) {
        $flags = ($chain.ChainStatus | ForEach-Object { $_.Status.ToString() }) -join ', '
        throw "MSIX signature chain is invalid beyond an untrusted root: $flags"
      }
    } finally { $chain.Dispose() }
    Write-Host "WARN: signature status 'UnknownError' accepted: chain valid except untrusted self-signed root (thumbprint $($Cert.Thumbprint))." -ForegroundColor Yellow
  }

  # ---- 8. atomic publish --------------------------------------------
  $suffix = $(if ($Store) { '_Store' } else { '' })
  $msixName = "$($AppName)_${Version}_x64$suffix.msix"
  $cerName = "$($AppName)_${Version}_x64.cer"
  if (-not (Test-Path -LiteralPath $outPath)) { $null = New-Item -ItemType Directory -Path $outPath -Force }

  $publishDir = Join-Path $TempDir 'publish'
  $null = New-Item -ItemType Directory -Path $publishDir -Force
  Copy-Item -LiteralPath $tempMsix -Destination (Join-Path $publishDir $msixName) -Force
  $hash = Get-Sha256 (Join-Path $publishDir $msixName)
  [IO.File]::WriteAllText(
    (Join-Path $publishDir ($msixName + '.sha256')),
    ("{0}  {1}" -f $hash, $msixName) + "`n",
    [Text.UTF8Encoding]::new($false))
  if ($SelfSign) {
    Export-Certificate -Cert $Cert -FilePath (Join-Path $publishDir $cerName) -Type CERT | Out-Null
  }

  $publishNames = New-Object System.Collections.Generic.List[string]
  $publishNames.Add($msixName)
  $publishNames.Add($msixName + '.sha256')
  $publishNames.Add('SHA256SUMS.txt')
  if ($SelfSign) { $publishNames.Add($cerName) }

  $mutex = New-Object Threading.Mutex($false, 'OZLab-PikaView-MsixPublish')
  $locked = $false
  try {
    try { $locked = $mutex.WaitOne(60000) }
    catch [Threading.AbandonedMutexException] {
      $locked = $true
      Write-Host 'WARN: publish mutex was abandoned by a previous holder; ownership taken.' -ForegroundColor Yellow
    }
    if (-not $locked) { throw 'Timed out waiting for the dist publish mutex.' }

    # Merge SHA256SUMS.txt: replace this package's line, keep every other entry.
    $sumsPath = Join-Path $outPath 'SHA256SUMS.txt'
    $sumLines = New-Object System.Collections.Generic.List[string]
    if (Test-Path -LiteralPath $sumsPath) {
      foreach ($existingLine in [IO.File]::ReadAllLines($sumsPath)) {
        $trimmed = $existingLine.Trim()
        if (-not $trimmed) { continue }
        $fields = $trimmed -split '\s+', 2
        if ($fields.Count -eq 2 -and $fields[1] -ceq $msixName) { continue }
        $sumLines.Add($trimmed)
      }
    }
    $sumLines.Add(("{0}  {1}" -f $hash, $msixName))
    $sumArray = $sumLines.ToArray()
    [Array]::Sort($sumArray, [StringComparer]::Ordinal)
    [IO.File]::WriteAllText((Join-Path $publishDir 'SHA256SUMS.txt'), (($sumArray -join "`n") + "`n"), [Text.UTF8Encoding]::new($false))

    # Verify the whole publish set before dist is touched.
    foreach ($name in $publishNames) {
      $stagedFile = Join-Path $publishDir $name
      if (-not (Test-Path -LiteralPath $stagedFile) -or (Get-Item -LiteralPath $stagedFile).Length -le 0) {
        throw "Publish set incomplete: $stagedFile"
      }
    }
    $shaText = [IO.File]::ReadAllText((Join-Path $publishDir ($msixName + '.sha256')))
    if ($shaText -notlike "$hash  $msixName*") { throw 'Staged .msix.sha256 does not match the staged MSIX hash.' }
    if ($SelfSign) {
      $cerCheck = New-Object Security.Cryptography.X509Certificates.X509Certificate2((Join-Path $publishDir $cerName))
      try {
        if ($cerCheck.Thumbprint -cne $Cert.Thumbprint) { throw 'Exported .cer thumbprint does not match the signing certificate.' }
      } finally {
        $cerCheck.Dispose()
      }
    }

    # Move the set into dist as one sequence; roll back replaced files on failure.
    # A failed rollback keeps the .bak so nothing is silently lost.
    $publishedTargets = New-Object System.Collections.Generic.List[string]
    $backups = New-Object System.Collections.Generic.List[object]
    $partials = New-Object System.Collections.Generic.List[string]
    $rollbackOk = $true
    try {
      foreach ($name in $publishNames) {
        $source = Join-Path $publishDir $name
        $target = Join-Path $outPath $name
        $partial = $target + '.partial'
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force }
        # Register before the copy so a half-written .partial is always removed.
        $partials.Add($partial)
        Copy-Item -LiteralPath $source -Destination $partial -Force
        if (Test-Path -LiteralPath $target) {
          $backup = $target + '.bak'
          if (Test-Path -LiteralPath $backup) {
            # Leftover from a failed rollback: preserve it, never delete it here.
            # The preserved name is not tracked in $backups, so this run's
            # cleanup can never remove it.
            $preserved = $backup + '.' + (Get-Date -Format 'yyyyMMddHHmmss') + '.' + [Guid]::NewGuid().ToString('N').Substring(0,8)
            if (Test-Path -LiteralPath $preserved) { throw "Preserved backup name collision: $preserved" }
            Move-Item -LiteralPath $backup -Destination $preserved -Force
            Write-Host "WARN: preserved previous failed-rollback backup at $preserved" -ForegroundColor Yellow
          }
          Move-Item -LiteralPath $target -Destination $backup -Force
          $backups.Add([pscustomobject]@{ Target = $target; Backup = $backup })
        }
        Move-Item -LiteralPath $partial -Destination $target -Force
        $publishedTargets.Add($target)
      }
    } catch {
      $rollbackOk = $true
      foreach ($target in $publishedTargets) {
        if (Test-Path -LiteralPath $target) {
          try {
            Remove-Item -LiteralPath $target -Force -ErrorAction Stop
          } catch {
            $rollbackOk = $false
            Write-Host "WARN: rollback failed for $target; new file left in place ($($_.Exception.Message))." -ForegroundColor Yellow
          }
        }
      }
      for ($i = $backups.Count - 1; $i -ge 0; $i--) {
        $entry = $backups[$i]
        if (Test-Path -LiteralPath $entry.Backup) {
          try {
            Move-Item -LiteralPath $entry.Backup -Destination $entry.Target -Force -ErrorAction Stop
          } catch {
            $rollbackOk = $false
            Write-Host "WARN: rollback failed for $($entry.Target); backup kept at $($entry.Backup) ($($_.Exception.Message))" -ForegroundColor Yellow
          }
        }
      }
      throw
    } finally {
      foreach ($partial in $partials) {
        if (Test-Path -LiteralPath $partial) { Remove-Item -LiteralPath $partial -Force -ErrorAction SilentlyContinue }
      }
      # Delete .bak only when the publish succeeded or the rollback fully succeeded.
      if ($rollbackOk) {
        foreach ($entry in $backups) {
          if (Test-Path -LiteralPath $entry.Backup) { Remove-Item -LiteralPath $entry.Backup -Force -ErrorAction SilentlyContinue }
        }
      }
    }
  } finally {
    if ($locked) { $null = $mutex.ReleaseMutex() }
    $mutex.Dispose()
  }

  Write-Host ''
  Write-Host "Published: $(Join-Path $outPath $msixName)"
  Write-Host "SHA-256  : $hash"
  if ($SelfSign) { Write-Host "Cert     : $(Join-Path $outPath $cerName)" }
  Write-Host "Staging  : $staging"
  exit 0
} catch {
  Fail $_.Exception.Message 1
} finally {
  # Restore the ambient module path first: everything below must still run even
  # though the signing path swapped PSModulePath to load the PKI module.
  $env:PSModulePath = $SavedModulePath
  if ($BuildMutexHeld -and $BuildMutex) {
    try {
      $null = $BuildMutex.ReleaseMutex()
    } catch {
      Write-Host "WARN: build mutex release failed: $($_.Exception.Message)" -ForegroundColor Yellow
    }
    $BuildMutexHeld = $false
  }
  if ($BuildMutex) { $BuildMutex.Dispose() }
  if ($PfxPath -and (Test-Path -LiteralPath $PfxPath)) {
    Remove-Item -LiteralPath $PfxPath -Force -ErrorAction SilentlyContinue
  }
  if ($Cert) {
    $certStorePath = 'Cert:\CurrentUser\My\' + $Cert.Thumbprint
    try {
      Remove-Item -LiteralPath $certStorePath -DeleteKey -Force -ErrorAction Stop
    } catch {
      Write-Host "WARN: cert cleanup failed: $($_.Exception.Message)" -ForegroundColor Yellow
    }
    try {
      if (Test-Path -LiteralPath $certStorePath) {
        Write-Host "WARN: cert cleanup incomplete: $certStorePath is still in the CurrentUser\My store." -ForegroundColor Yellow
      }
    } catch {
      Write-Host "WARN: cert cleanup re-check failed: $($_.Exception.Message)" -ForegroundColor Yellow
    }
  }
  if ($TempDir -and (Test-Path -LiteralPath $TempDir)) {
    Remove-Item -LiteralPath $TempDir -Recurse -Force -ErrorAction SilentlyContinue
  }
}
