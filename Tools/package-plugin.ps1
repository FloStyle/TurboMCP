# Copyright (c) 2026 FloStyle
# SPDX-License-Identifier: MPL-2.0
[CmdletBinding()]
param([Parameter(Mandatory)][string] $Engine)

$ErrorActionPreference = 'Stop'
# Windows PowerShell 5.1 runs on .NET Framework, where ZipFile writes backslash entry
# names unless this switch is off. PowerShell 7 always writes slashes.
[AppContext]::SetSwitch('Switch.System.IO.Compression.ZipFile.UseBackslash', $false)
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$repo = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot '..')).Path
& python (Join-Path $PSScriptRoot 'execution_runtime.py') --authorize $repo $Engine
if ($LASTEXITCODE -ne 0) { throw 'Owned execution context required' }

function Assert-OrdinaryItem([string] $Path) {
    $item = Get-Item -LiteralPath $Path -Force
    if ($item.Attributes -band [IO.FileAttributes]::ReparsePoint) {
        throw "Packaging path uses a link or junction: $Path"
    }
    return $item
}

function Read-Git([string] $Root, [string[]] $Arguments) {
    $lines = & git -C $Root @Arguments
    if ($LASTEXITCODE -ne 0) { throw "Git package check failed: $($Arguments[0])" }
    return $lines
}

function ConvertTo-PackageJsonTree($Value) {
    if ($Value -is [Management.Automation.PSCustomObject]) {
        # Case-sensitive keys in source order, like ConvertFrom-Json -AsHashtable.
        $map = [Collections.Specialized.OrderedDictionary]::new()
        foreach ($property in $Value.PSObject.Properties) {
            $map[$property.Name] = ConvertTo-PackageJsonTree $property.Value
        }
        return $map
    }
    if ($Value -is [Array]) {
        return , [object[]]@(foreach ($item in $Value) { , (ConvertTo-PackageJsonTree $item) })
    }
    return $Value
}

function ConvertFrom-PackageJson([string] $Text) {
    # Windows PowerShell 5.1 has no -AsHashtable. Its objects become the same ordered dictionaries.
    if ($PSVersionTable.PSVersion.Major -ge 6) { return ($Text | ConvertFrom-Json -AsHashtable) }
    return (ConvertTo-PackageJsonTree ($Text | ConvertFrom-Json))
}

function Read-Json([string] $Path) {
    return (ConvertFrom-PackageJson (Get-Content -LiteralPath $Path -Raw -Encoding UTF8))
}

function ConvertTo-PackageJsonString([string] $Text) {
    # The escape set of Newtonsoft.Json, which PowerShell 7 uses by default.
    $escaped = [regex]::Replace($Text, '["\\\x00-\x1f\u0085\u2028\u2029]', {
        param($match)
        switch ([int][char]$match.Value) {
            8 { '\b' } 9 { '\t' } 10 { '\n' } 12 { '\f' } 13 { '\r' } 34 { '\"' } 92 { '\\' }
            default { '\u{0:x4}' -f $_ }
        }
    })
    return '"' + $escaped + '"'
}

function Format-PackageJson($Value, [string] $Indent, [bool] $Compress) {
    if ($null -eq $Value) { return 'null' }
    $invariant = [Globalization.CultureInfo]::InvariantCulture
    switch ([Type]::GetTypeCode($Value.GetType()).ToString()) {
        'String' { return (ConvertTo-PackageJsonString $Value) }
        'Boolean' { if ($Value) { return 'true' } else { return 'false' } }
        { $_ -in @('SByte', 'Byte', 'Int16', 'UInt16', 'Int32', 'UInt32', 'Int64', 'UInt64') } {
            return $Value.ToString($invariant)
        }
        { $_ -in @('Single', 'Double', 'Decimal') } {
            # PowerShell 7 reads every JSON fraction as a double and writes it with a decimal place.
            $number = ([double]$Value).ToString('R', $invariant)
            if ($number -notmatch '[.e]') { $number += '.0' }
            return $number
        }
    }
    $inner = $Indent + '  '
    $newLine = [Environment]::NewLine
    if ($Value -is [Collections.IDictionary]) {
        # GetEnumerator, because a key named Keys or Count hides those dictionary properties.
        $items = @(foreach ($entry in $Value.GetEnumerator()) {
            $name = ConvertTo-PackageJsonString ([string]$entry.Key)
            $text = Format-PackageJson $entry.Value $inner $Compress
            if ($Compress) { $name + ':' + $text } else { $inner + $name + ': ' + $text }
        })
        $open = '{'
        $close = '}'
    } elseif ($Value -is [Collections.IEnumerable]) {
        $items = @(foreach ($item in $Value) {
            $text = Format-PackageJson $item $inner $Compress
            if ($Compress) { $text } else { $inner + $text }
        })
        $open = '['
        $close = ']'
    } else {
        throw "Packaging JSON cannot write a value of type $($Value.GetType().FullName)"
    }
    if (-not $items.Count) { return $open + $close }
    if ($Compress) { return $open + ($items -join ',') + $close }
    return $open + $newLine + ($items -join (',' + $newLine)) + $newLine + $Indent + $close
}

