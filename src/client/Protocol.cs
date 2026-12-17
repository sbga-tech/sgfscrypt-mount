using System.Buffers;
using System.IO.Pipes;
using System.Text.Json;
using System.Text.Json.Serialization;

namespace SgFscrypt.Client;

internal sealed record Request(string Command)
{
    public string? Image { get; init; }
    public string? Mode { get; init; }
    public string[]? Parents { get; init; }
    public string[]? Search { get; init; }
    public string[]? Candidates { get; init; }
    public string? Child { get; init; }
    public string? At { get; init; }
    public string? Vhd { get; init; }
    public bool? All { get; init; }
}

internal sealed class Response
{
    public required bool Ok { get; set; }
    public string Error { get; set; } = "";
    public string[] Choices { get; set; } = [];
    public ImageInfo? Info { get; set; }
    public MountedImage[]? Mounts { get; set; }
    public bool CanStop { get; set; }
    public string? HostMode { get; set; }
}

[JsonSourceGenerationOptions(PropertyNamingPolicy = JsonKnownNamingPolicy.CamelCase,
    DefaultIgnoreCondition = JsonIgnoreCondition.WhenWritingNull, RespectNullableAnnotations = true,
    AllowDuplicateProperties = false)]
[JsonSerializable(typeof(Request))]
[JsonSerializable(typeof(Response))]
[JsonSerializable(typeof(ProfileDocument))]
internal partial class ClientJson : JsonSerializerContext
{
}

internal static class Protocol
{
    private const int Limit = 1024 * 1024;

    internal static byte[] Encode(Request request)
    {
        var data = JsonSerializer.SerializeToUtf8Bytes(request, ClientJson.Default.Request);
        if (data.Length > Limit)
            throw new InvalidDataException("The request exceeds 1 MiB.");
        return data;
    }

    internal static async Task<Response> ReadAsync(Stream stream, CancellationToken token)
    {
        var buffer = new ArrayBufferWriter<byte>(4096);
        do
        {
            var remaining = Limit + 1 - buffer.WrittenCount;
            var memory = buffer.GetMemory(1);
            var count = await stream.ReadAsync(memory[..Math.Min(remaining, memory.Length)], token).ConfigureAwait(false);
            if (count == 0)
            {
                if (stream is NamedPipeClientStream || buffer.WrittenCount == 0)
                    throw new EndOfStreamException("The mount host closed the connection without a complete reply.");
                break;
            }
            buffer.Advance(count);
            if (buffer.WrittenCount > Limit)
                throw new InvalidDataException("The mount host reply exceeds 1 MiB.");
        } while (stream is not NamedPipeClientStream pipe || !pipe.IsMessageComplete);

        var response = JsonSerializer.Deserialize(buffer.WrittenSpan, ClientJson.Default.Response)
            ?? throw new InvalidDataException("The mount host returned an empty reply.");
        if (!response.Ok)
            throw new HostException(response.Error, response.Choices);
        return response;
    }
}
