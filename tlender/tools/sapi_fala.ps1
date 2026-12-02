# Reference speech for the lip sync tests (plan item I16): a sentence spoken by the Windows pt-BR voice into a WAV
# (16 kHz, 16 bit, mono) and the times of its phonemes and visemes as the synthesizer reports them, into a text file:
#   ph <start ms> <duration ms> <phoneme>      (System.Speech PhonemeReached)
#   vi <start ms> <duration ms> <SAPI viseme>  (VisemeReached, 0..21)
# The times are the reference the alignment of lipsync.c is measured against (tests/test_lipsync.c).
# Use: powershell -ExecutionPolicy Bypass -File tools\sapi_fala.ps1 -Text "..." -Out tests\data\lipsync\frase1
param(
    [Parameter(Mandatory = $true)][string]$Text,
    [Parameter(Mandatory = $true)][string]$Out,
    [string]$Voice = "Microsoft Maria Desktop",
    [int]$Rate = 0
)
Add-Type -AssemblyName System.Speech
$synth = New-Object System.Speech.Synthesis.SpeechSynthesizer
$synth.SelectVoice($Voice)
$synth.Rate = $Rate
$fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(16000, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
$lines = New-Object System.Collections.Generic.List[string]
$lines.Add("text " + $Text)
$lines.Add("voice " + $Voice)
$ph = Register-ObjectEvent -InputObject $synth -EventName PhonemeReached -Action {
    $e = $Event.SourceEventArgs
    $Event.MessageData.Add(("ph {0} {1} {2}" -f [int]$e.AudioPosition.TotalMilliseconds, [int]$e.Duration.TotalMilliseconds, $e.Phoneme))
} -MessageData $lines
$vi = Register-ObjectEvent -InputObject $synth -EventName VisemeReached -Action {
    $e = $Event.SourceEventArgs
    $Event.MessageData.Add(("vi {0} {1} {2}" -f [int]$e.AudioPosition.TotalMilliseconds, [int]$e.Duration.TotalMilliseconds, $e.Viseme))
} -MessageData $lines
$wav = $Out + ".wav"
$synth.SetOutputToWaveFile($wav, $fmt)
$p = $synth.SpeakAsync($Text)
while (-not $p.IsCompleted) { Start-Sleep -Milliseconds 50 }
Start-Sleep -Milliseconds 300
$synth.SetOutputToNull()
Unregister-Event -SourceIdentifier $ph.Name
Unregister-Event -SourceIdentifier $vi.Name
$synth.Dispose()
$utf8 = New-Object System.Text.UTF8Encoding($false)
[System.IO.File]::WriteAllLines($Out + ".txt", $lines, $utf8)
Write-Output ("{0}: {1} linhas, {2} bytes de audio" -f $Out, $lines.Count, (Get-Item $wav).Length)
