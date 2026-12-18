# PikaView Microsoft Store preflight gate (read-only)
# Compatible with Windows PowerShell 5.1. Exits 1 on any FAIL.

$ErrorActionPreference = 'Continue'
$script:passCount = 0
$script:failCount = 0
$script:warnCount = 0

$repoRoot = [IO.Path]::GetDirectoryName($PSScriptRoot)
$expectedStoreName = 'PikaView_0.2.0.0_x64_Store.msix'
$storeCn = 'CN=32712C20-BC4B-401E-88B4-4958AC476B66'
$distDir = Join-Path $repoRoot 'dist'
$storeMsixPath = Join-Path $distDir $expectedStoreName
$utf8Strict = New-Object System.Text.UTF8Encoding($false, $true)

function Add-Pass {
    param([string]$Message)
    $script:passCount++
    [Console]::WriteLine("PASS: $Message")
}

function Add-Fail {
    param([string]$Message)
    $script:failCount++
    [Console]::WriteLine("FAIL: $Message")
}

function Add-Warn {
    param([string]$Message)
    $script:warnCount++
    [Console]::WriteLine("WARN: $Message")
}

function Read-Utf8Text {
    param([string]$Path)
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $null }
    try {
        $text = [IO.File]::ReadAllText($Path, $utf8Strict)
        return $text.TrimStart([char]0xFEFF)
    } catch {
        return $null
    }
}

function Get-Sha256Hex {
    param([string]$Path)
    $sha = [Security.Cryptography.SHA256]::Create()
    $fs = $null
    try {
        $fs = [IO.File]::OpenRead($Path)
        $hash = $sha.ComputeHash($fs)
        return ([BitConverter]::ToString($hash) -replace '-', '')
    } finally {
        if ($fs) { $fs.Dispose() }
        $sha.Dispose()
    }
}

function Get-PngDimensions {
    param([string]$Path)
    $fs = $null
    try {
        $fs = [IO.File]::OpenRead($Path)
        $buf = New-Object byte[] 24
        $read = $fs.Read($buf, 0, 24)
        if ($read -lt 24) { throw 'file shorter than PNG header' }
        $sig = @(0x89, 0x50, 0x4E, 0x47, 0x0D, 0x0A, 0x1A, 0x0A)
        for ($i = 0; $i -lt 8; $i++) {
            if ($buf[$i] -ne $sig[$i]) { throw 'invalid PNG signature' }
        }
        if (-not ($buf[12] -eq 0x49 -and $buf[13] -eq 0x48 -and $buf[14] -eq 0x44 -and $buf[15] -eq 0x52)) {
            throw 'missing IHDR chunk'
        }
        $w = ([uint64]$buf[16] * 16777216) + ([uint64]$buf[17] * 65536) + ([uint64]$buf[18] * 256) + [uint64]$buf[19]
        $h = ([uint64]$buf[20] * 16777216) + ([uint64]$buf[21] * 65536) + ([uint64]$buf[22] * 256) + [uint64]$buf[23]
        return [pscustomobject]@{ Width = $w; Height = $h }
    } finally {
        if ($fs) { $fs.Dispose() }
    }
}

