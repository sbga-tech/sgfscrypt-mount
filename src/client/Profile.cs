using System.Text.Json;
using System.Text.Json.Serialization;

namespace SgFscrypt.Client;

[JsonUnmappedMemberHandling(JsonUnmappedMemberHandling.Disallow)]
internal sealed class ProfileDocument
{
    public required MountRequest[] Mounts { get; set; }
    public string[]? Search { get; set; }
}

public static class Profile
{
    public static MountRequest[] Load(string path)
    {
        var file = Path.GetFullPath(path);
        var directory = Path.GetDirectoryName(file)!;
        using var stream = File.OpenRead(file);
        var profile = JsonSerializer.Deserialize(stream, ClientJson.Default.ProfileDocument)
            ?? throw new InvalidDataException($"Expected a mount profile in {path}.");
        var mounts = profile.Mounts;
        ValidateEntries(mounts);
        var candidates = mounts.Length > 1 ? new string[mounts.Length] : Array.Empty<string>();
        for (var i = 0; i < mounts.Length; i++)
        {
            var entry = mounts[i];
            if (profile.Search is { Length: > 0 })
                entry = entry with { Search = [.. entry.Search, .. profile.Search] };
            var resolved = Resolve(entry, directory);
            if (candidates.Length > 0)
                candidates[i] = resolved.Image;
            mounts[i] = resolved with { Candidates = candidates };
        }
        return mounts;
    }

    private static void ValidateEntries(MountRequest[] mounts)
    {
        if (mounts.Length == 0 || Array.IndexOf(mounts, null) >= 0)
            throw new InvalidDataException("The mounts array must contain one or more image entries.");
    }

    internal static MountRequest Resolve(MountRequest entry, string directory)
    {
        string Absolute(string value)
        {
            if (string.IsNullOrWhiteSpace(value))
                throw new InvalidDataException("An image or search path is empty.");
            return Path.GetFullPath(value, directory);
        }

        string Image(string value)
        {
            var path = Absolute(value);
            if (Path.GetExtension(path).ToLowerInvariant() is not (".app" or ".opt" or ".pack" or ".vhd" or ".vhdx"))
                throw new InvalidDataException($"Expected an APP, OPT, PACK, VHD or VHDX file: {path}");
            return path;
        }

        if (entry.Mode is not ("contents" or "image"))
            throw new InvalidDataException($"Expected mode 'contents' or 'image', not '{entry.Mode}'.");
        if (IsVirtualDisk(entry.Image) && (entry.Mode == "image" || !string.IsNullOrWhiteSpace(entry.Vhd)))
            throw new InvalidDataException("A VHD is already a disk. Open it without --image or --vhd.");
        var child = string.IsNullOrWhiteSpace(entry.Child) ? null : Absolute(entry.Child);
        if (child is not null && !IsVirtualDisk(child))
            throw new InvalidDataException($"Expected a VHD or VHDX child file: {child}");
        var vhd = string.IsNullOrWhiteSpace(entry.Vhd) ? null : entry.Vhd;
        if (vhd is not null && (!IsVirtualDisk(vhd) || Path.IsPathRooted(vhd) || vhd.Contains(':') || vhd.Split(['/', '\\']).Contains("..")))
            throw new InvalidDataException($"Expected a relative VHD or VHDX path inside the image: {vhd}");
        return entry with
        {
            Image = Image(entry.Image),
            Parents = Array.ConvertAll(entry.Parents, Image),
            Search = Array.ConvertAll(entry.Search, Absolute),
            Child = child,
            Vhd = vhd,
            At = string.IsNullOrWhiteSpace(entry.At) ? null : WindowsPaths.Destination(entry.At, directory)
        };
    }

    private static bool IsVirtualDisk(string path) =>
        path.EndsWith(".vhd", StringComparison.OrdinalIgnoreCase) || path.EndsWith(".vhdx", StringComparison.OrdinalIgnoreCase);
}
