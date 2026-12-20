using System.Text.Json;

namespace Sanctuary.Data;

// The portable subset of the launcher profile used by a Sanctuary instance.
public class DataConfig
{
    public string Platform { get; set; } = "None";
    public string Base { get; set; } = "";
    public string Update { get; set; } = "";
    public string Packs { get; set; } = "";
    public PackChoice[] PackOrder { get; set; } = [];
    public string ConsoleIndex { get; set; } = "";

    public const string Filename = "data-sources.json";
    record Document(int Schema, DataConfig Sources);

    public static DataConfig Read(string instance)
    {
        var doc = JsonSerializer.Deserialize<Document>(File.ReadAllBytes(Path.Combine(instance, Filename)));
        var config = doc?.Sources;
        if (doc?.Schema != 1 || config == null ||
            config.Platform is not ("Switch" or "PS4" or "Loose" or "None") ||
            config.Base == null || config.Update == null || config.Packs == null || config.ConsoleIndex == null ||
            config.PackOrder == null || config.PackOrder.Any(c => c == null || string.IsNullOrWhiteSpace(c.File)) ||
            config.PackOrder.Select(c => c.File).Distinct().Count() != config.PackOrder.Length)
            throw new InvalidDataException("Invalid game data configuration.");
        return config;
    }

    public void SaveSources(string instance)
    {
        Directory.CreateDirectory(instance);
        var target = Path.Combine(instance, Filename);
        var temp = target + "." + Guid.NewGuid().ToString("N") + ".tmp";
        try
        {
            File.WriteAllBytes(temp, JsonSerializer.SerializeToUtf8Bytes(new Document(1, this),
                new JsonSerializerOptions { WriteIndented = true }));
            File.Move(temp, target, true);
        }
        finally { File.Delete(temp); }
    }

    public string ConsoleSummary(CancellationToken token)
    {
        var inventory = Platform == "None" ? null : Sources.InspectConsole(this);
        var path = ConsoleIndex != "" ? ConsoleIndex : inventory?.FindIndex() ?? "";
        var detail = inventory?.Summary ?? "Reference only";
        if (inventory != null)
        {
            var count = GameFiles.Definitions(inventory, token).Count;
            detail += count > 0 ? $"  ·  {count:N0} loose files" : "  ·  Archive names only";
        }
        if (path != "") detail += $"  ·  {Sanctuary.Data.ConsoleIndex.Read(path).Count:N0} indexed";
        return detail;
    }

    public string PackSummary()
    {
        var data = Catalog.Resolve(this);
        return $"{data.Enabled} of {data.Layers.Count} enabled  ·  {data.Winners.Count} records";
    }

    // Startup needs only the provider tables. No archive names, media or
    // compressed gameplay payloads are copied to the runtime snapshot.
    public void Mount(string destination)
    {
        var inventory = Platform == "None" ? null : Sources.InspectConsole(this);
        var path = ConsoleIndex != "" ? ConsoleIndex : inventory?.FindIndex() ?? "";
        Dictionary<string, string> index = path == "" ? [] : Sanctuary.Data.ConsoleIndex.Read(path);
        Dictionary<string, FileInfo> loose = inventory == null ? [] : GameFiles.Definitions(inventory, default);
        var packs = Catalog.Resolve(this);
        Write(Preparation.ConsoleMap, ProviderManifest.Console(Platform, index, loose));
        Write(Preparation.PackMap, ProviderManifest.Packs(packs));

        void Write(string file, byte[] bytes)
        {
            using var stream = new FileStream(Path.Combine(destination, file), FileMode.CreateNew, FileAccess.Write);
            stream.Write(bytes);
        }
    }
}
