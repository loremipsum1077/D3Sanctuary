using System.Buffers.Binary;
using System.Text;

namespace Sanctuary.Data;

public record Archive(string File, string Source);
public record ConsoleInventory(string Platform, string Root, string Update, List<Archive> Files)
{
    public bool Loose => Files.Count == 0;
    public string Summary => Loose ? "Loose game definitions" : $"{Platform} layout  ·  {Files.Count(f => f.Source != "Patch")} base and {Files.Count(f => f.Source == "Patch")} patch archives";

    public string Selected { get; init; } = Root;
    public string FindIndex() => Loose ? LooseFiles.Index(Selected) ?? "" : new[] { Update, Root, Selected }.Distinct()
        .SelectMany(folder => new[] { Path.Combine(folder, "coretoc.dat"), Path.Combine(folder, "metadata", "coretoc.dat") })
        .FirstOrDefault(File.Exists) ?? "";
}

// Only read the external 2.7.7 table of contents. An ID in the index does not
// establish that the corresponding definition was loaded by the server.
public static class ConsoleIndex
{
    public static string Category(int group) => group switch
    {
        1 => "Actor", 2 => "Adventure", 3 => "AI behavior", 4 => "AI state", 5 => "Ambient sound",
        6 => "Animation", 7 => "2D animation", 8 => "Animation set", 9 => "Appearance", 10 => "Hero",
        11 => "Cloth", 12 => "Conversation", 13 => "Conversation list", 14 => "Effect group", 15 => "Encounter",
        17 => "Explosion", 18 => "Flag set", 19 => "Font", 20 => "Game balance", 21 => "Globals",
        22 => "Level area", 23 => "Light", 24 => "Marker set", 25 => "Monster", 26 => "Observer",
        27 => "Particle", 28 => "Physics", 29 => "Power", 31 => "Quest", 32 => "Rope",
        33 => "Scene", 34 => "Scene group", 35 => "Script", 36 => "Shader map", 37 => "Shaders",
        38 => "Shakes", 39 => "Skill kit", 40 => "Sound", 41 => "Sound bank", 42 => "String list",
        43 => "Surface", 44 => "Texture", 45 => "Trail", 46 => "UI", 47 => "Weather", 48 => "World",
        49 => "Recipe", 51 => "Condition", 52 => "Treasure class", 53 => "Account", 54 => "Conductor",
        55 => "Timed event", 56 => "Act", 57 => "Material", 58 => "Quest range", 59 => "Lore",
        60 => "Reverb", 61 => "Physics mesh", 62 => "Music", 63 => "Tutorial", 64 => "Boss encounter",
        65 => "Control scheme", 66 => "Accolade", 67 => "Animation tree", 68 => "Vibrations",
        69 => "Dungeon finder", _ => $"Group {group}"
    };

    public static Dictionary<string, string> Read(string path) => Read(path, out _);

    public static Dictionary<string, string> Read(string path, out Dictionary<int, int> unlisted)
    {
        const int groups = 70, header = groups * 12 + 4;
        const string bad = "Invalid console index. Select a matching 2.7.7 coretoc.dat.";
        if (!Path.IsPathFullyQualified(path) || !File.Exists(path))
            throw new InvalidDataException("Console index missing. Choose coretoc.dat again or clear the index.");
        using var stream = File.OpenRead(path);
        if (stream.Length is < header or > 64 * 1024 * 1024) throw new InvalidDataException(bad);
        var bytes = new byte[stream.Length];
        stream.ReadExactly(bytes);
        int Int(int at) => BinaryPrimitives.ReadInt32LittleEndian(bytes.AsSpan(at, 4));
        var entries = new Dictionary<string, string>();
        unlisted = [];
        var ranges = new List<(int Group, int Start, int Count)>();
        for (int group = 0; group < groups; group++)
        {
            var count = Int(group * 4);
            // The third header array gives full group counts. Missing IDs cannot be inferred.
            var total = Int(4 * (2 * groups + group));
            if (count < 0 || total < 0 || total > 1_000_000 || (total != 0 && total < count))
                throw new InvalidDataException(bad);
            if (total > count) unlisted[group] = total - count;
            if (count == 0) continue;
            var offset = Int(4 * (groups + group));
            if (offset < 0 || offset > bytes.Length - header) throw new InvalidDataException(bad);
            ranges.Add((group, header + offset, count));
        }
        ranges.Sort((a, b) => a.Start.CompareTo(b.Start));
        for (var i = 0; i < ranges.Count; i++)
        {
            var (group, start, count) = ranges[i];
            var category = Category(group);
            var end = i + 1 < ranges.Count ? ranges[i + 1].Start : bytes.Length;
            if (count > (end - start) / 12 || entries.Count + count > 1_000_000) throw new InvalidDataException(bad);
            var names = start + 12 * count;
            for (var at = start; at < names; at += 12)
            {
                var id = Int(at + 4);
                var offset = Int(at + 8);
                if (Int(at) != group || id < 0 || offset < 0 || offset >= end - names) throw new InvalidDataException(bad);
                var name = bytes.AsSpan(names + offset, Math.Min(512, end - names - offset));
                var length = name.IndexOf((byte)0);
                if (length <= 0 || !entries.TryAdd($"sno.{group}/{id}", $"{category}  ·  {Encoding.UTF8.GetString(name[..length])}"))
                    throw new InvalidDataException(bad);
            }
        }
        if (entries.Count == 0) throw new InvalidDataException(bad);
        return entries;
    }
}

