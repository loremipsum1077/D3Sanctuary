using System.Text.Json;

namespace Sanctuary.Data;

// Compact pack fields are written in the same order as the native value
// types. Arrays of slots are padded, never shifted or silently truncated.
internal sealed class GameplayPack(BinaryWriter output)
{
    void Int(JsonElement obj, string key, int fallback = -1) =>
        output.Write(obj.TryGetProperty(key, out var field) ? field.GetInt32() : fallback);

    void UInt(JsonElement obj, string key, uint fallback = 0) =>
        output.Write(obj.TryGetProperty(key, out var field) ? field.GetUInt32() : fallback);

    void Number(JsonElement obj, string key, float fallback = 0) =>
        output.Write(obj.TryGetProperty(key, out var field) ? field.GetSingle() : fallback);

    static JsonElement[] List(JsonElement obj, string key, int max)
    {
        if (!obj.TryGetProperty(key, out var field)) return [];
        if (field.GetArrayLength() > max) throw new JsonException();
        return field.EnumerateArray().ToArray();
    }

    void Slots(JsonElement obj, string key, int length, int fallback = -1)
    {
        var entries = List(obj, key, length);
        foreach (var entry in entries) output.Write(entry.GetInt32());
        for (int i = entries.Length; i < length; ++i) output.Write(fallback);
    }

    public void Item(JsonElement row)
    {
        output.Write(row.GetProperty("gbid").GetInt32());
        output.Write(row.GetProperty("level").GetInt32());
        Slots(row, "overrides", 4);
        Int(row, "actor");
        Int(row, "type");
        Int(row, "itemLevel", 0);
        Int(row, "sockets", 0);
        Int(row, "stack", 1);
        Int(row, "gold", 0);
        Int(row, "base");
        Int(row, "set");
        Int(row, "randomTreasure");
        UInt(row, "flags");
    }

    public void Treasure(JsonElement obj)
    {
        Number(obj, "noDrop");
        Int(obj, "choose", 0);
        Int(obj, "level");
        Int(obj, "ancient");
        foreach (var row in List(obj, "rows", 1024))
        {
            output.Write(row.GetProperty("kind").GetInt32());
            Int(row, "child");
            Number(row, "chance", 1);
            Int(row, "weight", 1);
            Int(row, "quality");
            Int(row, "label");
            Int(row, "secondLabel");
            Int(row, "condition");
            Int(row, "item");
            output.Write(List(row, "affixes", 6).Length);
            Slots(row, "affixes", 6);
            Int(row, "randomAffixes", 0);
            Int(row, "randomDelta", 0);
            Int(row, "minimumLegendary", 0);
            Int(row, "bound", 0);
            Int(row, "major", 0);
            Int(row, "minor", 0);
            Int(row, "quantity", 1);
            Int(row, "delta", 0);
            var mask = List(row, "mask", 5);
            for (int i = 0; i < 5; ++i) output.Write(i < mask.Length ? mask[i].GetUInt32() : 0u);
            Int(row, "stack", 0);
            Int(row, "boss", 0);
            Number(row, "gold", 1);
            Int(row, "ignoreRanges", 0);
        }
    }

    public void Monster(JsonElement obj)
    {
        var skills = List(obj, "skills", 8);
        foreach (var skill in skills)
        {
            Number(skill, "min");
            Number(skill, "max");
            UInt(skill, "weight");
            Number(skill, "timer");
        }
        output.Write(new byte[(8 - skills.Length) * 16]);
        Slots(obj, "treasure", 5);
        Number(obj, "noDrop", 1);
        Number(obj, "flee");
        Number(obj, "fleeMin");
        Number(obj, "fleeDelta");
        Slots(obj, "behaviors", 6);
        Slots(obj, "movement", 8);
        Slots(obj, "targets", 3);
        Int(obj, "capState");
    }

    public void Behavior(JsonElement obj) => Slots(obj, "states", 8);

    public void State(JsonElement obj)
    {
        var decisions = obj.GetProperty("decisions");
        if (decisions.GetArrayLength() is < 1 or > 2) throw new JsonException();
        output.Write(decisions[0].GetArrayLength());
        foreach (var decision in decisions.EnumerateArray())
        {
            if (decision.GetArrayLength() > 1024) throw new JsonException();
            foreach (var action in decision.EnumerateArray())
            {
                UInt(action, "priority");
                UInt(action, "warmup");
                UInt(action, "warmupDelta");
                UInt(action, "weight", 1);
                var conditions = List(action, "conditions", 5);
                foreach (var condition in conditions)
                {
                    Int(condition, "kind");
                    Int(condition, "target");
                    var args = List(condition, "parameters", 4);
                    for (int i = 0; i < 4; ++i) output.Write(i < args.Length ? args[i].GetSingle() : 0f);
                    Int(condition, "power");
                }
                for (int i = conditions.Length; i < 5; ++i)
                {
                    output.Write(-1);
                    output.Write(-1);
                    output.Write(new byte[16]);
                    output.Write(-1);
                }
                Int(action, "power");
                Int(action, "movement");
                Int(action, "target");
                UInt(action, "cooldown");
                UInt(action, "cooldownDelta");
                Int(action, "cooldownType");
                Int(action, "nextState");
            }
        }
    }
}
