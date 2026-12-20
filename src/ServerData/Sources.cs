using System.Text.RegularExpressions;

namespace Sanctuary.Data;

public static class Sources
{
    public static string FindPc() => new[] { Environment.SpecialFolder.ProgramFilesX86, Environment.SpecialFolder.ProgramFiles }
        .Select(dir => Path.Combine(Environment.GetFolderPath(dir), "Diablo III"))
        .FirstOrDefault(path => File.Exists(Path.Combine(path, ".build.info"))) ?? "";

    public static string CheckPc(string root)
    {
        if (root.Length == 0) return "PC client skipped";
        var manifest = Path.Combine(root, ".build.info");
        if (!Path.IsPathFullyQualified(root) || !File.Exists(manifest)
            || !new[] { "Diablo III.exe", "Diablo III64.exe", "x64/Diablo III64.exe" }.Any(f => File.Exists(Path.Combine(root, f))))
            throw new InvalidDataException("Select the folder with .build.info and the game, or skip this step.");
        var rows = File.ReadLines(manifest).Where(l => l.Length > 0).Select(l => l.Split('|')).ToArray();
        var fields = rows.FirstOrDefault()?.Select(s => s.Split('!')[0]).ToList() ?? [];
        var active = fields.IndexOf("Active");
        var build = fields.IndexOf("Build Key");
        var version = fields.IndexOf("Version");
        if (Math.Min(active, Math.Min(build, version)) < 0 || fields.Distinct().Count() != fields.Count
            || rows.Skip(1).Any(r => r.Length != fields.Count || r[active] is not ("0" or "1")))
            throw new InvalidDataException("The client manifest is incomplete. Repair the client or skip this step.");
        var live = rows.Skip(1).Where(r => r[active] == "1").Select(r => (Key: r[build], Version: r[version])).Distinct().ToArray();
        if (live.Length != 1 || !Regex.IsMatch(live[0].Key, @"\A[0-9a-fA-F]{32}\z") || live[0].Version != "2.8.0.99920")
            throw new InvalidDataException("Expected one active Windows build 2.8.0.99920. Choose another installation or skip.");
        var key = live[0].Key;
        var config = Path.Combine(root, "Data", "config", key[..2], key[2..4], key);
        var data = Path.Combine(root, "Data", "data");
        var meta = new Dictionary<string, string>();
        if (File.Exists(config))
            foreach (var line in File.ReadLines(config))
            {
                var pair = line.Split('=', 2, StringSplitOptions.TrimEntries);
                if (pair.Length == 2 && pair[0] is "build-name" or "build-uid" or "root" or "encoding"
                    && !meta.TryAdd(pair[0], pair[1])) throw new InvalidDataException("Duplicate storage metadata.");
            }
        if (meta.GetValueOrDefault("build-uid") != "d3" || meta.GetValueOrDefault("build-name") != "99920_Win32_2_8_0_RC"
            || !Regex.IsMatch(meta.GetValueOrDefault("root", ""), @"^[a-fA-F0-9]{32}$")
            || !Regex.IsMatch(meta.GetValueOrDefault("encoding", ""), @"^[a-fA-F0-9]{32}\s+[a-fA-F0-9]{32}$")
            || !Directory.Exists(data) || !Directory.EnumerateFiles(data, "*.idx").Any(Nonempty)
            || !Directory.EnumerateFiles(data, "data.???").Any(f => Regex.IsMatch(f, @"data\.[0-9]{3}$") && Nonempty(f)))
            throw new InvalidDataException("Client storage is incomplete. Repair it or skip this step.");
        return "Windows 2.8.0.99920  ·  Storage verified";
    }

    static bool Nonempty(string file) => new FileInfo(file).Length > 0;

    static string? GameRoot(string path, bool ps4)
    {
        static bool HasBase(string dir) => File.Exists(Path.Combine(dir, "CPKs", "Common.cpk"));
        var direct = new[] { path, Path.Combine(path, "romfs"), Path.Combine(path, "game", "romfs") }
            .FirstOrDefault(HasBase);
        if (direct != null || !ps4) return direct;
        var games = Directory.EnumerateDirectories(path, "CUSA*")
            .Where(dir => Regex.IsMatch(Path.GetFileName(dir), @"^CUSA[0-9]{5}$", RegexOptions.IgnoreCase))
            .Where(HasBase).Take(2).ToArray();
        if (games.Length > 1)
            throw new InvalidDataException("Several PS4 games found. Select the specific base game folder.");
        return games.SingleOrDefault();
    }

    public static string LocateGame(string path)
    {
        if (LooseFiles.Recognizes(path) || GameRoot(path, true) != null) return path;
        var matches = Directory.EnumerateDirectories(path, "*", new EnumerationOptions { IgnoreInaccessible = true,
            AttributesToSkip = FileAttributes.ReparsePoint })
            .Where(d => Path.GetFileName(d).StartsWith("Diablo", StringComparison.OrdinalIgnoreCase))
            .Where(d => GameRoot(d, true) != null || LooseFiles.Recognizes(d)).Take(2).ToArray();
        if (matches.Length > 1) throw new InvalidDataException("Several game folders found. Select one of them.");
        return matches.SingleOrDefault() ?? path;
    }

