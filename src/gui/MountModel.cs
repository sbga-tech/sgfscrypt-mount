using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed record MountModel(MountRequest Request, int Position, int Count)
{
    public ImageInfo? Info { get; init; }
    public string[] Disks { get; init; } = [];
    public string Title => Count > 1 ? $"Mount image · {Position} of {Count}" : "Mount image";
    public string FileName => Path.GetFileName(Request.Image);
    public string Folder => Path.GetDirectoryName(Request.Image) ?? "";
    public bool Contents => Request.Mode == "contents";
    public bool HasMode => (Info?.Type ?? Path.GetExtension(Request.Image).TrimStart('.').ToLowerInvariant()) switch
    {
        "app" or "pack" => true,
        "opt" => !Contents,
        _ => false
    };
    public bool HasParents => Contents && Info is { Parents.Length: > 0 };
    public bool HasChoices => Contents && Info is { Choices.Length: > 0 };
    public bool NeedsParent => HasChoices || (Contents && Info is { Missing.Length: > 0 });
    public bool ShowParent => NeedsParent || HasParents || Info?.Type is "vhd" or "vhdx";
    public bool HasDisks => Contents && Disks.Length > 0;
    public bool CanMount => Info is not null && !NeedsParent && !HasWarning;
    public string ParentLabel => NeedsParent ? $"Parent required: {Info!.Missing}".TrimEnd(' ', ':') : "Parent";
    public string ParentAction => NeedsParent || !HasParents ? "Locate…" : "Change…";
    public string[] Choices => Info?.Choices ?? [];
    public string Warning => Info?.Warning ?? "";
    public bool HasWarning => Warning.Length > 0;
    public bool NeedsKey => Info is { KeyRequired.Length: > 0 };
    public string Details => Info is null ? "" : string.Join("  ·  ", new[]
    {
        Info.Type.ToUpperInvariant(), Info.Game, Info.Platform, Info.Version, Info.Date,
        Info.Filesystem, Info.Size > 0 ? Size(Info.Size) : ""
    }.Where(s => s.Length > 0));

    private static string Size(long size) => size switch
    {
        >= 1L << 30 => $"{size / (double)(1L << 30):0.##}\u00a0GiB",
        >= 1L << 20 => $"{size / (double)(1L << 20):0.##}\u00a0MiB",
        _ => $"{size:N0}\u00a0bytes"
    };

    public MountRequest WithParent(string path) => Request with
    {
        Parents = NeedsParent ? [path, .. Info!.Parents] : [path]
    };

    public MountRequest ForMount(string destination, string? child, string? disk) => Request with
    {
        At = Request.At is null && destination.Trim() == Info?.Destination ? null : destination.Trim(),
        Parents = Contents ? Info!.Parents : [],
        Child = Contents && !string.IsNullOrWhiteSpace(child) ? child.Trim() : null,
        Vhd = Contents ? disk ?? Request.Vhd : null
    };
}