function Get-StoreManifestInfo {
    param([string]$MsixPath)
    Add-Type -AssemblyName System.IO.Compression.FileSystem -ErrorAction Stop
    $zip = $null
    $stream = $null
    $reader = $null
    try {
        $zip = [IO.Compression.ZipFile]::OpenRead($MsixPath)
        $entry = $zip.GetEntry('AppxManifest.xml')
        if ($null -eq $entry) { throw 'AppxManifest.xml not found in MSIX' }
        $stream = $entry.Open()
        $reader = New-Object System.IO.StreamReader($stream, [Text.Encoding]::UTF8)
        $xmlText = $reader.ReadToEnd()
        $doc = New-Object System.Xml.XmlDocument
        $doc.LoadXml($xmlText)
        $ns = New-Object System.Xml.XmlNamespaceManager($doc.NameTable)
        $ns.AddNamespace('f', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10')
        $ns.AddNamespace('uap', 'http://schemas.microsoft.com/appx/manifest/uap/windows10')
        $ns.AddNamespace('rescap', 'http://schemas.microsoft.com/appx/manifest/foundation/windows10/restrictedcapabilities')
        $ns.AddNamespace('desktop', 'http://schemas.microsoft.com/appx/manifest/desktop/windows10')
        $identity = $doc.SelectSingleNode('/f:Package/f:Identity', $ns)
        $publisherDisplayNameNode = $doc.SelectSingleNode('/f:Package/f:Properties/f:PublisherDisplayName', $ns)
        $runFullTrust = $doc.SelectNodes('/f:Package/f:Capabilities/rescap:Capability[@Name="runFullTrust"]', $ns)
        $startupTasks = $doc.SelectNodes('//desktop:StartupTask', $ns)
        $fileTypes = $doc.SelectNodes('//uap:FileType', $ns)
        $fileAssocs = $doc.SelectNodes('//uap:FileTypeAssociation', $ns)
        $publisherDisplayName = $null
        if ($publisherDisplayNameNode) { $publisherDisplayName = $publisherDisplayNameNode.InnerText.Trim() }
        return [pscustomobject]@{
            Identity = $identity
            PublisherDisplayName = $publisherDisplayName
            RunFullTrustCount = $runFullTrust.Count
            StartupTasks = $startupTasks
            FileTypeCount = $fileTypes.Count
            FileAssociationCount = $fileAssocs.Count
        }
    } finally {
        if ($reader) { $reader.Dispose() }
        elseif ($stream) { $stream.Dispose() }
        if ($zip) { $zip.Dispose() }
    }
}

function Test-PackagePresence {
    $candidates = @(Get-ChildItem -LiteralPath $distDir -File -Filter '*_Store.msix' -ErrorAction Stop)
    if ($candidates.Count -eq 0) {
        Add-Fail "dist: no *_Store.msix found; expected exactly one ($expectedStoreName)"
    } elseif ($candidates.Count -ne 1) {
        $names = @($candidates | ForEach-Object { $_.Name }) -join ', '
        Add-Fail "dist: expected exactly one *_Store.msix, found $($candidates.Count): $names"
    } elseif ($candidates[0].Name -ne $expectedStoreName) {
        Add-Fail "dist: Store MSIX is '$($candidates[0].Name)', expected '$expectedStoreName'"
    } else {
        Add-Pass "dist: exactly one Store MSIX ($expectedStoreName)"
    }
}

function Test-Manifest {
    if (-not (Test-Path -LiteralPath $storeMsixPath -PathType Leaf)) {
        Add-Fail "manifest: Store MSIX not found at dist\$expectedStoreName"
        return
    }
    try {
        $info = Get-StoreManifestInfo $storeMsixPath
    } catch {
        Add-Fail "manifest: cannot read AppxManifest.xml from Store MSIX: $($_.Exception.Message)"
        return
    }
    $id = $info.Identity
    if ($null -eq $id) {
        Add-Fail "manifest: Identity element missing"
    } else {
        $name = $id.GetAttribute('Name')
        if ($name -ceq 'OZLab.PikaView') { Add-Pass "manifest: Identity Name=$name" }
        else { Add-Fail "manifest: Identity Name='$name', expected 'OZLab.PikaView'" }

        $publisher = $id.GetAttribute('Publisher')
        if ($publisher -ceq 'CN=OZ Lab') {
            Add-Fail "manifest: Identity Publisher is sideload 'CN=OZ Lab'; must be Store '$storeCn'"
        } elseif ($publisher -ceq $storeCn) {
            Add-Pass "manifest: Identity Publisher=$publisher"
        } else {
            Add-Fail "manifest: Identity Publisher='$publisher', expected '$storeCn'"
        }

        $version = $id.GetAttribute('Version')
        if ($version -ceq '0.2.0.0') { Add-Pass "manifest: Identity Version=$version" }
        else { Add-Fail "manifest: Identity Version='$version', expected '0.2.0.0'" }

        $arch = $id.GetAttribute('ProcessorArchitecture')
        if ($arch -ceq 'x64') { Add-Pass "manifest: Identity ProcessorArchitecture=$arch" }
        else { Add-Fail "manifest: Identity ProcessorArchitecture='$arch', expected 'x64'" }
    }

    $pdn = $info.PublisherDisplayName
    if ($null -ne $pdn -and $pdn -ceq 'OZ Lab') { Add-Pass "manifest: PublisherDisplayName=$pdn" }
    else { Add-Fail "manifest: PublisherDisplayName='$pdn', expected 'OZ Lab'" }

    if ($info.RunFullTrustCount -ge 1) { Add-Pass "manifest: rescap:Capability runFullTrust present" }
    else { Add-Fail "manifest: rescap:Capability runFullTrust missing" }

    if ($info.StartupTasks.Count -eq 0) {
        Add-Fail "manifest: no StartupTask found (expected Enabled='false')"
    } else {
        $badTasks = @()
        foreach ($task in $info.StartupTasks) {
            $enabled = $task.GetAttribute('Enabled')
            if ($enabled -cne 'false') {
                $taskId = $task.GetAttribute('TaskId')
                $badTasks += "$taskId Enabled='$enabled'"
            }
        }
        if ($badTasks.Count -gt 0) {
            Add-Fail "manifest: StartupTask not disabled: $($badTasks -join ', ')"
        } else {
            Add-Pass "manifest: all StartupTask enabled=false (count=$($info.StartupTasks.Count))"
        }
    }

    if ($info.FileTypeCount -eq 14) {
        Add-Pass "manifest: file associations count=14 (FileType elements; FileTypeAssociation=$($info.FileAssociationCount))"
    } else {
        Add-Fail "manifest: file association count=$($info.FileTypeCount), expected 14 (FileType elements; FileTypeAssociation=$($info.FileAssociationCount))"
    }
}

function Test-Signature {
    if (-not (Test-Path -LiteralPath $storeMsixPath -PathType Leaf)) {
        Add-Fail "signature: Store MSIX not found at dist\$expectedStoreName"
        return
    }
    try {
        $sig = Get-AuthenticodeSignature -LiteralPath $storeMsixPath -ErrorAction Stop
    } catch {
        Add-Fail "signature: Get-AuthenticodeSignature failed: $($_.Exception.Message)"
        return
    }
    $status = [string]$sig.Status
    $cert = $sig.SignerCertificate
    if ($null -eq $cert) {
        Add-Fail "signature: no signer certificate (Status=$status, Thumbprint=none)"
        return
    }
    $subject = [string]$cert.Subject
    $issuer = [string]$cert.Issuer
    $thumb = [string]$cert.Thumbprint
    $subjectOk = ($subject -ceq $storeCn)
    $statusOk = $false
    if ($status -ceq 'Valid') {
        $statusOk = $true
    } elseif ($status -ceq 'UnknownError' -and $subject -ceq $issuer) {
        $statusOk = $true
    }
    if ($subjectOk -and $statusOk) {
        Add-Pass "signature: Status=$status Subject=$subject Thumbprint=$thumb"
    } else {
        $why = @()
        if (-not $subjectOk) { $why += "Subject='$subject' expected '$storeCn'" }
        if (-not $statusOk) {
            if ($status -ceq 'HashMismatch' -or $status -ceq 'NotSigned') { $why += "Status=$status is not allowed" }
            elseif ($status -ceq 'UnknownError' -and $subject -cne $issuer) { $why += "Status=UnknownError requires self-signed certificate" }
            else { $why += "Status=$status is not Valid or self-signed UnknownError" }
        }
        Add-Fail "signature: $(($why -join '; ')) (Thumbprint=$thumb)"
    }
}

function Test-Checksums {
    if (-not (Test-Path -LiteralPath $storeMsixPath -PathType Leaf)) {
        Add-Fail "checksums: Store MSIX not found at dist\$expectedStoreName"
        return
    }
    try {
        $actualHash = Get-Sha256Hex $storeMsixPath
    } catch {
        Add-Fail "checksums: cannot hash Store MSIX: $($_.Exception.Message)"
        return
    }

    $sumsPath = Join-Path $distDir 'SHA256SUMS.txt'
    $sumsText = Read-Utf8Text $sumsPath
    if ($null -eq $sumsText) {
        Add-Fail "checksums: dist\SHA256SUMS.txt missing or unreadable"
    } else {
        $sumHashes = @()
        foreach ($rawLine in ($sumsText -split "\r?\n")) {
            $line = $rawLine.Trim()
            if ($line -match '^([0-9A-Fa-f]{64})  PikaView_0\.2\.0\.0_x64_Store\.msix$') {
                $sumHashes += $Matches[1].ToUpperInvariant()
            }
        }
        if ($sumHashes.Count -eq 0) {
            Add-Fail "checksums: SHA256SUMS.txt has no '<sha>  $expectedStoreName' entry"
        } else {
            $wrong = @($sumHashes | Where-Object { $_ -cne $actualHash })
            if ($wrong.Count -gt 0) {
                Add-Fail "checksums: SHA256SUMS.txt hash mismatch for ${expectedStoreName}: listed $($wrong -join ', '), actual $actualHash"
            } else {
                Add-Pass "checksums: SHA256SUMS.txt matches $expectedStoreName ($actualHash)"
            }
        }
    }

    $sidecarPath = "$storeMsixPath.sha256"
    $sidecarText = Read-Utf8Text $sidecarPath
    if ($null -eq $sidecarText) {
        Add-Fail "checksums: dist\$expectedStoreName.sha256 missing or unreadable"
    } else {
        $firstLine = $null
        foreach ($rawLine in ($sidecarText -split "\r?\n")) {
            if ($rawLine.Trim().Length -gt 0) { $firstLine = $rawLine.Trim(); break }
        }
        if ($null -eq $firstLine) {
            Add-Fail "checksums: $expectedStoreName.sha256 is empty"
        } else {
            $tokens = @($firstLine -split '\s+')
            if ($tokens.Count -lt 1 -or $tokens[0] -notmatch '^[0-9A-Fa-f]{64}$') {
                Add-Fail "checksums: $expectedStoreName.sha256 has invalid hash line: '$firstLine'"
            } elseif ($tokens.Count -gt 2) {
                Add-Fail "checksums: $expectedStoreName.sha256 has unexpected fields: '$firstLine'"
            } elseif ($tokens.Count -eq 2 -and $tokens[1] -cne $expectedStoreName) {
                Add-Fail "checksums: $expectedStoreName.sha256 names '$($tokens[1])', expected '$expectedStoreName'"
            } elseif ($tokens[0] -ine $actualHash) {
                Add-Fail "checksums: $expectedStoreName.sha256 mismatch: listed $($tokens[0]), actual $actualHash"
            } else {
                Add-Pass "checksums: $expectedStoreName.sha256 matches ($actualHash)"
            }
        }
    }
}

function Test-ListingCopy {
    $path = Join-Path $repoRoot 'packaging\store\listing-copy.md'
    $text = Read-Utf8Text $path
    if ($null -eq $text) {
        Add-Fail "docs: packaging\store\listing-copy.md missing or unreadable"
        return
    }
    $lines = @($text -split "\r?\n")
    $sectionStarts = @()
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '^##\s+.*\((en-US|th-TH)\)\s*$') {
            $sectionStarts += [pscustomobject]@{ Lang = $Matches[1]; Index = $i }
        }
    }
    foreach ($lang in @('en-US', 'th-TH')) {
        $langMatches = @($sectionStarts | Where-Object { $_.Lang -ceq $lang })
        if ($langMatches.Count -ne 1) {
            Add-Fail "docs: listing-copy.md expected exactly one $lang section, found $($langMatches.Count)"
            continue
        }
        $start = [int]$langMatches[0].Index + 1
        $end = $lines.Count - 1
        for ($j = $start; $j -lt $lines.Count; $j++) {
            if ($lines[$j] -match '^##\s+') { $end = $j - 1; break }
        }

        $inlineBolds = @()
        for ($j = $start; $j -le $end; $j++) {
            if ($lines[$j] -match '^\*\*(.+?):\*\*\s*(.+?)\s*$') {
                $inlineBolds += [pscustomobject]@{ Label = $Matches[1]; Text = $Matches[2].Trim() }
            }
        }
        if ($inlineBolds.Count -lt 2) {
            Add-Fail "docs: listing-copy $lang Short Description not found"
        } else {
            $shortText = [string]$inlineBolds[1].Text
            if ($shortText.Length -le 200) {
                Add-Pass "docs: listing-copy $lang Short=$($shortText.Length) chars (<=200)"
            } else {
                Add-Fail "docs: listing-copy $lang Short=$($shortText.Length) chars (must be <=200)"
            }
        }

        $groups = @()
        $currentGroup = 0
        for ($j = $start; $j -le $end; $j++) {
            if ($lines[$j] -match '^\d+\.\s+') {
                $currentGroup++
            } else {
                if ($currentGroup -gt 0) {
                    $groups += $currentGroup
                    $currentGroup = 0
                }
            }
        }
        if ($currentGroup -gt 0) { $groups += $currentGroup }

        $groupSignature = ($groups -join ',')
        if ($groupSignature -eq '7,7,4') {
            Add-Pass "docs: listing-copy $lang list counts=7 features, 7 search terms, 4 captions"
        } else {
            Add-Fail "docs: listing-copy $lang list counts=$groupSignature (expected 7,7,4 features/terms/captions)"
        }
    }
}

