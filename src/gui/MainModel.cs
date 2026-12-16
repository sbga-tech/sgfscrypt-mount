using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed record MountItem(string Image, string At, string Mode, string Filesystem, string Vhd, string Child)
{
    public bool Matches(MountedImage other) => Image == other.Image && At == other.At && Mode == other.Mode &&
        Filesystem == other.Filesystem && Vhd == other.Vhd && Child == other.Child;
    public string FileName => Path.GetFileName(Image);
    public string Source => string.Join(Environment.NewLine, new[] { Image, Vhd, Child }.Where(s => s.Length > 0));
    public string Destination => At.Length == 2 && At[1] == ':' ? At + @"\" : At;
    public string Details => string.Join("  ·  ", new[] { Mode == "image" ? "Image" : "Contents", Filesystem }
        .Where(s => s.Length > 0));
}

public sealed class MainModel
{
    public MountItem[] Rows { get; private set; } = [];

    public bool Update(MountedImage[] mounts)
    {
        if (Rows.Length == mounts.Length)
        {
            var i = 0;
            while (i < mounts.Length && Rows[i].Matches(mounts[i]))
                i++;
            if (i == mounts.Length)
                return false;
        }
        Rows = Array.ConvertAll(mounts, mount => new MountItem(mount.Image, mount.At, mount.Mode,
            mount.Filesystem, mount.Vhd, mount.Child));
        return true;
    }

    public static List<MountRequest> Batch(string[] files)
    {
        var requests = new List<MountRequest>(files.Length);
        foreach (var file in files)
        {
            switch (Path.GetExtension(file).ToLowerInvariant())
            {
                case ".json":
                    requests.AddRange(Profile.Load(file));
                    break;
                case ".app" or ".opt" or ".pack" or ".vhd" or ".vhdx":
                    requests.Add(new MountRequest { Image = file });
                    break;
                default:
                    throw new InvalidDataException($"Expected an image or JSON profile: {file}");
            }
        }
        if (files.Length > 1)
        {
            var candidates = requests.Select(request => request.Image).ToArray();
            for (var i = 0; i < requests.Count; i++)
                requests[i] = requests[i] with { Candidates = candidates };
        }
        return requests;
    }
}