function ConvertTo-PackageJson($Value, [switch] $Compress) {
    # Windows PowerShell 5.1 has another layout and escapes HTML characters.
    # Its writer gives the PowerShell 7 layout, so both editions write the same manifest.
    if ($PSVersionTable.PSVersion.Major -ge 6) {
        return (ConvertTo-Json -InputObject $Value -Depth 35 -Compress:$Compress)
    }
    return (Format-PackageJson $Value '' $Compress.IsPresent)
}

function Write-PackageJson($Value, [string] $Path) {
    # UTF-8 without a byte order mark on both editions. Windows PowerShell 5.1 adds one with -Encoding UTF8.
    $text = (ConvertTo-PackageJson $Value) + [Environment]::NewLine
    [IO.File]::WriteAllText($Path, $text, [Text.UTF8Encoding]::new($false))
}

function New-StageDirectory([string] $Path) {
    # Without -Force, directory creation refuses an existing destination.
    New-Item -ItemType Directory -Path $Path | Out-Null
    $item = Assert-OrdinaryItem $Path
    if (-not $item.PSIsContainer) { throw "Packaging directory is not a container: $Path" }
}

function Get-PackageFiles([string] $Root) {
    $directory = Assert-OrdinaryItem $Root
    if (-not $directory.PSIsContainer) { throw "Packaging tree is not a directory: $Root" }
    Get-ChildItem -LiteralPath $Root -Force -Recurse | ForEach-Object {
        if ($_.Attributes -band [IO.FileAttributes]::ReparsePoint) {
            throw "Packaging tree contains a link or junction: $($_.FullName)"
        }
        if (-not $_.PSIsContainer) { $_ }
    }
}