function Test-CertificationNotes {
    $path = Join-Path $repoRoot 'packaging\store\certification-notes.md'
    $text = Read-Utf8Text $path
    if ($null -eq $text) {
        Add-Fail "docs: packaging\store\certification-notes.md missing or unreadable"
        return
    }
    $lines = @($text -split "\r?\n")
    $headingIndex = -1
    for ($i = 0; $i -lt $lines.Count; $i++) {
        if ($lines[$i] -match '(?i)runFullTrust justification') {
            $headingIndex = $i
            break
        }
    }
    if ($headingIndex -lt 0) {
        Add-Fail "docs: certification-notes.md runFullTrust justification paragraph not found"
        return
    }
    $paraLines = @()
    for ($j = $headingIndex + 1; $j -lt $lines.Count; $j++) {
        if ($lines[$j].Trim().Length -eq 0) { break }
        $paraLines += $lines[$j].Trim()
    }
    $paragraph = ($paraLines -join ' ').Trim()
    if ($paragraph.Length -eq 0) {
        Add-Fail "docs: certification-notes.md runFullTrust justification paragraph is empty"
    } elseif ($paragraph.Length -le 485) {
        Add-Pass "docs: certification-notes.md runFullTrust justification=$($paragraph.Length) chars (<=485)"
    } else {
        Add-Fail "docs: certification-notes.md runFullTrust justification=$($paragraph.Length) chars (must be <=485)"
    }
}

