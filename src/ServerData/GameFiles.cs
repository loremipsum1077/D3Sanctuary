using System.Numerics;
using System.Text;

namespace Sanctuary.Data;

// Only the plain directory in a 2.7.7 CPK is read. Names are display data,
// never output paths. Preserve the ordinal and all providers of a name.
public static class GameFiles
{
    public static string Location(ConsoleInventory inventory, Archive archive) =>
        Path.Combine(archive.Source == "Base" ? inventory.Root : inventory.Update,
            archive.Source == "Patch" ? "Update/CPKs" : "CPKs", archive.File);

    public static string[] DirectoryNames(string file, CancellationToken token)
    {
        InvalidDataException Bad() => new($"Cannot read the game directory in {Path.GetFileName(file)}. Check the unpacked 2.7.7 game and update.");
        using var reader = new BinaryReader(File.OpenRead(file));
        var stream = reader.BaseStream;
        if (stream.Length < 72 || reader.ReadUInt32() != 0xA1B2C3D4) throw Bad();
        var version = reader.ReadUInt32();
        var expanded = reader.ReadInt64();
        var flags = reader.ReadUInt32();
        int Read(int max)
        {
            int value = reader.ReadInt32();
            return value >= 0 && value <= max ? value : throw Bad();
        }
        int count = Read(1_000_000), locations = Read(4_000_000), sectors = Read(int.MaxValue);
        int entryBits = 64 + Read(64) + Read(64) + Read(64), locationBits = Read(64);
        stream.Position = 60;
        if (version is not (6 or 7) || expanded < 0 || expanded > 1L << 42) throw Bad();
        int block = version == 6 ? 65536 : Read(1 << 24);
        int chunk = version == 6 ? 16384 : Read(1 << 24);
        long end = (flags & 8) != 0 ? sectors : (long)sectors * block;
        if (chunk == 0 || end > stream.Length || end > 128 << 20) throw Bad();
        static long Bytes(long n, int bits) => (n * bits + 7) / 8;
        long offsets = (version == 6 ? 64 : 72) + Bytes(count, entryBits) + Bytes(locations, locationBits);
        if ((flags & 2) != 0)
        {
            long chunks = (stream.Length - end + chunk - 1) / chunk;
            if (chunks > int.MaxValue) throw Bad();
            offsets += Bytes(chunks, locationBits) + Bytes((expanded + chunk - 1) / chunk,
                32 - BitOperations.LeadingZeroCount((uint)chunks));
        }
        int start = 4 * count;
        if (offsets + start > end) throw Bad();
        stream.Position = offsets;
        var directory = new byte[end - offsets];
        stream.ReadExactly(directory);
        var names = new string[count];
        long budget = 2 * end;
        for (int i = 0; i < count; i++)
        {
            if ((i & 1023) == 0) token.ThrowIfCancellationRequested();
            int offset = System.Buffers.Binary.BinaryPrimitives.ReadInt32LittleEndian(directory.AsSpan(i * 4));
            if (offset < 0 || offset >= directory.Length - start) throw Bad();
            var name = directory.AsSpan(start + offset);
            int length = name[..Math.Min(name.Length, 2048)].IndexOf((byte)0);
            if (length <= 0 || (budget -= length) < 0) throw Bad();
            names[i] = Encoding.Latin1.GetString(name[..length]).Replace('\\', '/');
        }
        return names;
    }

    // A loose definition carries its own ID after the 16-byte SNO header.
    public static Dictionary<string, FileInfo> Definitions(ConsoleInventory inventory, CancellationToken token)
    {
        if (inventory.Loose) return LooseFiles.Read(inventory.Selected, token);
        var result = new Dictionary<string, FileInfo>();
        var groups = Enumerable.Range(1, 69).ToDictionary(i => ConsoleIndex.Category(i).Replace(" ", ""), i => i,
            StringComparer.OrdinalIgnoreCase);
        foreach (var root in new[] { inventory.Selected, inventory.Root, inventory.Update }.Distinct(StringComparer.OrdinalIgnoreCase))
        foreach (var sub in new[] { "metadata", "definitions" })
        {
            var folder = Path.Combine(root, sub);
            if (!Directory.Exists(folder)) continue;
            foreach (var category in Directory.EnumerateDirectories(folder))
            {
                if (!groups.TryGetValue(Path.GetFileName(category), out var group)) continue;
                foreach (var file in Directory.EnumerateFiles(category))
                {
                    token.ThrowIfCancellationRequested();
                    using var reader = new BinaryReader(File.OpenRead(file));
                    if (reader.BaseStream.Length < 20 || reader.ReadUInt32() != 0xDEADBEEF) continue;
                    reader.BaseStream.Position = 16;
                    int id = reader.ReadInt32();
                    if (id < 0) continue;
                    var key = $"sno.{group}/{id}";
                    if (result.TryGetValue(key, out var prior) && prior.DirectoryName == category)
                        throw new InvalidDataException($"Two loose files define {key}. Check {category}.");
                    result[key] = new FileInfo(file);
                }
            }
        }
        return result;
    }
}
