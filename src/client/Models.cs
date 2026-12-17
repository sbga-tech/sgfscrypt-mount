using System.Text.Json.Serialization;

namespace SgFscrypt.Client;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
public sealed record MountRequest
{
    public string Image { get; set; } = "";
    public string Mode { get; set; } = "contents";
    public string[] Parents { get; set; } = [];
    public string[] Search { get; set; } = [];
    public string? Child { get; set; }
    public string? At { get; set; }
    public string? Vhd { get; set; }
    [JsonIgnore]
    public string[] Candidates { get; set; } = [];
}

public sealed record ImageInfo
{
    public string Image { get; set; } = "";
    public string Type { get; set; } = "";
    public string Game { get; set; } = "";
    public string Platform { get; set; } = "";
    public string Version { get; set; } = "";
    public string Base { get; set; } = "";
    public string Date { get; set; } = "";
    public long Size { get; set; }
    public string Filesystem { get; set; } = "";
    public string Destination { get; set; } = "";
    public string AlternateDestination { get; set; } = "";
    public string ImageDestination { get; set; } = "";
    public string[] Parents { get; set; } = [];
    public string[] Choices { get; set; } = [];
    public string Missing { get; set; } = "";
    public string Warning { get; set; } = "";
    public string KeyRequired { get; set; } = "";
}

public sealed record MountedImage
{
    public string Image { get; set; } = "";
    public string At { get; set; } = "";
    public string Mode { get; set; } = "";
    public string Type { get; set; } = "";
    public string Filesystem { get; set; } = "";
    public string Vhd { get; set; } = "";
    public string[] Parents { get; set; } = [];
    public string Child { get; set; } = "";
}

public sealed class HostException(string message, string[] choices) : Exception(message)
{
    public string[] Choices { get; } = choices;
}
