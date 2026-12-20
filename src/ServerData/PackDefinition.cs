using System.Text.Json;

namespace Sanctuary.Data;

// Translate explicitly typed pack values to the same bounded representation
// used by the native fixture loader. Keep the original JSON for raw lookups.
internal static class PackDefinition
{
    public static byte[]? Compile(string key, JsonElement value)
    {
        if (value.ValueKind != JsonValueKind.Object || !value.TryGetProperty("$definition", out var tag))
            return null;
        var (group, kind, offset) = tag.GetString() switch
        {
            "scene" => (33, 1, 44),
            "markers" => (24, 2, 24),
            "actor" => (1, 3, 20),
            "items" => (20, 5, 20),
            "treasure" => (52, 6, 36),
            "monster" => (25, 7, 20),
            "behavior" => (3, 8, 20),
            "state" => (4, 9, 24),
            "difficulty" => (20, 28, 20),
            "salvage" => (20, 29, 20),
            _ => throw new JsonException()
        };
        var parts = key.Split('/');
        if (!int.TryParse(parts[1], out var id) || id < 0 || key != $"sno.{group}/{id}")
            throw new JsonException();
        using var output = new MemoryStream();
        using var writer = new BinaryWriter(output);
        writer.Write(1);
        writer.Write(kind);
        writer.Write(id);
        writer.Write(offset);
        writer.Write(0);
        void Floats(JsonElement fields, int count)
        {
            if (fields.GetArrayLength() != count) throw new JsonException();
            foreach (var field in fields.EnumerateArray())
            {
                var number = field.GetSingle();
                if (!float.IsFinite(number)) throw new JsonException();
                writer.Write(number);
            }
        }
        var gameplay = new GameplayPack(writer);
        if (kind == 6) gameplay.Treasure(value);
        else if (kind == 7) gameplay.Monster(value);
        else if (kind == 8) gameplay.Behavior(value);
        else if (kind == 9) gameplay.State(value);
        else if (kind == 3)
        {
            Floats(value.GetProperty("bounds"), 3);
            writer.Write(value.GetProperty("state").GetInt32());
        }
        else
        {
            if (kind == 1) Floats(value.GetProperty("bounds"), 6);
            if (kind == 2) writer.Write(value.GetProperty("broadcast").GetSingle());
            var rows = value.GetProperty("rows");
            if (rows.GetArrayLength() > 1024 || (kind >= 4 && rows.GetArrayLength() == 0))
                throw new JsonException();
            foreach (var row in rows.EnumerateArray())
            {
                switch (kind)
                {
                    case 1: writer.Write(row.GetInt32()); break;
                    case 2: Floats(row, 3); break;
                    case 5: gameplay.Item(row); break;
                    case 28:
                        Floats(row.GetProperty("scalars"), 6);
                        writer.Write(row.TryGetProperty("platinum", out var p) ? p.GetUInt32() : 0u);
                        writer.Write(row.TryGetProperty("flags", out var f) ? f.GetUInt32() : 0u);
                        break;
                    case 29:
                        if (row.GetArrayLength() != 4) throw new JsonException();
                        foreach (var item in row.EnumerateArray()) writer.Write(item.GetInt32());
                        break;
                }
            }
        }
        output.Position = 16;
        writer.Write(checked((int)output.Length - offset));
        return output.ToArray();
    }
}
