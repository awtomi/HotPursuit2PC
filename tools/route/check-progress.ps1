# Was the saved progress loaded? A save holds the game's profile block (70880 bytes at guest address 0x2FC050) as it is, so
# after a restart the block in memory must equal the card's file, and it must differ from a new player's (else the save held
# no progress and the comparison would prove nothing). Used by tools/route-test.ps1.
param([Parameter(Mandatory)][string]$Card, [Parameter(Mandatory)][string]$Loaded, [Parameter(Mandatory)][string]$Fresh)
$fail = { param($t) [pscustomobject]@{ Ok = $false; Text = $t } }
foreach ($f in $Card, $Loaded, $Fresh) { if (-not (Test-Path -LiteralPath $f)) { return & $fail "missing: $(Split-Path -Leaf $f)" } }
$c = [IO.File]::ReadAllBytes($Card); $l = [IO.File]::ReadAllBytes($Loaded); $n = [IO.File]::ReadAllBytes($Fresh)
if ($c.Length -ne 70880 -or $l.Length -ne 70880 -or $n.Length -ne 70880) { return & $fail "unexpected sizes: card $($c.Length), loaded $($l.Length), new $($n.Length)" }
$notLoaded = 0; $progress = 0
for ($i = 0; $i -lt $c.Length; $i++) {
  if ($c[$i] -ne $l[$i]) { $notLoaded++ }
  if ($c[$i] -ne $n[$i]) { $progress++ }
}
if (-not $progress) { return & $fail 'the save holds a new player''s profile: nothing to check' }
if ($notLoaded) { return & $fail "the loaded profile differs from the save in $notLoaded bytes" }
[pscustomobject]@{ Ok = $true; Text = "loaded profile = save (70880 bytes); the save differs from a new profile in $progress bytes" }
