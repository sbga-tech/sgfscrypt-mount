using Avalonia.Platform.Storage;

namespace SgFscrypt.Gui;

internal static class Pickers
{
    public static readonly FilePickerFileType Disks = new("Virtual hard disks") { Patterns = ["*.vhd", "*.vhdx"] };
    public static readonly FilePickerFileType Images = new("Images") { Patterns = ["*.app", "*.opt", "*.pack", .. Disks.Patterns!] };
    public static readonly FilePickerFileType Profiles = new("JSON profiles") { Patterns = ["*.json"] };
    public static readonly FilePickerFileType All = new("Images and profiles") { Patterns = [.. Images.Patterns!, .. Profiles.Patterns!] };

    public static string PathOf(IStorageItem item) => item.TryGetLocalPath()
        ?? throw new IOException($"Windows cannot access {item.Name} as a file system path.");
}
