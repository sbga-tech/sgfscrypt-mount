namespace SgFscrypt.Gui;

internal readonly record struct BatchPlan(string? Destination, string? Error)
{
    private static readonly char[] InvalidNameChars = Path.GetInvalidFileNameChars();

    internal static BatchPlan[] Create(BatchRow[] selected, string[] mounted)
    {
        var plans = new BatchPlan[selected.Length];
        var explicitTargets = new string?[selected.Length];
        var reserved = new List<string>(mounted.Length + selected.Length);
        reserved.AddRange(mounted);

        for (var i = 0; i < selected.Length; i++)
        {
            if (selected[i].Request.At is not { } at)
                continue;
            var plan = Check(at, automatic: false);
            plans[i] = plan;
            if (plan.Destination is { } destination)
                explicitTargets[i] = destination;
        }

        for (var i = 0; i < explicitTargets.Length; i++)
        {
            if (explicitTargets[i] is not { } destination)
                continue;
            if (OverlapsAny(mounted, destination))
                plans[i] = new(null, "This destination overlaps a mounted image. Choose another destination.");
            for (var j = i + 1; j < explicitTargets.Length; j++)
            {
                if (explicitTargets[j] is not { } other || !Overlaps(destination, other))
                    continue;
                plans[i] = plans[j] = new(null, "Selected images share or overlap this destination. Choose another destination.");
            }
            reserved.Add(destination);
        }

        for (var i = 0; i < selected.Length; i++)
        {
            var row = selected[i];
            if (row.Request.At is not null || row.Info is not { } info)
                continue;
            var plan = Check(info.Destination, automatic: true);
            if (plan.Destination is { } primary && OverlapsAny(reserved, primary))
                plan = new(null, "Another selected or mounted image uses this destination. Choose another destination.");
            if (plan.Destination is null && !string.IsNullOrWhiteSpace(info.AlternateDestination))
            {
                var alternate = Check(info.AlternateDestination, automatic: true);
                if (alternate.Destination is { } fallback && !OverlapsAny(reserved, fallback))
                    plan = alternate;
            }
            plans[i] = plan;
            if (plan.Destination is { } destination)
                reserved.Add(destination);
        }
        return plans;
    }

    private static BatchPlan Check(string value, bool automatic)
    {
        try
        {
            var path = value.Trim();
            if (path is not [var drive, ':', ..] || !char.IsAsciiLetter(drive) ||
                (path.Length > 2 && !Path.IsPathFullyQualified(path)))
                return new(null, "Choose an unused drive letter or an absolute local folder.");
            var root = char.ToUpperInvariant(drive) + ":\\";
            path = path.Length == 2 ? root : Path.GetFullPath(path);
            var volume = new DriveInfo(root);
            if (path.Length == 3)
                return volume.DriveType == DriveType.NoRootDirectory
                    ? new(root[..2], null) : new(null, "This drive letter is already in use.");
            path = Path.TrimEndingDirectorySeparator(path);
            if (volume.DriveType != DriveType.Fixed || !volume.DriveFormat.Equals("NTFS", StringComparison.OrdinalIgnoreCase))
                return new(null, "Choose a folder on a local NTFS drive.");
            foreach (var part in path[3..].Split(Path.DirectorySeparatorChar))
            {
                if (part.IndexOfAny(InvalidNameChars) >= 0 || part.EndsWith('.') || part.EndsWith(' '))
                    return new(null, "This destination has an invalid folder name.");
            }
            for (var folder = path; folder.Length > 3; folder = Path.GetDirectoryName(folder)!)
            {
                FileAttributes attributes;
                try
                {
                    attributes = File.GetAttributes(folder);
                }
                catch (FileNotFoundException)
                {
                    continue;
                }
                catch (DirectoryNotFoundException)
                {
                    continue;
                }
                if ((attributes & FileAttributes.Directory) == 0)
                    return new(null, "A file occupies this destination or one of its parent folders.");
                if ((attributes & FileAttributes.ReparsePoint) != 0)
                    return new(null, "This destination crosses a link or another mount point.");
                if (folder == path && (automatic || Directory.EnumerateFileSystemEntries(folder).Any()))
                    return new(null, "This destination is already in use. Choose an empty folder.");
            }
            return new(path, null);
        }
        catch (Exception error) when (error is IOException or UnauthorizedAccessException or ArgumentException or NotSupportedException)
        {
            return new(null, error.Message);
        }
    }

    private static bool OverlapsAny(IEnumerable<string> targets, string destination)
    {
        foreach (var target in targets)
        {
            if (Overlaps(target, destination))
                return true;
        }
        return false;
    }

    private static bool Overlaps(string left, string right) =>
        Contains(left, right) || Contains(right, left);

    private static bool Contains(string folder, string path) =>
        path.StartsWith(folder, StringComparison.OrdinalIgnoreCase) &&
        (path.Length == folder.Length || folder.EndsWith(Path.DirectorySeparatorChar) || path[folder.Length] == Path.DirectorySeparatorChar);
}