public record SourceRecord(string Key, string Provider, string Label, string Detail, bool Custom, bool Overrides);

public sealed record SourceView(Resolution Custom, ConsoleInventory? Console, Dictionary<string, string> Index, string Notice)
{
    public Dictionary<int, int> Unlisted { get; init; } = [];
    public HashSet<string>? LooseIds { get; init; }
    public bool Missing(string key) => Console == null || LooseIds != null && !LooseIds.Contains(key);
    public string? ArchiveError { get; init; }
    public string Reference => Console == null ? "Reference index" : $"{Console.Platform} index";

    public static SourceView Inspect(DataConfig plan, Resolution resolution, CancellationToken token = default)
    {
        ConsoleInventory? inventory = null;
        string? archiveError = null;
        if (plan.Platform != "None")
        {
            try { inventory = Sources.InspectConsole(plan); }
            catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException)
            {
                archiveError = ex.Message;
            }
        }
        try
        {
            var path = plan.ConsoleIndex == "" ? inventory?.FindIndex() : plan.ConsoleIndex;
            if (string.IsNullOrEmpty(path)) return new(resolution, inventory, [],
                archiveError ?? "Select coretoc.dat in Data Sources to compare individual records.");
            var index = ConsoleIndex.Read(path, out var unlisted);
            var looseIds = inventory?.Loose == true
                ? LooseFiles.Read(inventory.Selected, token).Keys.Select(LooseFiles.Id).ToHashSet() : null;
            var overlaps = resolution.Winners.Keys.Count(index.ContainsKey);
            var source = inventory == null ? "Reference only" : $"{inventory.Platform} index";
            return new(resolution, inventory, index, $"{source}  ·  Indexed {index.Count:N0}  /  " +
                $"Custom {resolution.Winners.Count:N0}  /  IDs replaced {overlaps:N0}")
                { Unlisted = unlisted, ArchiveError = archiveError, LooseIds = looseIds };
        }
        catch (Exception ex) when (ex is IOException or InvalidDataException or UnauthorizedAccessException or ArgumentException)
        {
            return new(resolution, inventory, [], ex.Message) { ArchiveError = archiveError };
        }
    }

    public IEnumerable<SourceRecord> Records(bool includeCustom, bool includeConsole, bool overridesOnly,
        string term = "", string prefix = "", bool? indexed = null)
    {
        bool Matches(string value) => value.Contains(term, StringComparison.OrdinalIgnoreCase);
        if (includeCustom)
            foreach (var (key, chain) in Custom.Providers)
            {
                if (!key.StartsWith(prefix, StringComparison.Ordinal)) continue;
                var match = Index.TryGetValue(key, out var label);
                if (indexed.HasValue && match != indexed.Value) continue;
                if (overridesOnly && !match && chain.Count < 2) continue;
                if (term != "" && !Matches(key) && !Matches(label ?? "") && !chain.Any(e => Matches(e.Owner))) continue;
                var winner = chain[0];
                var sources = chain.Select(e => e.Owner).ToList();
                if (match && !Missing(key)) sources.Add(LooseIds != null ? "Loose file" : Reference);
                var detail = "Priority  ·  " + string.Join("  >  ", sources);
                if (!match && (Console != null || Index.Count > 0)) detail += Index.Count == 0 ? "\nConsole match unknown." : "\nNo matching console ID.";
                yield return new(key, "Pack  ·  " + winner.Owner, label ?? "", detail + "\n" + winner.Preview,
                    true, match || chain.Count > 1);
            }
        if (!includeConsole || overridesOnly || indexed == false) yield break;
        foreach (var (key, name) in Index)
        {
            var provider = Missing(key) ? "Missing" : LooseIds != null ? "Loose file" : Reference;
            if (key.StartsWith(prefix, StringComparison.Ordinal) && (term == "" || Matches(provider) || Matches(key) || Matches(name))
                && !Custom.Winners.ContainsKey(key))
                yield return new(key, provider, name, Missing(key)
                    ? "No usable console source or enabled pack supplies this reference ID."
                    : "Indexed console record. No enabled custom pack supplies this ID.", false, false);
        }
    }
}
