using System.Text.RegularExpressions;

namespace Sanctuary.Data;

public static class LooseFiles
{
    static readonly Dictionary<string, int> Groups = GroupNames();
    static Dictionary<string, int> GroupNames()
    {
        var names = Enumerable.Range(1,69).ToDictionary(i => ConsoleIndex.Category(i).Replace(" ", ""), i => i,
            StringComparer.OrdinalIgnoreCase);
        names["Worlds"] = 48;
        names["Textures"] = 44;
        names["Anim"] = 6;
        names["Anim2D"] = 7;
        names["AnimSet"] = 8;
        names["PhysMesh"] = 61;
        return names;
    }

    static readonly string[] Layouts = ["", "metadata", "definitions", "pack", "loose", "2.7.7/loose", "save/2.7.7/loose"];
    static readonly EnumerationOptions Options = new() { AttributesToSkip = FileAttributes.ReparsePoint, IgnoreInaccessible = false };

    static IEnumerable<string> Roots(string path)
    {
        foreach (var sub in Layouts)
        {
            var root = Path.GetFullPath(Path.Combine(path, sub));
            if (Directory.Exists(root) && !File.GetAttributes(root).HasFlag(FileAttributes.ReparsePoint))
                yield return root;
        }
    }

    public static bool Recognizes(string path) => Roots(path).Any(root =>
        Directory.EnumerateDirectories(root, "*", Options).Any(dir => Groups.ContainsKey(Path.GetFileName(dir))));

    public static string? Index(string path) => Roots(path)
        .Select(root => Path.Combine(root, "coretoc.dat")).FirstOrDefault(File.Exists);

    public static string Id(string key) => key.Split('@', 2)[0];

    public static Dictionary<string, FileInfo> Read(string path, CancellationToken token)
    {
        var files = new Dictionary<string, FileInfo>(StringComparer.OrdinalIgnoreCase);
        foreach (var root in Roots(path))
        foreach (var dir in Directory.EnumerateDirectories(root, "*", Options))
        {
            if (!Groups.TryGetValue(Path.GetFileName(dir), out int group)) continue;
            var locales = Directory.EnumerateDirectories(dir, "*", Options)
                .Where(d => Regex.IsMatch(Path.GetFileName(d), "^[a-z]{2}[A-Z]{2}$"));
            foreach (var folder in locales.Prepend(dir))
            foreach (var file in new DirectoryInfo(folder).EnumerateFiles("*", Options))
            {
                token.ThrowIfCancellationRequested();
                // Recomp names linked media by ID. Avoid opening tens of thousands of textures on Home.
                if (file.Length < 20) continue;
                var extension = group switch
                {
                    9 => ".app", 19 => ".fnt", 27 => ".prt", 37 => ".shd", 41 => ".sbk",
                    42 => ".stl", 44 => ".tex", 46 => ".ui", 57 => ".mat", _ => null
                };
                if (extension == null || !file.Extension.Equals(extension, StringComparison.OrdinalIgnoreCase) ||
                    !int.TryParse(Path.GetFileNameWithoutExtension(file.Name), out int id))
                {
                    using var reader = new BinaryReader(file.OpenRead());
                    if (reader.ReadUInt32() != 0xDEADBEEF) continue;
                    reader.BaseStream.Position = 16;
                    id = reader.ReadInt32();
                }
                if (id < 0) continue;
                string key = $"sno.{group}/{id}";
                if (folder != dir) key += "@" + Path.GetFileName(folder);
                if (files.TryGetValue(key, out var prior) && prior.DirectoryName == folder)
                    throw new InvalidDataException($"Duplicate record {key} in {folder}. Choose a single export.");
                files[key] = file;
            }
        }
        if (files.Count == 0) throw new InvalidDataException("No loose definitions found. Choose a folder with game records such as Monster or GameBalance.");
        return files;
    }
}
