[CmdletBinding()]
param([string]$Index = 'D:\Wu\frozen-index\index.bin')

$ErrorActionPreference = 'Stop'
if (-not (Test-Path -LiteralPath $Index)) { throw "Missing snapshot: $Index" }

# Independent read-only QFINDX12 parser. This deliberately implements only
# the three plain-name predicates used below. It does not call wsab or product
# search code. `png` reports both literal and subsequence counts because the
# application's automatic fuzzy setting affects that query's semantics.
Add-Type -TypeDefinition @'
using System;
using System.IO;
using System.IO.MemoryMappedFiles;
using System.Text;

public static class RawQueryTotals {
  static ulong U64(BinaryReader r) { return r.ReadUInt64(); }
  static uint U32(BinaryReader r) { return r.ReadUInt32(); }
  static string Name(byte[] names, uint offset) {
    long chunk = ((long)offset) >> 18;
    int within = (int)(offset & 0x3ffff);
    int at = checked((int)(chunk * 0x40010L + within));
    int first = names[at++];
    int length;
    if (first < 0x80) length = first;
    else length = ((first & 0x7f) << 8) | names[at++];
    at++; // stored trailing sentinel byte
    return Encoding.UTF8.GetString(names, at, length);
  }
  static bool Subsequence(string value, string term) {
    int p = 0;
    for (int i = 0; i < value.Length && p < term.Length; i++)
      if (char.ToUpperInvariant(value[i]) == char.ToUpperInvariant(term[p])) p++;
    return p == term.Length;
  }
  public static string Run(string path) {
    using (var fs = new FileStream(path, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
    using (var r = new BinaryReader(fs, Encoding.UTF8, true)) {
      string magic = Encoding.ASCII.GetString(r.ReadBytes(8));
      if (magic != "QFINDX12") throw new InvalidDataException("unsupported snapshot magic: " + magic);
      uint version = U32(r), headerBytes = U32(r); ulong epoch = U64(r);
      uint volumeCount = U32(r), rootCount = U32(r); ulong slots = U64(r), live = U64(r);
      ulong nameChunks = U64(r), nameUsed = U64(r), namesOffset = U64(r), scanOffset = U64(r);
      ulong linksOffset = U64(r), timesOffset = U64(r), createdOffset = U64(r), priorOffset = U64(r);
      ulong tableCount = U64(r), tablesOffset = U64(r), attachmentOffset = U64(r), attachmentBytes = U64(r);
      ulong endOffset = U64(r); uint endMarker = U32(r), pad = U32(r);
      if (version != 12 || slots > Int32.MaxValue || nameChunks > Int32.MaxValue)
        throw new InvalidDataException("unsupported or oversized snapshot");
      byte[] scan = new byte[checked((int)(slots * 9))];
      fs.Position = checked((long)scanOffset);
      int read = 0; while (read < scan.Length) { int n = fs.Read(scan, read, scan.Length - read); if (n == 0) throw new EndOfStreamException(); read += n; }
      byte[] names = new byte[checked((int)(nameChunks * 0x40010UL))];
      fs.Position = checked((long)namesOffset);
      read = 0; while (read < names.Length) { int n = fs.Read(names, read, names.Length - read); if (n == 0) throw new EndOfStreamException(); read += n; }
      long a = 0, pngLiteral = 0, pngSubseq = 0, ini = 0;
      for (int id = 0; id < (int)slots; id++) {
        int at = id * 9;
        uint no = BitConverter.ToUInt32(scan, at);
        byte flags = scan[at + 8];
        if ((flags & 2) != 0) continue;
        string name = Name(names, no);
        if (name.IndexOf("a", StringComparison.OrdinalIgnoreCase) >= 0) a++;
        if (name.IndexOf("png", StringComparison.OrdinalIgnoreCase) >= 0) pngLiteral++;
        if (Subsequence(name, "png")) pngSubseq++;
        if (name.IndexOf(".ini", StringComparison.OrdinalIgnoreCase) >= 0) ini++;
      }
      return String.Format("HEADER version={0} slots={1} live={2} names={3}\r\nRAW a_literal={4} png_literal={5} png_subsequence={6} ini_literal={7}\r\nNOTE counts scan each live entry's own name only; hidden/excluded rules and fuzzy-mode selection are not inferred from the snapshot.", version, slots, live, nameChunks, a, pngLiteral, pngSubseq, ini);
    }
  }
}
'@

[RawQueryTotals]::Run((Resolve-Path -LiteralPath $Index).Path)
