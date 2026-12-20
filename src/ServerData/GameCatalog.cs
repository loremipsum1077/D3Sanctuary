using System.Text.Json;

namespace Sanctuary.Data;

public record LocalFile(string FullName, long Length, byte[]? Gzip = null);
public record GameArchive(string Source, LocalFile File, string[] Names);
public record GameCatalog(int Schema, string Platform, string Selected, GameArchive[] Archives,
    Dictionary<string, LocalFile> Definitions)
{
    public static GameCatalog Scan(DataConfig plan, CancellationToken token)
    {
        var inventory = Sources.InspectConsole(plan);
        var archives = inventory.Files.Select(archive =>
        {
            token.ThrowIfCancellationRequested();
            var file = new FileInfo(GameFiles.Location(inventory, archive));
            return new GameArchive(archive.Source, new LocalFile(file.FullName, file.Length),
                GameFiles.DirectoryNames(file.FullName, token));
        }).ToArray();
        var records = GameFiles.Definitions(inventory, token).ToDictionary(p => p.Key,
            p => new LocalFile(p.Value.FullName, p.Value.Length));
        return new(2, plan.Platform, plan.Base, archives, records);
    }

    public static GameCatalog Read(string folder, DataConfig plan)
    {
        using var file = File.OpenRead(Path.Combine(folder, Preparation.ConsoleFile));
        var catalog = JsonSerializer.Deserialize<GameCatalog>(file);
        if (catalog?.Schema != 2 || catalog.Platform != plan.Platform || catalog.Selected != plan.Base ||
            catalog.Archives == null || catalog.Definitions == null)
            throw new InvalidDataException("Recheck the workspace and prepare this game folder again.");
        return catalog;
    }

    public IEnumerable<SourceRecord> Search(string term, Resolution custom)
    {
        bool Match(string value) => value.Contains(term, StringComparison.OrdinalIgnoreCase);
        foreach (var (key, file) in Definitions)
        {
            var id = LooseFiles.Id(key);
            var group = ConsoleIndex.Category(int.Parse(id.AsSpan(4, id.IndexOf('/') - 4)));
            if (!Match(key) && !Match(group) && !Match(Path.GetFileName(file.FullName))) continue;
            var replaced = custom.Winners.TryGetValue(id, out var winner);
            yield return new(key, replaced ? $"Pack  ·  {winner!.Owner}" : "Loose file", group + "  ·  " + Path.GetFileName(file.FullName),
                (file.Gzip == null ? "Linked" : "Built locally") + $"  ·  {file.Length:N0} bytes  ·  {file.FullName}", replaced, replaced);
        }
        foreach (var archive in Archives)
        {
            var provider = Path.GetFileName(archive.File.FullName);
            var all = Match(provider) || Match(archive.Source);
            for (int i = 0; i < archive.Names.Length; i++)
            {
                var name = archive.Names[i];
                if (all || Match(name))
                    yield return new(name, provider, archive.Source,
                        $"Directory entry {i + 1:N0}  ·  File name only", false, false);
            }
        }
    }
}
