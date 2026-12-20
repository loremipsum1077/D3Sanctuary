using System.Globalization;

namespace Sanctuary.Data;

public record CoverageGroup(int Id, int Total, int Replaced, int Unlisted)
{
    public string Name => ConsoleIndex.Category(Id);
    public int Remaining => Total - Replaced;
    public string Percentage => CoverageReport.Percent(Replaced, Total);
}

public record CoverageReport(SourceView View, List<CoverageGroup> Groups, List<string> PackErrors)
{
    public bool Measured => View.Index.Count > 0 && PackErrors.Count == 0;
    public int Total => View.Index.Count;
    public int Replaced => Groups.Sum(g => g.Replaced);
    public int Remaining => Total - Replaced;
    public int Extras => View.Custom.Winners.Count - Replaced;
    public int Missing { get; init; }
    public int Unlisted => View.Unlisted.Values.Sum();
    public string Percentage => Measured ? Percent(Replaced, Total) : "Unknown";

    public static string Percent(int count, int total)
    {
        if (total == 0) return "—";
        var percent = 100.0 * count / total;
        if (percent > 0 && percent < 0.1) return "<0.1%";
        if (percent > 99.9 && percent < 100) return ">99.9%";
        return percent.ToString("0.#", CultureInfo.CurrentCulture) + "%";
    }

    public static CoverageReport Inspect(DataConfig plan, CancellationToken token = default)
    {
        var errors = new List<string>();
        Resolution resolution = new([], []);
        try
        {
            var layers = Catalog.Discover(plan);
            foreach (var layer in layers.Where(l => l.Enabled && l.Pack.Error != null))
                errors.Add($"{layer.Pack.File}  ·  {layer.Pack.Error}");
            if (errors.Count == 0) resolution = Catalog.Resolve(layers, plan.PackOrder.Length == 0);
        }
        catch (Exception ex) when (ex is InvalidDataException or IOException or UnauthorizedAccessException or ArgumentException)
        {
            errors.Add(ex.Message);
        }

        token.ThrowIfCancellationRequested();
        var view = SourceView.Inspect(plan, resolution, token);
        if (errors.Count != 0 || view.Index.Count == 0) return new(view, [], errors);

        // The index parser creates canonical sno.<group>/<id> keys. Visit each
        // index entry exactly once regardless of how many packs offer it.
        int missing = 0;
        var counts = new Dictionary<int, (int Total, int Replaced)>();
        foreach (var key in view.Index.Keys)
        {
            token.ThrowIfCancellationRequested();
            var id = int.Parse(key.AsSpan(4, key.IndexOf('/') - 4), CultureInfo.InvariantCulture);
            if (view.Missing(key) && !resolution.Winners.ContainsKey(key)) missing++;
            var count = counts.GetValueOrDefault(id);
            counts[id] = (count.Total + 1, count.Replaced + (resolution.Winners.ContainsKey(key) ? 1 : 0));
        }
        var groups = counts.Keys.Union(view.Unlisted.Keys).Select(id =>
        {
            var count = counts.GetValueOrDefault(id);
            return new CoverageGroup(id, count.Total, count.Replaced, view.Unlisted.GetValueOrDefault(id));
        }).OrderByDescending(g => g.Remaining).ThenBy(g => g.Name).ToList();
        return new(view, groups, errors) { Missing = missing };
    }
}
