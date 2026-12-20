using System.Text;

namespace Sanctuary.Data;

// D3P1 is a private, local handoff to the native Sanctuary provider.
// Lengths are little-endian byte counts, including for UTF-8 fields.
internal static class ProviderManifest
{
    static void Field(BinaryWriter writer, string value)
    {
        var bytes = Encoding.UTF8.GetBytes(value);
        writer.Write(bytes.Length);
        writer.Write(bytes);
    }

    static byte[] Write(int count, Action<BinaryWriter> entries)
    {
        using var memory = new MemoryStream();
        using var writer = new BinaryWriter(memory);
        writer.Write("D3P1"u8);
        writer.Write(count);
        entries(writer);
        return memory.ToArray();
    }

    public static byte[] Empty => Write(0, _ => { });

    public static byte[] Console(string platform, Dictionary<string, string> index,
        Dictionary<string, FileInfo> definitions) => Write(index.Count + definitions.Count, writer =>
    {
        foreach (var key in index.Keys)
        {
            writer.Write((byte)0);
            Field(writer, key);
        }
        foreach (var (key, info) in definitions)
        {
            writer.Write((byte)1);
            Field(writer, key);
            Field(writer, platform);
            Field(writer, info.FullName);
        }
    });

    public static byte[] Packs(Resolution data) => Write(data.Providers.Values.Sum(chain => chain.Count), writer =>
    {
        foreach (var chain in data.Providers.Values)
        foreach (var record in chain)
        {
            writer.Write((byte)(record.Definition != null ? 4 : record.Resource == null ? 2 : 3));
            Field(writer, record.Key);
            Field(writer, record.Owner);
            Field(writer, record.Resource ?? record.Preview);
            if (record.Definition is { } definition)
            {
                writer.Write(definition.Length);
                writer.Write(definition);
            }
        }
    });
}