function Test-OtherDocs {
    $privacyPath = Join-Path $repoRoot 'packaging\store\privacy-pikaview.html'
    $privacyText = Read-Utf8Text $privacyPath
    if ($null -eq $privacyText) {
        Add-Fail "docs: packaging\store\privacy-pikaview.html missing or unreadable"
    } else {
        $scriptCount = [regex]::Matches($privacyText, '(?i)<script').Count
        if ($scriptCount -eq 0) {
            Add-Pass "docs: privacy-pikaview.html <script count=0"
        } else {
            Add-Fail "docs: privacy-pikaview.html <script count=$scriptCount, expected 0"
        }
    }

    $partnerPath = Join-Path $repoRoot 'packaging\store\partner-center-submission.md'
    if (Test-Path -LiteralPath $partnerPath -PathType Leaf) {
        Add-Pass "docs: packaging\store\partner-center-submission.md exists"
    } else {
        Add-Fail "docs: packaging\store\partner-center-submission.md missing"
    }
}

function Test-Screenshots {
    $shotDir = Join-Path $repoRoot 'packaging\store\screenshots'
    $expected = @('01-main.png', '02-zoom.png', '03-edit-crop.png', '04-pikaprint.png')
    if (-not (Test-Path -LiteralPath $shotDir -PathType Container)) {
        Add-Fail "assets: packaging\store\screenshots directory missing"
        return
    }
    try {
        $pngs = @(Get-ChildItem -LiteralPath $shotDir -File -Filter '*.png' -ErrorAction Stop)
    } catch {
        Add-Fail "assets: cannot list screenshots: $($_.Exception.Message)"
        return
    }
    $actualNames = @($pngs | ForEach-Object { $_.Name } | Sort-Object)
    $expectedNames = @($expected | Sort-Object)
    $namesMatch = (($actualNames -join '|') -ceq ($expectedNames -join '|'))
    if ($pngs.Count -eq 4 -and $namesMatch) {
        Add-Pass "assets: screenshots has exactly 4 expected PNGs ($($expected -join ', '))"
    } else {
        Add-Fail "assets: screenshots expected exactly 4 PNGs ($($expected -join ', ')), found $($pngs.Count): $(($pngs | ForEach-Object { $_.Name }) -join ', ')"
    }

    foreach ($name in $expected) {
        $shotPath = Join-Path $shotDir $name
        if (-not (Test-Path -LiteralPath $shotPath -PathType Leaf)) { continue }
        try {
            $dim = Get-PngDimensions $shotPath
            if ($dim.Width -eq 1920 -and $dim.Height -eq 1080) {
                Add-Pass "assets: screenshot $name is 1920x1080"
            } else {
                Add-Fail "assets: screenshot $name is $($dim.Width)x$($dim.Height), expected 1920x1080"
            }
        } catch {
            Add-Fail "assets: screenshot $name unreadable: $($_.Exception.Message)"
        }
    }
}