    public static string DetectPlatform(string path)
    {
        if (LooseFiles.Recognizes(path)) return "Loose";
        var root = GameRoot(path, true) ?? throw new InvalidDataException("Select an unpacked game folder with CPKs or romfs.");
        if (File.Exists(Path.Combine(root, "eboot.bin")) || Directory.Exists(Path.Combine(root, "sce_sys")) ||
            Regex.IsMatch(new DirectoryInfo(root).Name, @"^CUSA[0-9]{5}$", RegexOptions.IgnoreCase) ||
            SuggestUpdate(root) != "") return "PS4";
        if (File.Exists(Path.Combine(root, "DiabloIIINX64r.nss")) || Directory.Exists(Path.Combine(path, "exefs")) ||
            Directory.Exists(Path.Combine(path, "romfs")) ||
            new DirectoryInfo(path).Name.Equals("romfs", StringComparison.OrdinalIgnoreCase)) return "Switch";
        throw new InvalidDataException("This folder has no clear console marker. Choose Switch or PS4 below and browse to it.");
    }

    public static string SuggestUpdate(string path)
    {
        path = Path.TrimEndingDirectorySeparator(path);
        if (File.Exists(Path.Combine(GameRoot(path, false) ?? path, "Update/CPKs/Patch2_7_7.cpk"))) return "";
        return new[] { path + "-patch", path + "-UPDATE" }
            .FirstOrDefault(p => File.Exists(Path.Combine(p, "Update/CPKs/Patch2_7_7.cpk"))) ?? "";
    }

    static Dictionary<string, string> Archives(string path)
    {
        if (!Directory.Exists(path)) throw new InvalidDataException("Missing CPKs folder. Select its parent directory.");
        var files = Directory.EnumerateFiles(path, "*.cpk").ToDictionary(f => Path.GetFileName(f), StringComparer.OrdinalIgnoreCase);
        if (files.Count == 0 || files.Values.Any(f => !Nonempty(f)))
            throw new InvalidDataException("Missing or empty archive. Check the selected game and update folders.");
        return files;
    }

    public static string CheckData(DataConfig p)
    {
        var result = new List<string>();
        var inventory = p.Platform == "None" ? null : InspectConsole(p);
        if (inventory != null)
        {
            result.Add(inventory.Summary);
            if (inventory.Loose) result.Add($"{GameFiles.Definitions(inventory, default).Count:N0} loose records");
        }
        var index = p.ConsoleIndex != "" ? p.ConsoleIndex : inventory?.FindIndex() ?? "";
        if (index != "") result.Add($"{ConsoleIndex.Read(index).Count:N0} indexed records");
        else if (inventory != null) result.Add("No ID index · file search available after setup");
        if (p.Packs != "") result.Add($"{Catalog.Resolve(p).Winners.Count} custom records");
        return result.Count == 0 ? "No optional data selected" : string.Join("   /   ", result);
    }

    public static string CheckConsole(DataConfig p) => InspectConsole(p).Summary;

    public static ConsoleInventory InspectConsole(DataConfig p)
    {
        if (!Path.IsPathFullyQualified(p.Base) || !Directory.Exists(p.Base))
            throw new InvalidDataException("Select a console folder, or choose None to continue without one.");
        if (p.Platform == "Loose" || (!Directory.Exists(Path.Combine(p.Base, "CPKs")) &&
            GameRoot(p.Base, p.Platform == "PS4") == null && LooseFiles.Recognizes(p.Base)))
        {
            if (!LooseFiles.Recognizes(p.Base))
                throw new InvalidDataException("Choose a loose export containing category folders such as Monster or GameBalance.");
            return new(p.Platform, p.Base, p.Base, []);
        }
        var root = GameRoot(p.Base, p.Platform == "PS4")
            ?? throw new InvalidDataException("Select the unpacked 2.7.7 game folder containing CPKs or romfs. Sanctuary cannot open game packages or key files.");
        var files = Archives(Path.Combine(root, "CPKs"));
        if (!files.ContainsKey("Common.cpk")) throw new InvalidDataException("Select the base folder containing CPKs/Common.cpk.");
        var updated = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        var update = root;
        var separate = p.Platform == "PS4" ? (p.Update != "" ? p.Update : SuggestUpdate(root)) : "";
        if (separate != "")
        {
            update = separate;
            if (!Path.IsPathFullyQualified(update) || Path.GetFullPath(update).Equals(Path.GetFullPath(root), StringComparison.OrdinalIgnoreCase))
                throw new InvalidDataException("Clear the update field for an already merged folder.");
            static string Id(string folder) => Regex.Match(new DirectoryInfo(folder).Name.ToUpperInvariant(), @"CUSA\d{5}").Value;
            var title = Id(root) == "" ? Id(p.Base) : Id(root);
            if (title != "" && Id(update) != "" && title != Id(update))
                throw new InvalidDataException("Choose the matching PS4 update. The folder title IDs differ.");
            foreach (var file in Archives(Path.Combine(update, "CPKs")))
            {
                updated.Add(file.Key);
                files[file.Key] = file.Value;
            }
        }
        var patches = Archives(Path.Combine(update, "Update/CPKs"));
        if (!patches.ContainsKey("Patch2_7_7.cpk")) throw new InvalidDataException("Missing Update/CPKs/Patch2_7_7.cpk. Choose the 2.7.7 update.");
        return new(p.Platform, root, update, files.Keys.Order().Select(name =>
            new Archive(name, updated.Contains(name) ? "Update" : "Base")).Concat(
            patches.Keys.Order().Select(name => new Archive(name, "Patch"))).ToList()) { Selected = p.Base };
    }
}
