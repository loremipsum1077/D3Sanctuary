using System.Text.Json;
using Sanctuary.Data;

try
{
    if (args.Length < 2) return 2;
    var config = DataConfig.Read(args[1]);
    switch (args)
    {
        case ["mount", _, var target]:
            config.Mount(target);
            break;
        case ["coverage", _]:
            var report = CoverageReport.Inspect(config);
            Console.WriteLine(JsonSerializer.Serialize(new { report.Measured, report.Total, report.Missing,
                report.Replaced, report.Extras, report.Groups, PackErrors = report.PackErrors.Count }));
            return report.PackErrors.Count == 0 && report.View.ArchiveError == null ? 0 : 3;
        case ["scan", _]:
            Console.WriteLine(JsonSerializer.Serialize(new { Summary = Sources.CheckData(config) }));
            break;
        default: return 2;
    }
    return 0;
}
catch (Exception)
{
    // Never write private paths or pack content to the management channel.
    return 3;
}