function Test-StoreAssets {
    $items = @(
        @{ Label = 'StoreLogo-300x300.png'; Rel = 'packaging\store\assets\StoreLogo-300x300.png'; W = 300; H = 300 },
        @{ Label = 'PosterArt-1440x2160.png'; Rel = 'packaging\store\assets\PosterArt-1440x2160.png'; W = 1440; H = 2160 }
    )
    foreach ($item in $items) {
        $assetPath = Join-Path $repoRoot $item.Rel
        if (-not (Test-Path -LiteralPath $assetPath -PathType Leaf)) {
            Add-Fail "assets: $($item.Label) missing at $($item.Rel)"
            continue
        }
        try {
            $dim = Get-PngDimensions $assetPath
            if ($dim.Width -eq $item.W -and $dim.Height -eq $item.H) {
                Add-Pass "assets: $($item.Label) is $($item.W)x$($item.H)"
            } else {
                Add-Fail "assets: $($item.Label) is $($dim.Width)x$($dim.Height), expected $($item.W)x$($item.H)"
            }
        } catch {
            Add-Fail "assets: $($item.Label) unreadable: $($_.Exception.Message)"
        }
    }
}

function Test-LivePrivacyUrl {
    $url = 'https://ozlab.pages.dev/privacy-pikaview'
    $oldProgress = $ProgressPreference
    $ProgressPreference = 'SilentlyContinue'
    try {
        $response = Invoke-WebRequest -Uri $url -UseBasicParsing -TimeoutSec 30 -ErrorAction Stop
        $code = [int]$response.StatusCode
        if ($code -eq 200) {
            Add-Pass "privacy URL live: HTTP 200 ($url)"
        } else {
            Add-Fail "privacy URL live: HTTP $code (expected 200) for $url"
        }
    } catch {
        $msg = [string]$_.Exception.Message
        if ($msg -match '\r|\n') { $msg = (($msg -split "\r?\n") | Select-Object -First 1) }
        Add-Fail "privacy URL live: request failed for $url : $msg"
    } finally {
        $ProgressPreference = $oldProgress
    }
}