function Get-PackageRelativePath([string] $Root, [string] $Path) {
    # Windows PowerShell 5.1 has no Path.GetRelativePath. Each package file comes
    # from an enumeration of the root, so its full path starts with the root.
    $prefix = [IO.Path]::GetFullPath($Root).TrimEnd('\', '/') + '\'
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
        throw "Packaging path is outside its tree: $Path"
    }
    return $full.Substring($prefix.Length).Replace('\', '/')
}

function Copy-GitBlob([string] $Root, [string] $ObjectId, [string] $Destination) {
    # Read the blob without checkout or archive filters. The stream stays binary.
    $start = [Diagnostics.ProcessStartInfo]::new('git')
    $start.WorkingDirectory = $Root
    $start.UseShellExecute = $false
    $start.CreateNoWindow = $true
    $start.RedirectStandardOutput = $true
    # .NET Framework has no ArgumentList. A hexadecimal object ID needs no quotes.
    if ($ObjectId -notmatch '^[a-f0-9]{40}$') { throw "Invalid plugin blob ID: $ObjectId" }
    $start.Arguments = "cat-file blob $ObjectId"
    $output = [IO.File]::Open($Destination, [IO.FileMode]::CreateNew)
    try {
        $process = [Diagnostics.Process]::Start($start)
        try {
            $process.StandardOutput.BaseStream.CopyTo($output)
            $process.WaitForExit()
            if ($process.ExitCode -ne 0) { throw "Git could not read plugin blob $ObjectId" }
        } finally { $process.Dispose() }
    } finally { $output.Dispose() }
}

function Export-TrackedPluginInputs([string] $Root, [string] $PluginTree, [string] $Destination) {
    New-StageDirectory $Destination
    $tracked = @{}
    foreach ($line in @(Read-Git $Root @('-c', 'core.quotePath=false', 'ls-tree', '-r', $PluginTree))) {
        if ($line -notmatch '^(100644|100755) blob ([a-f0-9]{40})\t(.+)$') {
            throw 'The plugin contains a non-ordinary or unrecognized Git entry'
        }
        $objectId = $Matches[2]
        $relative = $Matches[3]
        $parts = $relative.Split('/')
        $parent = $Destination
        foreach ($part in $parts) {
            if (-not $part -or $part.EndsWith('.') -or $part.EndsWith(' ') -or
                $part.IndexOfAny([IO.Path]::GetInvalidFileNameChars()) -ge 0 -or
                $part -match '^(CON|PRN|AUX|NUL|COM[1-9]|LPT[1-9])(\.|$)') {
                throw 'The plugin contains an unsafe Windows path'
            }
        }
        $tracked.Add($relative, $objectId)
        for ($index = 0; $index -lt $parts.Length - 1; $index++) {
            $parent = Join-Path $parent $parts[$index]
            if (-not (Test-Path -LiteralPath $parent)) { New-StageDirectory $parent }
            $directory = Assert-OrdinaryItem $parent
            if (-not $directory.PSIsContainer) { throw 'Plugin path has a non-directory parent' }
        }
        Copy-GitBlob $Root $objectId (Join-Path $parent $parts[-1])
    }
    $inputFiles = @(Get-PackageFiles $Destination)
    if ($inputFiles.Count -ne $tracked.Count) { throw 'Staged plugin file count differs from Git' }
    foreach ($file in $inputFiles) {
        $relative = Get-PackageRelativePath $Destination $file.FullName
        $blob = Read-Git $Root @('hash-object', '--no-filters', '--', $file.FullName)
        if ($tracked[$relative] -ne $blob) { throw "Staged plugin bytes differ from Git: $relative" }
    }
    return $tracked
}

function Assert-SourceIdentity([string] $Commit) {
    if ((Read-Git $repo @('rev-parse', 'HEAD')) -ne $Commit -or
        @(Read-Git $repo @('status', '--porcelain=v1')).Count) {
        throw 'Packaging requires the exact clean supervisor candidate'
    }
}

function Assert-EngineIdentity {
    # The distribution and its identity come from local configuration, never a
    # hard-coded path. A source build is proved by its clean pinned commit; an
    # installed Launcher engine by its promoted build, changelist and BuildId.
    $identity = & python (Join-Path $PSScriptRoot 'engine_distribution.py') --repo $repo --engine $Engine --json
    if ($LASTEXITCODE -ne 0) { throw 'Packaging engine identity check failed' }
    return (ConvertFrom-PackageJson ($identity -join "`n"))
}

$context = [IO.Path]::GetFullPath($env:TURBOMCP_EXECUTION_CONTEXT)
$run = [IO.Path]::GetDirectoryName($context)
$runId = [IO.Path]::GetFileName($run)
$expectedContext = Join-Path $repo ".local/executions/$runId/context.json"
if ($runId -notmatch '^[0-9a-f]{32}$' -or $context -ne [IO.Path]::GetFullPath($expectedContext)) {
    throw 'Packaging context is outside the owned execution directory'
}
foreach ($path in @((Join-Path $repo '.local'), (Join-Path $repo '.local/executions'), $run, $context)) {
    [void](Assert-OrdinaryItem $path)
}
$reportPath = Join-Path $run 'report.json'
[void](Assert-OrdinaryItem $reportPath)
$report = Read-Json $reportPath
if ($report.request.profile -ne 'package' -or @($report.request.suites).Count -or
    $report.active_command[3] -ne 'Tools/package-plugin.ps1') {
    throw 'An active package profile is required'
}
$commit = $report.request.commit
Assert-SourceIdentity $commit
$pluginTree = Read-Git $repo @('rev-parse', "${commit}:Plugins/TurboMCP")
$lock = Read-Json (Join-Path $repo 'engine.lock.json')
$engineIdentity = Assert-EngineIdentity
$version = Read-Json (Join-Path $Engine 'Engine/Build/Build.version')
$engineVersion = "$($version.MajorVersion).$($version.MinorVersion).$($version.PatchVersion)"
if ($engineVersion -ne $lock.version) { throw 'Engine build version does not match the package pin' }

$uat = Join-Path $Engine 'Engine/Build/BatchFiles/RunUAT.bat'
$uatFile = Assert-OrdinaryItem $uat
if ($uatFile.PSIsContainer) { throw 'RunUAT.bat is not a file' }
$artifactRoot = Join-Path $repo 'release/artifacts'
$stage = Join-Path $artifactRoot ".staging-$runId"
& git -C $repo check-ignore --quiet --no-index -- "$stage/source/TurboMCP/TurboMCP.uplugin"
if ($LASTEXITCODE -ne 0) { throw 'Packaging staging must be ignored by Git' }
[void](Assert-OrdinaryItem (Join-Path $repo 'release'))
if (-not (Test-Path -LiteralPath $artifactRoot)) { New-StageDirectory $artifactRoot }
[void](Assert-OrdinaryItem $artifactRoot)
New-StageDirectory $stage

$inputRoot = Join-Path $stage 'source'
New-StageDirectory $inputRoot
$inputPlugin = Join-Path $inputRoot 'TurboMCP'
$tracked = Export-TrackedPluginInputs $repo $pluginTree $inputPlugin
$descriptorPath = Join-Path $inputPlugin 'TurboMCP.uplugin'
$sourceDescriptor = Read-Json $descriptorPath
$pluginVersion = $sourceDescriptor.VersionName
if ($pluginVersion -notmatch '^[A-Za-z0-9._+-]{1,64}$') { throw 'Plugin version is not usable in an artifact filename' }
$label = "TurboMCP-$pluginVersion-Win64-UE$engineVersion-$($commit.Substring(0, 12))-$runId"
$destination = Join-Path $artifactRoot $label
if (Get-ChildItem -LiteralPath $artifactRoot -Force | Where-Object Name -eq $label) {
    throw 'Package delivery destination already exists'
}

$buildRoot = Join-Path $stage 'build'
New-StageDirectory $buildRoot
$builtPlugin = Join-Path $buildRoot 'TurboMCP'
if (@(Get-ChildItem -LiteralPath $buildRoot -Force).Count) { throw 'Package output must start absent' }
$platformArguments = @('-HostPlatforms=Win64', '-TargetPlatforms=Win64')
# -NoCompile uses the script modules that the engine build compiled. An installed engine always
# does this. A source engine without the Setup.bat files cannot compile all script modules.
$buildArguments = @('-NoCompile', 'BuildPlugin', "-Plugin=$descriptorPath", "-Package=$builtPlugin") + $platformArguments
Write-Output ('BuildPlugin command: ' + (ConvertTo-PackageJson (@($uat) + $buildArguments) -Compress))
& $uat @buildArguments
if ($LASTEXITCODE -ne 0) { throw "Win64 BuildPlugin failed with exit $LASTEXITCODE" }
Assert-SourceIdentity $commit
$afterIdentity = Assert-EngineIdentity
if ((ConvertTo-Json $afterIdentity -Compress) -ne (ConvertTo-Json $engineIdentity -Compress)) {
    throw 'Engine identity changed during packaging'
}
foreach ($path in @($artifactRoot, $stage, $inputRoot, $inputPlugin, $buildRoot)) {
    [void](Assert-OrdinaryItem $path)
}
[void]@(Get-PackageFiles $builtPlugin)

# Stock BuildPlugin filters can omit these plugin-root files. Use the exact staged copies.
foreach ($name in @('LICENSE', 'NOTICES.json')) {
    $source = (Assert-OrdinaryItem (Join-Path $inputPlugin $name)).FullName
    if ((Read-Git $repo @('hash-object', '--no-filters', '--', $source)) -ne $tracked[$name]) {
        throw "Staged notice differs from Git: $name"
    }
    $target = Join-Path $builtPlugin $name
    if (-not (Test-Path -LiteralPath $target)) { Copy-Item -LiteralPath $source -Destination $target }
    [void](Assert-OrdinaryItem $target)
    if ((Get-FileHash -LiteralPath $source).Hash -ne (Get-FileHash -LiteralPath $target).Hash) {
        throw "Packaged notice differs from Git: $name"
    }
}

$binaryPath = 'Binaries/Win64/UnrealEditor-TurboMCP.dll'
foreach ($name in @('TurboMCP.uplugin', $binaryPath, 'Binaries/Win64/UnrealEditor.modules',
                    'Content/Traps/EngineToolTraps.json', 'Resources/Icon128.png')) {
    $item = Assert-OrdinaryItem (Join-Path $builtPlugin $name)
    if ($item.PSIsContainer -or $item.Length -le 0) { throw "Missing packaged file: $name" }
}
$builtDescriptor = Read-Json (Join-Path $builtPlugin 'TurboMCP.uplugin')
$moduleReceipt = Read-Json (Join-Path $builtPlugin 'Binaries/Win64/UnrealEditor.modules')
if ($builtDescriptor.Installed -ne $true -or $builtDescriptor.VersionName -ne $pluginVersion -or
    $moduleReceipt.Modules.TurboMCP -ne 'UnrealEditor-TurboMCP.dll') {
    throw 'Package descriptor or module identity did not match the build'
}

$observedChanges = [ordered]@{}
foreach ($key in @((@($sourceDescriptor.Keys) + @($builtDescriptor.Keys)) | Sort-Object -Unique)) {
    $old = $sourceDescriptor[$key]
    $new = $builtDescriptor[$key]
    if ((ConvertTo-Json -InputObject $old -Depth 30 -Compress) -cne
        (ConvertTo-Json -InputObject $new -Depth 30 -Compress)) {
        $observedChanges.Add($key, @{source = $old; packaged = $new})
    }
}
$files = [ordered]@{}
foreach ($file in @(Get-PackageFiles $builtPlugin | Sort-Object FullName)) {
    $relative = Get-PackageRelativePath $builtPlugin $file.FullName
    $files.Add("TurboMCP/$relative", @{
        bytes = $file.Length
        sha256 = (Get-FileHash -LiteralPath $file.FullName).Hash.ToLowerInvariant()
    })
}

$delivery = Join-Path $stage 'delivery'
New-StageDirectory $delivery
$zipPath = Join-Path $delivery "$label.zip"
[IO.Compression.ZipFile]::CreateFromDirectory($builtPlugin, $zipPath, [IO.Compression.CompressionLevel]::Optimal, $true)
$zip = [IO.Compression.ZipFile]::OpenRead($zipPath)
$seen = [Collections.Generic.HashSet[string]]::new([StringComparer]::OrdinalIgnoreCase)
try {
    foreach ($entry in $zip.Entries) {
        if (-not $entry.Name) { continue }
        $path = $entry.FullName.Replace('\', '/')
        $expected = $files[$path]
        if (-not $expected -or -not $seen.Add($path) -or $entry.Length -ne $expected.bytes) {
            throw "Unexpected ZIP entry: $path"
        }
        $stream = $entry.Open()
        try {
            if ((Get-FileHash -InputStream $stream).Hash.ToLowerInvariant() -ne $expected.sha256) {
                throw "ZIP entry hash mismatch: $path"
            }
        } finally { $stream.Dispose() }
    }
    if ($seen.Count -ne $files.Count) { throw 'ZIP is missing packaged files' }
} finally { $zip.Dispose() }

$zipHash = (Get-FileHash -LiteralPath $zipPath).Hash.ToLowerInvariant()
# The scope follows the owner approval in release/status.json. A stable archive
# must not describe itself as a preview, and a preview must not claim stable.
$releaseScope = (& python (Join-Path $PSScriptRoot 'release_scope.py') --status (Join-Path $repo 'release/status.json')).Trim()
if ($LASTEXITCODE -ne 0 -or $releaseScope -notin @('stable', 'development-preview')) {
    throw 'Could not derive release_scope from release/status.json'
}
$manifest = [ordered]@{
    schema = 1
    release_scope = $releaseScope
    engine_distribution = $engineIdentity.distribution
    source_commit = $commit
    plugin_tree = $pluginTree
    engine_version = $engineVersion
    platform = 'Win64'
    installed_consumer_acceptance = 'pending'
    build_command = @('Engine/Build/BatchFiles/RunUAT.bat', '-NoCompile', 'BuildPlugin',
                      '-Plugin=<staged-plugin>/TurboMCP.uplugin', '-Package=<staged-output>/TurboMCP') + $platformArguments
    descriptor_changes = $observedChanges
    module_build_id = $moduleReceipt.BuildId
    dll_sha256 = $files["TurboMCP/$binaryPath"].sha256
    archive = "$label.zip"
    archive_sha256 = $zipHash
    files = $files
}
if ($engineIdentity.distribution -eq 'installed-launcher') {
    $manifest.engine_changelist = $engineIdentity.changelist
    $manifest.engine_build_id = $engineIdentity.build_id
} else {
    $manifest.engine_commit = $engineIdentity.commit
}
Write-PackageJson $manifest (Join-Path $delivery 'manifest.json')
# A same-volume directory move exposes both verified files and refuses an existing destination.
$artifactBoundary = (Assert-OrdinaryItem $artifactRoot).FullName
$stagePath = (Assert-OrdinaryItem $stage).FullName
$deliveryPath = (Assert-OrdinaryItem $delivery).FullName
$destinationPath = [IO.Path]::GetFullPath($destination)
if ([IO.Path]::GetDirectoryName($destinationPath) -ne $artifactBoundary -or
    [IO.Path]::GetDirectoryName($stagePath) -ne $artifactBoundary -or
    [IO.Path]::GetDirectoryName($deliveryPath) -ne $stagePath) {
    throw 'Package delivery leaves the owned artifact directory'
}
[IO.Directory]::Move($deliveryPath, $destinationPath)
# The stage holds a full copy of the plugin and its build. A failed run keeps it for the investigation.
Remove-Item -LiteralPath $stagePath -Recurse -Force -ErrorAction Continue
Write-Output "PASS: package $destination"
Write-Output "SHA-256: $zipHash"
