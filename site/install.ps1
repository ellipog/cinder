# Installs Cinder from its latest release on GitHub, into %LOCALAPPDATA%\Cinder:
#
#   irm https://cinder.moe/install.ps1 | iex
#
# Needs PowerShell 5.1 or later. CINDER_RELEASE_BASE replaces the download
# address, for tests.

& {
    $ErrorActionPreference = 'Stop'
    $ProgressPreference = 'SilentlyContinue'

    # The HTTP status of downloading $Url to $Path.
    function Get-CinderFile([string]$Url, [string]$Path) {
        try {
            Invoke-WebRequest -Uri $Url -OutFile $Path -UseBasicParsing -UserAgent 'cinder-installer'
            return 200
        } catch {
            $response = $_.Exception.Response
            if ($null -ne $response -and $null -ne $response.StatusCode) {
                return [int]$response.StatusCode
            }
            throw "Couldn't download ${Url}: $($_.Exception.Message)"
        }
    }

    $tmp = $null
    try {
        if ($PSVersionTable.PSVersion.Major -lt 5) {
            throw 'Cinder needs PowerShell 5.1 or later.'
        }
        if ($PSVersionTable.PSEdition -eq 'Core' -and -not $IsWindows) {
            throw 'On Linux and macOS, run this instead: curl -fsSL https://cinder.moe/install.sh | sh'
        }
        [Net.ServicePointManager]::SecurityProtocol = [Net.ServicePointManager]::SecurityProtocol -bor [Net.SecurityProtocolType]::Tls12

        $base = 'https://github.com/ellipog/cinder/releases/latest/download'
        if ($env:CINDER_RELEASE_BASE) {
            $base = $env:CINDER_RELEASE_BASE.TrimEnd('/')
        }

        # The machine's own processor, also from a 32-bit or emulated PowerShell.
        $machine = (Get-ItemProperty 'HKLM:\SYSTEM\CurrentControlSet\Control\Session Manager\Environment' -ErrorAction SilentlyContinue).PROCESSOR_ARCHITECTURE
        if (-not $machine) {
            $machine = $env:PROCESSOR_ARCHITECTURE
        }
        switch ($machine) {
            'AMD64' { $arch = 'x86_64' }
            'ARM64' { $arch = 'arm64' }
            default { throw "Cinder doesn't support $machine processors." }
        }
        $asset = "cinder-windows-$arch.exe"

        $tmp = Join-Path ([IO.Path]::GetTempPath()) ('cinder-' + [guid]::NewGuid().ToString('N'))
        New-Item -ItemType Directory -Path $tmp | Out-Null
        $sums = Join-Path $tmp 'SHA256SUMS'
        $exe = Join-Path $tmp $asset

        Write-Host "Downloading $base/SHA256SUMS"
        $code = Get-CinderFile "$base/SHA256SUMS" $sums
        if ($code -eq 404) {
            throw "No Cinder release found at $base."
        }
        if ($code -ne 200) {
            throw "Couldn't download $base/SHA256SUMS (HTTP $code)."
        }
        $want = $null
        foreach ($line in Get-Content -LiteralPath $sums) {
            $parts = $line.Trim() -split '\s+'
            if ($parts.Count -eq 2 -and ($parts[1] -eq $asset -or $parts[1] -eq "*$asset")) {
                $want = $parts[0].ToLowerInvariant()
                break
            }
        }
        if (-not $want) {
            throw "Cinder isn't available for Windows on $arch yet."
        }

        Write-Host "Downloading $base/$asset"
        $code = Get-CinderFile "$base/$asset" $exe
        if ($code -eq 404) {
            throw "Cinder isn't available for Windows on $arch yet."
        }
        if ($code -ne 200) {
            throw "Couldn't download $base/$asset (HTTP $code)."
        }
        $got = (Get-FileHash -LiteralPath $exe -Algorithm SHA256).Hash.ToLowerInvariant()
        if ($got -ne $want) {
            throw "The download doesn't match SHA256SUMS. Nothing was installed."
        }

        & $exe install
        if ($LASTEXITCODE -ne 0) {
            throw 'Cinder did not install.'
        }
    } catch {
        Write-Host "cinder: $($_.Exception.Message)" -ForegroundColor Red
        # Run as a file, give a failing exit code. Run through iex, keep the shell open.
        if ($PSCommandPath) {
            exit 1
        }
    } finally {
        if ($tmp -and (Test-Path -LiteralPath $tmp)) {
            Remove-Item -LiteralPath (Join-Path $tmp 'SHA256SUMS'), (Join-Path $tmp "cinder-windows-$arch.exe") -Force -ErrorAction SilentlyContinue
            Remove-Item -LiteralPath $tmp -Force -ErrorAction SilentlyContinue
        }
    }
}