function Test-RepoHygiene {
    try {
        $lsOut = @(& git -C $repoRoot ls-files 2>&1)
        $lsCode = $LASTEXITCODE
        if ($lsCode -ne 0) {
            $detail = (@($lsOut | ForEach-Object { $_.ToString() }) -join ' ')
            Add-Fail "git ls-files failed (exit $lsCode): $detail"
        } else {
            $tracked = @($lsOut | ForEach-Object { $_.ToString() } | Where-Object { $_.Trim().Length -gt 0 })
            $bad = @($tracked | Where-Object { $_ -match '(?i)\.(pfx|pvk|cer)$' })
            if ($bad.Count -gt 0) {
                Add-Fail "git: tracked signing material found: $($bad -join ', ')"
            } else {
                Add-Pass "git: no tracked .pfx/.pvk/.cer files"
            }
        }
    } catch {
        Add-Fail "git ls-files error: $($_.Exception.Message)"
    }

    try {
        $stOut = @(& git -C $repoRoot status --porcelain 2>&1)
        $stCode = $LASTEXITCODE
        if ($stCode -ne 0) {
            $detail = (@($stOut | ForEach-Object { $_.ToString() }) -join ' ')
            Add-Fail "git status --porcelain failed (exit $stCode): $detail"
        } else {
            $dirty = @($stOut | ForEach-Object { $_.ToString() } | Where-Object { $_.Trim().Length -gt 0 })
            if ($dirty.Count -eq 0) {
                Add-Pass "git: status --porcelain is clean"
            } else {
                Add-Fail "git status --porcelain is not clean: $($dirty -join '; ')"
            }
        }
    } catch {
        Add-Fail "git status --porcelain error: $($_.Exception.Message)"
    }
}

