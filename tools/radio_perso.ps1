<#
Radio personnalisee pour GTA Vice City Stories 20th Anniversary Edition.

MODE 1 - Lecteur MP3 (recommande, comme Vice City PC) :
  Copie tous les .mp3 d'un dossier dans <jeu>\mp3. En jeu, une station
  "lecteur MP3" apparait en plus des radios normales.
    .\radio_perso.ps1 -Lecteur "C:\Users\moi\Music\MaPlaylist"

MODE 2 - Remplacer une station existante par UN fichier MP3 :
    .\radio_perso.ps1 -Station FLASH -Fichier "C:\chemin\mon_mix.mp3"
  Stations : EMOTION ESPANT FLASH FRESH PARADISE VCFL VCPR VROCK WAVE
  L'original est sauvegarde dans _backup_original\Audio et le cache audio
  (Audio\sound.cache) est supprime pour que le jeu recalcule la duree.

RESTAURER :
    .\radio_perso.ps1 -Restaurer          (stations d'origine + vide le dossier mp3)
#>
param(
    [string]$Lecteur,
    [ValidateSet('EMOTION','ESPANT','FLASH','FRESH','PARADISE','VCFL','VCPR','VROCK','WAVE')]
    [string]$Station,
    [string]$Fichier,
    [switch]$Restaurer,
    [string]$GameDir = (Resolve-Path (Join-Path $PSScriptRoot '..\..')).Path
)
$ErrorActionPreference = 'Stop'

if (-not (Test-Path (Join-Path $GameDir 'gta_vcs.exe'))) {
    throw "gta_vcs.exe introuvable dans '$GameDir'. Utilisez -GameDir."
}
$audio  = Join-Path $GameDir 'Audio'
$mp3Dir = Join-Path $GameDir 'mp3'
$backup = Join-Path $GameDir '_backup_original\Audio'
$cache  = Join-Path $audio 'sound.cache'

function Get-AsciiName([string]$name) {
    # Le jeu ouvre les fichiers avec des API ANSI : on retire accents et caracteres speciaux.
    $n = $name.Normalize([Text.NormalizationForm]::FormD)
    $sb = New-Object Text.StringBuilder
    foreach ($c in $n.ToCharArray()) {
        $cat = [Globalization.CharUnicodeInfo]::GetUnicodeCategory($c)
        if ($cat -eq 'NonSpacingMark') { continue }
        if ([int]$c -lt 128 -and $c -match '[A-Za-z0-9 _\-\.\(\)]') { [void]$sb.Append($c) } else { [void]$sb.Append('_') }
    }
    ($sb.ToString() -replace '_+', '_').Trim()
}

if ($Restaurer) {
    if (Test-Path $backup) {
        Get-ChildItem $backup -Filter *.MP3 | ForEach-Object {
            Copy-Item $_.FullName (Join-Path $audio $_.Name) -Force
            Write-Host "Station restauree : $($_.Name)"
        }
        if (Test-Path $cache) { Remove-Item $cache -Force; Write-Host 'Cache audio supprime (sera recree).' }
    }
    if (Test-Path $mp3Dir) {
        Get-ChildItem $mp3Dir -File | Where-Object { $_.Extension -in '.mp3', '.lnk' } | Remove-Item -Force
        Write-Host 'Dossier mp3 vide.'
    }
    return
}

if ($Lecteur) {
    if (-not (Test-Path $Lecteur -PathType Container)) { throw "Dossier introuvable : $Lecteur" }
    New-Item -ItemType Directory -Force $mp3Dir | Out-Null
    $files = Get-ChildItem $Lecteur -Filter *.mp3 -File
    if (-not $files) { throw "Aucun .mp3 dans $Lecteur" }
    $i = 0
    foreach ($f in $files) {
        $i++
        $dest = Join-Path $mp3Dir ('{0:D3} - {1}' -f $i, (Get-AsciiName $f.Name))
        Copy-Item $f.FullName $dest -Force
        Write-Host "+ $(Split-Path $dest -Leaf)"
    }
    Write-Host "`n$i morceau(x) copie(s) dans $mp3Dir"
    Write-Host 'En jeu : montez dans un vehicule et faites defiler les radios jusqu''au lecteur MP3.'
    return
}

if ($Station) {
    if (-not $Fichier -or -not (Test-Path $Fichier -PathType Leaf)) { throw 'Indiquez -Fichier <chemin.mp3>.' }
    $target = Join-Path $audio "$Station.MP3"
    New-Item -ItemType Directory -Force $backup | Out-Null
    $bak = Join-Path $backup "$Station.MP3"
    if (-not (Test-Path $bak)) { Copy-Item $target $bak; Write-Host "Original sauvegarde : $bak" }
    Copy-Item $Fichier $target -Force
    if (Test-Path $cache) { Remove-Item $cache -Force; Write-Host 'Cache audio supprime (sera recree au lancement).' }
    Write-Host "Station $Station remplacee par $(Split-Path $Fichier -Leaf)"
    return
}

Get-Help $PSCommandPath -Detailed
