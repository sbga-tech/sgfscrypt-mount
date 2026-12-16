using System.Diagnostics;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using Avalonia.Threading;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed partial class MainWindow : Window
{
    private readonly MainModel model = new();
    private bool refreshing;
    private string actionError = "";

    public MainWindow()
    {
        InitializeComponent();
        AddHandler(DragDrop.DragOverEvent, DragOver);
        AddHandler(DragDrop.DragLeaveEvent, (_, _) => DropArea.Classes.Remove("over"));
        AddHandler(DragDrop.DropEvent, Drop);
    }

    internal void WatchMounts(string[] files)
    {
        var timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(5) };
        timer.Tick += async (_, _) =>
        {
            if (IsActive && Layout.IsEnabled)
                await RefreshAsync();
        };
        Opened += async (_, _) =>
        {
            timer.Start();
            await RefreshAsync();
            if (files.Length > 0)
                await RunAsync(() => MountFilesAsync(Array.ConvertAll(files, p => Path.GetFullPath(p))));
        };
        Closed += (_, _) => timer.Stop();
    }

    public void ShowMounts(MountedImage[] mounts)
    {
        if (model.Update(mounts))
        {
            Mounts.ItemsSource = model.Rows;
            Empty.IsVisible = model.Rows.Length == 0;
            UnmountAllButton.IsEnabled = !Empty.IsVisible;
        }
    }

    private void ShowError(string message)
    {
        Message.Text = message;
        MessageArea.IsVisible = message.Length > 0;
    }

    private async Task RefreshAsync()
    {
        if (refreshing)
            return;
        refreshing = true;
        try
        {
            ShowMounts(await MountClient.ListAsync());
            ShowError(actionError);
        }
        catch (Exception error)
        {
            ShowError(error.Message);
        }
        finally
        {
            refreshing = false;
        }
    }

    private async Task RunAsync(Func<Task> action)
    {
        Layout.IsEnabled = false;
        actionError = "";
        ShowError("");
        try
        {
            await action();
        }
        catch (Exception error)
        {
            actionError = error.Message;
            ShowError(actionError);
        }
        finally
        {
            Layout.IsEnabled = true;
        }
        await RefreshAsync();
    }

    private async void Pick(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Mount image",
            AllowMultiple = true,
            FileTypeFilter = [Pickers.All, Pickers.Images, Pickers.Profiles]
        });
        if (files.Count > 0)
            await MountAsync(files);
    });

    private void DragOver(object? sender, DragEventArgs e)
    {
        var allowed = Layout.IsEnabled && e.DataTransfer.Contains(DataFormat.File);
        DropArea.Classes.Set("over", allowed);
        e.DragEffects = allowed ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    private async void Drop(object? sender, DragEventArgs e)
    {
        DropArea.Classes.Remove("over");
        e.Handled = true;
        if (Layout.IsEnabled)
            await RunAsync(() => MountAsync(e.DataTransfer.TryGetFiles() ?? []));
    }

    private async Task MountAsync(IEnumerable<IStorageItem> items)
    {
        var paths = items.Select(item => item is IStorageFile ? Pickers.PathOf(item) :
            throw new InvalidDataException($"Expected a file, not a folder: {item.Name}")).ToArray();
        await MountFilesAsync(paths);
    }

    private async Task MountFilesAsync(string[] paths)
    {
        if (paths.Length == 0)
            throw new InvalidDataException("Drop an image file or a JSON profile.");
        var batch = await Task.Run(() => MainModel.Batch(paths));
        for (var i = 0; i < batch.Count && IsVisible; i++)
        {
            var dialog = new MountWindow(new MountModel(batch[i], i + 1, batch.Count));
            if (!await dialog.ShowDialog<bool>(this))
                break;
        }
    }

    private async void Open(object? sender, RoutedEventArgs e)
    {
        if (sender is Button { DataContext: MountItem row })
            await RunAsync(() => Task.Run(() =>
            {
                if (!Directory.Exists(row.Destination))
                    throw new IOException($"The mount is unavailable: {row.Destination}");
                using var process = Process.Start(new ProcessStartInfo(row.Destination) { UseShellExecute = true });
            }));
    }

    private async void Unmount(object? sender, RoutedEventArgs e)
    {
        if (sender is Button { DataContext: MountItem row })
            await RunAsync(() => MountClient.UnmountAsync(row.At));
    }

    private async void UnmountAll(object? sender, RoutedEventArgs e) =>
        await RunAsync(() => MountClient.UnmountAllAsync());
}