try {
    try { Test-PackagePresence } catch { Add-Fail "package presence check error: $($_.Exception.Message)" }
    try { Test-Manifest } catch { Add-Fail "manifest check error: $($_.Exception.Message)" }
    try { Test-Signature } catch { Add-Fail "signature check error: $($_.Exception.Message)" }
    try { Test-Checksums } catch { Add-Fail "checksum check error: $($_.Exception.Message)" }
    try { Test-ListingCopy } catch { Add-Fail "listing copy check error: $($_.Exception.Message)" }
    try { Test-CertificationNotes } catch { Add-Fail "certification notes check error: $($_.Exception.Message)" }
    try { Test-OtherDocs } catch { Add-Fail "docs check error: $($_.Exception.Message)" }
    try { Test-Screenshots } catch { Add-Fail "screenshots check error: $($_.Exception.Message)" }
    try { Test-StoreAssets } catch { Add-Fail "store assets check error: $($_.Exception.Message)" }
    try { Test-LivePrivacyUrl } catch { Add-Fail "live privacy URL check error: $($_.Exception.Message)" }
    try { Test-RepoHygiene } catch { Add-Fail "repo hygiene check error: $($_.Exception.Message)" }
} catch {
    Add-Fail "unexpected preflight error: $($_.Exception.Message)"
}

[Console]::WriteLine("FAIL=$($script:failCount)")
if ($script:failCount -gt 0) { exit 1 }
exit 0
