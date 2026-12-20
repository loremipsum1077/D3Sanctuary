using System.Text.Json;
using System.Text.RegularExpressions;

namespace Sanctuary.Data;

public record Entry(string Key, string Owner, string Preview, string? Replaces, string? Resource = null)
{
    internal byte[]? Definition { get; init; }
}
public record PackChoice(string File, bool Enabled);
public record Pack(string File, string Name, List<Entry> Entries, string? Error);
public record Layer(Pack Pack, bool Enabled);
public record Resolution(List<Layer> Layers, Dictionary<string, List<Entry>> Providers)
{
    public Dictionary<string, Entry> Winners { get; } = Providers.ToDictionary(k => k.Key, k => k.Value[0]);
    public int Overrides => Providers.Count(pair => pair.Value.Count > 1);
    public int Enabled => Layers.Count(l => l.Enabled);
}

public static class Catalog
{
    static string Name(string? text) => text != null && Regex.IsMatch(text, @"\A[a-zA-Z0-9][a-zA-Z0-9_.-]{0,127}\z")
        ? text : throw new InvalidDataException("Use simple letters, digits, underscores, dots and hyphens for pack names and IDs.");

    static void Unique(JsonElement element)
    {
        if (element.ValueKind == JsonValueKind.Object)
        {
            var seen = new HashSet<string>();
            foreach (var prop in element.EnumerateObject())
            {
                if (!seen.Add(prop.Name)) throw new InvalidDataException("Duplicate JSON key in a pack.");
                Unique(prop.Value);
            }
        }
        if (element.ValueKind == JsonValueKind.Array)
            foreach (var item in element.EnumerateArray()) Unique(item);
        if (element.ValueKind == JsonValueKind.Number && !double.IsFinite(element.GetDouble()))
            throw new InvalidDataException("Pack numbers must be finite.");
    }

    static Pack Parse(string path)
    {
        var records = new Dictionary<string, Entry>();
        var folder = Path.GetDirectoryName(path)!;
        try
        {
            using var doc = JsonDocument.Parse(File.ReadAllText(path));
            var root = doc.RootElement;
            Unique(root);
            var owner = Name(root.GetProperty("pack").GetString());
            var datasets = root.GetProperty("datasets").EnumerateObject();
            if (root.GetProperty("schema").GetInt32() != 1
                || root.EnumerateObject().Count() != 3 || !datasets.Any()) throw new JsonException();
            foreach (var category in datasets)
            {
                if (!category.Value.EnumerateObject().Any()) throw new JsonException();
                foreach (var pair in category.Value.EnumerateObject())
                {
                    var key = Name(category.Name) + "/" + Name(pair.Name);
                    var entry = pair.Value;
                    var replaces = entry.TryGetProperty("replaces", out var prior);
                    var replacement = replaces ? Name(prior.GetString()) : null;
                    if (entry.EnumerateObject().Count() != (replaces ? 2 : 1)) throw new JsonException();
                    string preview; string? resource = null;
                    if (entry.TryGetProperty("value", out var value)) preview = value.GetRawText();
                    else
                    {
                        var relative = entry.GetProperty("file").GetString() ?? "";
                        resource = folder;
                        foreach (var part in relative.Split('/'))
                        {
                            resource = Path.Combine(resource, Name(part));
                                if (!Path.Exists(resource)) throw new InvalidDataException($"{key} needs the missing file {relative}.");
                            if (File.GetAttributes(resource).HasFlag(FileAttributes.ReparsePoint)) throw new JsonException();
                        }
                            if (!File.Exists(resource) || new FileInfo(resource).Length == 0)
                                throw new InvalidDataException($"{key} needs a nonempty file at {relative}.");
                        preview = "File  ·  " + relative;
                    }
                    records[key] = new(key, owner, preview, replacement, resource)
                    {
                        Definition = resource == null ? PackDefinition.Compile(key, value) : null
                    };
                }
            }
            return new(Path.GetFileName(path), owner, records.Values.ToList(), null);
        }
        catch (Exception e) when (e is JsonException or InvalidOperationException or KeyNotFoundException or FormatException or IOException)
        {
            throw new InvalidDataException($"Check {Path.GetFileName(path)}. Expected a schema 1 pack with unique names and valid resources.");
        }
    }

    public static List<Layer> Discover(DataConfig plan)
    {
        if (plan.Packs == "") return [];
        if (!Path.IsPathFullyQualified(plan.Packs) || !Directory.Exists(plan.Packs))
            throw new InvalidDataException("Choose a folder of JSON packs or clear the selection.");
        var files = Directory.EnumerateFiles(plan.Packs, "*.json")
            .ToDictionary(f => Path.GetFileName(f), StringComparer.Ordinal);
        var layers = new List<Layer>();
        void Add(string file, bool enabled)
        {
            try
            {
                if (!files.Remove(file, out var path)) throw new InvalidDataException($"{file} is missing.");
                layers.Add(new(Parse(path), enabled));
            }
            catch (Exception e) when (e is InvalidDataException or IOException or UnauthorizedAccessException)
            {
                layers.Add(new(new(file, file, [], e.Message), enabled));
            }
        }
        foreach (var choice in plan.PackOrder) Add(choice.File, choice.Enabled);
        // Legacy folders load in filename order, so the last file has highest priority.
        foreach (var file in files.Keys.OrderDescending(StringComparer.Ordinal).ToArray())
            Add(file, plan.PackOrder.Length == 0);
        if (layers.Count == 0) throw new InvalidDataException("No JSON packs found. Select another folder or clear it.");
        return layers;
    }

    public static Resolution Resolve(DataConfig plan) => Resolve(Discover(plan), plan.PackOrder.Length == 0);

    public static Resolution Resolve(List<Layer> layers, bool strict = false)
    {
        var owners = new HashSet<string>();
        var providers = new Dictionary<string, List<Entry>>();
        foreach (var layer in layers.Where(l => l.Enabled))
        {
            var pack = layer.Pack;
            if (pack.Error != null) throw new InvalidDataException(pack.Error + " Disable it or correct the file.");
            if (!owners.Add(pack.Name)) throw new InvalidDataException($"Two enabled packs use the name {pack.Name}. Disable one.");
            foreach (var entry in pack.Entries)
            {
                if (!providers.TryGetValue(entry.Key, out var chain)) providers[entry.Key] = chain = [];
                chain.Add(entry);
            }
        }
        if (strict)
        {
            foreach (var chain in providers.Values)
                for (var i = 0; i < chain.Count; i++)
                    if (chain[i].Replaces != (i + 1 < chain.Count ? chain[i + 1].Owner : null))
                        throw new InvalidDataException($"Conflict at {chain[i].Key}. Check replaces or set priority in Data Packs.");
        }
        return new(layers, providers);
    }

    public static List<Entry> Load(string folder) =>
        Resolve(new DataConfig { Packs = folder }).Winners.Values.OrderBy(r => r.Key).ToList();
}
