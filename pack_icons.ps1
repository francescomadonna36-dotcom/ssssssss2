$ErrorActionPreference = "Stop"
$src = Join-Path $PSScriptRoot "armi"
$h = Join-Path $PSScriptRoot "rr_weapon_icons.h"
$c = Join-Path $PSScriptRoot "rr_weapon_icons.c"
if (-not (Test-Path $src)) { Write-Host "no armi folder, skipping"; exit 0 }

$files = @(Get-ChildItem $src -Filter *.png | Sort-Object Name)
if ($files.Count -eq 0) { Write-Host "armi folder empty, skipping"; exit 0 }

$hdr = @(
    "#pragma once",
    "typedef struct { const char* key; const unsigned char* data; unsigned size; } RR_ICON;",
    "extern const RR_ICON rr_weapon_icons[];",
    "extern const int rr_weapon_icon_count;"
)
Set-Content -Path $h -Value $hdr -Encoding Ascii

$out = New-Object System.Text.StringBuilder
[void]$out.AppendLine('#include "rr_weapon_icons.h"')
$entries = New-Object System.Collections.Generic.List[string]
$i = 0
foreach ($f in $files) {
    $key = ($f.BaseName.ToLower() -replace "[_ \-]", "")
    $bytes = [IO.File]::ReadAllBytes($f.FullName)
    if ($bytes.Length -eq 0) { $bytes = [byte[]](0) }
    [void]$out.AppendLine("static const unsigned char icon_$i[] = {")
    $row = New-Object System.Text.StringBuilder
    for ($k = 0; $k -lt $bytes.Length; $k++) {
        [void]$row.Append("0x").Append($bytes[$k].ToString("X2")).Append(",")
        if ((($k + 1) % 20) -eq 0) {
            [void]$out.AppendLine("    " + $row.ToString())
            [void]$row.Clear()
        }
    }
    if ($row.Length -gt 0) { [void]$out.AppendLine("    " + $row.ToString()) }
    [void]$out.AppendLine("};")
    $entries.Add("    { `"$key`", icon_$i, (unsigned)sizeof(icon_$i) },")
    $i++
}
[void]$out.AppendLine("const RR_ICON rr_weapon_icons[] = {")
foreach ($e in $entries) { [void]$out.AppendLine($e) }
[void]$out.AppendLine("};")
[void]$out.AppendLine("const int rr_weapon_icon_count = $i;")
[IO.File]::WriteAllText($c, $out.ToString(), (New-Object System.Text.ASCIIEncoding))
Write-Host "packed $i icons"