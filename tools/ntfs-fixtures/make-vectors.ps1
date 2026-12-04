# Test vectors for the NTFS driver's decompressors, made by Windows' own
# compressor (ntdll's RtlCompressBuffer): LZNT1 (compressed NTFS files) and
# XPRESS Huffman (WOF/CompactOS chunks). Each case writes NAME.in (the
# original) and NAME.lznt1 / NAME.xpress (the compressed bytes) to the
# output folder; tools/ntfs-fixtures/ntfs_tests.cpp decompresses them.
# Run on Windows:  powershell -ExecutionPolicy Bypass -File make-vectors.ps1 OUTDIR
# Only files in OUTDIR are written.
param([Parameter(Mandatory = $true)][string]$OutDir)

$ErrorActionPreference = 'Stop'
New-Item -ItemType Directory -Force $OutDir | Out-Null

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
public static class Rtl {
    [DllImport("ntdll.dll")]
    public static extern uint RtlGetCompressionWorkSpaceSize(ushort format, out uint bufferWorkspace, out uint fragmentWorkspace);
    [DllImport("ntdll.dll")]
    public static extern uint RtlCompressBuffer(ushort format, byte[] src, uint srcSize, byte[] dst, uint dstSize,
                                                uint chunkSize, out uint finalSize, byte[] workspace);
    public static byte[] Compress(ushort format, byte[] data) {
        uint ws, fs;
        RtlGetCompressionWorkSpaceSize(format, out ws, out fs);
        byte[] work = new byte[ws];
        byte[] dst = new byte[data.Length * 2 + 4096];
        uint size;
        uint status = RtlCompressBuffer(format, data, (uint)data.Length, dst, (uint)dst.Length, 4096, out size, work);
        if (status != 0) throw new Exception("RtlCompressBuffer status 0x" + status.ToString("x"));
        byte[] result = new byte[size];
        Array.Copy(dst, result, size);
        return result;
    }
}
'@

$rng = New-Object System.Random 42
function New-Case([string]$name, [byte[]]$data) {
    [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.in"), $data)
    # 0x0002 LZNT1 (standard engine), 0x0004 XPRESS Huffman; 0x0100 = maximum engine.
    [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.lznt1"), [Rtl]::Compress(0x0002, $data))
    [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.lznt1max"), [Rtl]::Compress(0x0102, $data))
    if ($data.Length -le 65536) {
        [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.xpress"), [Rtl]::Compress(0x0004, $data))
        [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.xpressmax"), [Rtl]::Compress(0x0104, $data))
    }
}

function Text([int]$n) {
    $words = 'the quick brown fox jumps over lazy dog NTFS index record cluster runlist attribute'.Split(' ')
    $sb = New-Object System.Text.StringBuilder
    while ($sb.Length -lt $n) { [void]$sb.Append($words[$rng.Next($words.Length)]).Append(' ') ; if ($rng.Next(12) -eq 0) { [void]$sb.Append("`n") } }
    return [Text.Encoding]::ASCII.GetBytes($sb.ToString().Substring(0, $n))
}
function Random([int]$n) { $b = New-Object byte[] $n; $rng.NextBytes($b); return $b }

foreach ($size in 4096, 8192, 16384, 65536) {
    New-Case "text$size" (Text $size)
    New-Case "random$size" (Random $size)
    $zeros = New-Object byte[] $size   # (all zeros is refused: STATUS_BUFFER_ALL_ZEROS)
    $zeros[$size - 1] = 1
    New-Case "zeros$size" $zeros
    $mixed = New-Object byte[] $size
    for ($i = 0; $i -lt $size; $i++) { $mixed[$i] = [byte](($i * 7 + ($i -shr 9)) -band 0xFF) }
    for ($i = 0; $i -lt $size; $i += 97) { $mixed[$i] = [byte]$rng.Next(256) }
    New-Case "mixed$size" $mixed
}
New-Case "short1" ([byte[]](65))
New-Case "short300" (Text 300)
New-Case "odd5000" (Text 5000)
# A long run (match lengths past 15 and 255+15 in XPRESS).
$run = New-Object byte[] 16384
for ($i = 0; $i -lt 16384; $i++) { if ($i -lt 3) { $run[$i] = [byte]$i } else { $run[$i] = 7 } }
New-Case "longrun16384" $run

# WOF (CompactOS) streams, as WofCompressedData holds them: a table with the
# end of every chunk but the last (32-bit, from the end of the table), then
# the chunks, XPRESS Huffman, or stored as they are when that is no smaller.
# make-images.sh puts them on a file with a WOF reparse point. NAME.wofin is
# the content, NAME.wofN the stream for chunk size N.
function New-Wof([string]$name, [byte[]]$data, [int]$chunk) {
    $chunks = [Math]::Ceiling($data.Length / $chunk)
    $parts = @()
    for ($i = 0; $i -lt $chunks; $i++) {
        $len = [Math]::Min($chunk, $data.Length - $i * $chunk)
        $piece = New-Object byte[] $len
        [Array]::Copy($data, $i * $chunk, $piece, 0, $len)
        $packed = [Rtl]::Compress(0x0004, $piece)
        if ($packed.Length -ge $len) { $packed = $piece }
        $parts += , $packed
    }
    $ms = New-Object IO.MemoryStream
    $end = 0
    for ($i = 0; $i -lt $chunks - 1; $i++) {
        $end += $parts[$i].Length
        $ms.Write([BitConverter]::GetBytes([uint32]$end), 0, 4)
    }
    foreach ($p in $parts) { $ms.Write($p, 0, $p.Length) }
    [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.wofin"), $data)
    [IO.File]::WriteAllBytes((Join-Path $OutDir "$name.wof$chunk"), $ms.ToArray())
}
$wofData = New-Object byte[] 30000
$text = Text 20000
[Array]::Copy($text, 0, $wofData, 0, 20000)
$noise = Random 10000
[Array]::Copy($noise, 0, $wofData, 20000, 10000)   # the last chunks do not compress: stored
New-Wof "wofmix" $wofData 4096
New-Wof "wofmix" $wofData 8192
New-Wof "wofmix" $wofData 16384
Write-Output "vectors written to $OutDir"
