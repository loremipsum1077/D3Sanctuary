using System.IO.Compression;
using System.Security.Cryptography;
using System.Text.Json;

namespace Sanctuary.Data;

// Each source can be repaired independently. The inputs stay in place.
public sealed class Preparation(string home)
{
    static string Hash(string path)
    {
        using var file = File.OpenRead(path);
        return Convert.ToHexString(SHA256.HashData(file));
    }

    public string Folder => Path.Combine(home, "prepared");
    public bool Current(string name, byte[] bytes)
    {
        var file = Path.Combine(Folder, name);
        return File.Exists(file) && new FileInfo(file).Length == bytes.Length &&
            Hash(file) == Convert.ToHexString(SHA256.HashData(bytes));
    }

    static object Stamp(string path)
    {
        var file = new FileInfo(path);
        return new { file.FullName, file.Length, Modified = file.LastWriteTimeUtc.Ticks };
    }

    // Gameplay definitions already supplied as ordinary files can be built
    // directly into the local catalog. Keep large media categories linked.
    static object BuildDefinition(string key, FileInfo info, CancellationToken token)
    {

        var group = int.Parse(key.AsSpan(4, key.IndexOf('/') - 4));
        byte[]? payload = null;
        if (group is 1 or 2 or 3 or 4 or 10 or 15 or 17 or 20 or 21 or 22 or 24 or 25 or 28 or 29
            or 31 or 33 or 34 or 39 or 43 or 48 or 49 or 51 or 52 or 56 or 58 or 64)
        {
            using var input = info.OpenRead();
            using var packed = new MemoryStream();
            using (var stream = new GZipStream(packed, CompressionLevel.Fastest, true))
            {
                var buffer = new byte[32768];
                int n;
                while ((n = input.Read(buffer)) != 0)
                {
                    token.ThrowIfCancellationRequested();
                    stream.Write(buffer, 0, n);
                }
            }
            payload = packed.ToArray();
        }
        return new { info.FullName, info.Length, Modified = info.LastWriteTimeUtc.Ticks, Gzip = payload };
    }

    public static byte[] ConsoleData(DataConfig plan, out string detail, CancellationToken token = default, Action<byte[]>? manifest = null)
    {
        var inventory = plan.Platform == "None" ? null : Sources.InspectConsole(plan);
        var path = plan.ConsoleIndex != "" ? plan.ConsoleIndex : inventory?.FindIndex() ?? "";
        Dictionary<int, int> unlisted = [];
        Dictionary<string, string> records = path == "" ? [] : ConsoleIndex.Read(path, out unlisted);
        var archives = new List<object>();
        long entries = 0;
        Dictionary<string, FileInfo> definitions = [];
        if (inventory != null)
        {
            foreach (var archive in inventory.Files)
            {
                token.ThrowIfCancellationRequested();
                var file = GameFiles.Location(inventory, archive);
                var names = GameFiles.DirectoryNames(file, token);
                entries += names.Length;
                if (entries > 4_000_000) throw new InvalidDataException("Too many files in this game folder.");
                archives.Add(new { archive.Source, File = Stamp(file), Names = names });
            }
            definitions = GameFiles.Definitions(inventory, token);
        }
        detail = inventory == null ? "Reference only" : $"{inventory.Platform}  ·  {entries:N0} file entries  ·  {definitions.Count:N0} loose definitions";
        if (inventory?.Loose == true) detail = $"Loose data  ·  {definitions.Count:N0} files  ·  {definitions.Keys.Select(LooseFiles.Id).Distinct().Count():N0} IDs";
        detail += records.Count == 0 ? "  ·  No ID index" : $"  ·  {records.Count:N0} indexed records";
        token.ThrowIfCancellationRequested();
        if (manifest != null) manifest(ProviderManifest.Console(plan.Platform, records, definitions));
        return JsonSerializer.SerializeToUtf8Bytes(new { Schema = 2, plan.Platform, Selected = inventory?.Selected, Archives = archives,
            Definitions = definitions.ToDictionary(d => d.Key, d => BuildDefinition(d.Key, d.Value, token)),
            Index = path, Records = records, Unlisted = unlisted });
    }

    public static byte[] Packs(DataConfig plan, out string detail, Action<byte[]>? manifest = null)
    {
        var data = Catalog.Resolve(plan);
        if (manifest != null) manifest(ProviderManifest.Packs(data));
        detail = $"{data.Enabled} of {data.Layers.Count} enabled  ·  {data.Winners.Count} records";
        var records = data.Winners.Values.Select(r => new
        {
            r.Key, r.Owner,
            Value = r.Resource == null ? JsonSerializer.Deserialize<JsonElement>(r.Preview) : (JsonElement?)null,
            File = r.Resource == null ? null : Stamp(r.Resource)
        });
        return JsonSerializer.SerializeToUtf8Bytes(new { Schema = 1, plan.Packs,
            Priority = data.Layers.Where(l => l.Enabled).Select(l => l.Pack.Name), Records = records });
    }

    public const string ConsoleMap = "console.d3p", PackMap = "packs.d3p";
    public const string ConsoleFile = "console.json", PackFile = "packs.json";
    public void Run(DataConfig plan, IProgress<string> progress, CancellationToken token,
        bool console = true, bool packs = true)
    {
        token.ThrowIfCancellationRequested();
        if (console && (plan.Platform != "None" || plan.ConsoleIndex != ""))
        {
            progress.Report(plan.Platform == "Loose" ? "Building gameplay records and linking media…" : "Building the game file list and indexing loose definitions…");
            byte[] map = [];
            Publish(ConsoleFile, ConsoleData(plan, out _, token, bytes => map = bytes), token);
            Publish(ConsoleMap, map, token);
        }
        else if (console) Publish(ConsoleMap, ProviderManifest.Empty, token);
        token.ThrowIfCancellationRequested();
        if (packs && plan.Packs != "")
        {
            progress.Report("Resolving enabled packs and verifying custom records…");
            byte[] map = [];
            Publish(PackFile, Packs(plan, out _, bytes => map = bytes), token);
            Publish(PackMap, map, token);
        }
        else if (packs) Publish(PackMap, ProviderManifest.Empty, token);
    }

    void Publish(string name, byte[] bytes, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        if (Current(name, bytes)) return;
        Directory.CreateDirectory(Folder);
        var drive = new DriveInfo(Path.GetPathRoot(Path.GetFullPath(Folder))!);
        if (drive.AvailableFreeSpace < bytes.Length)
            throw new IOException($"Free at least {Math.Ceiling(bytes.Length / 1048576d):N0} MB on {drive.Name} and retry.");
        var path = Path.Combine(Folder, name);
        var temp = path + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllBytes(temp, bytes);
            token.ThrowIfCancellationRequested();
            if (Hash(temp) != Convert.ToHexString(SHA256.HashData(bytes)))
                throw new IOException("The prepared data failed verification. Check your drive and retry.");
            token.ThrowIfCancellationRequested();
            File.Move(temp, path, true);
        }
        finally { File.Delete(temp); }
    }
}
