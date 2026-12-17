using Avalonia.Controls;
using Avalonia.Layout;
using Avalonia.Media;
using Avalonia.Platform.Storage;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

internal static class KeyFile
{
    private static readonly string Target = Path.Combine(AppContext.BaseDirectory, "keys.json");
    public static int Revision { get; private set; }

    public static async Task<bool> LoadAsync(Window owner)
    {
        var files = await owner.StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Load keys",
            FileTypeFilter = [new FilePickerFileType("JSON key files") { Patterns = ["*.json"] }]
        });
        if (files.Count == 0) return false;
        var source = Pickers.PathOf(files[0]);
        using var input = File.OpenRead(source);
        await MountClient.ValidateKeysAsync(source);
        if (!string.Equals(source, Target, StringComparison.OrdinalIgnoreCase))
        {
            var replace = File.Exists(Target);
            if (replace && !await ConfirmAsync(owner)) return false;
            try
            {
                await CopyAsync(input, replace);
            }
            catch (UnauthorizedAccessException error)
            {
                throw new IOException("Cannot write to the application folder. Place keys.json beside sgfscrypthost.exe with administrator permission.", error);
            }
        }
        Revision++;
        return true;
    }

    private static async Task CopyAsync(Stream source, bool replace)
    {
        var temporary = Path.Combine(AppContext.BaseDirectory, Path.GetRandomFileName());
        var file = new FileStream(temporary, FileMode.CreateNew, FileAccess.Write, FileShare.None, 4096, true);
        try
        {
            await using (file)
                await source.CopyToAsync(file);
            if (replace) File.Replace(temporary, Target, null);
            else File.Move(temporary, Target);
        }
        finally
        {
            File.Delete(temporary);
        }
    }

    private static Task<bool> ConfirmAsync(Window owner)
    {
        var cancel = new Button { Content = "Cancel", IsCancel = true };
        var replace = new Button { Content = "Replace" };
        var dialog = new Window
        {
            Title = "Replace keys.json?",
            Width = 420,
            SizeToContent = SizeToContent.Height,
            WindowStartupLocation = WindowStartupLocation.CenterOwner,
            ShowInTaskbar = false,
            CanResize = false,
            Content = new StackPanel
            {
                Margin = new(16), Spacing = 16,
                Children =
                {
                    new TextBlock { Text = "The selected file will replace all keys in keys.json. Keys will not be merged.", TextWrapping = TextWrapping.Wrap },
                    new StackPanel { Orientation = Orientation.Horizontal, HorizontalAlignment = HorizontalAlignment.Right, Spacing = 8, Children = { cancel, replace } }
                }
            }
        };
        cancel.Click += (_, _) => dialog.Close(false);
        replace.Click += (_, _) => dialog.Close(true);
        return dialog.ShowDialog<bool>(owner);
    }
}
