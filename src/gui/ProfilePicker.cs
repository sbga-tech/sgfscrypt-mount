using Avalonia.Controls;
using Avalonia.Platform.Storage;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public static class ProfilePicker
{
    public static async Task<string?> SaveAsync(Window owner, MountRequest[] requests)
    {
        var file = await owner.StorageProvider.SaveFilePickerAsync(new FilePickerSaveOptions
        {
            Title = "Save mount profile",
            SuggestedFileName = "mounts.json",
            DefaultExtension = "json",
            ShowOverwritePrompt = true,
            FileTypeChoices = [Pickers.Profiles]
        });
        if (file is null)
            return null;
        var path = Pickers.PathOf(file);
        await Task.Run(() => Profile.Save(path, requests));
        return path;
    }
}
