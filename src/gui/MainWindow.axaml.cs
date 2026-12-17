using System.Diagnostics;
using Avalonia.Controls;
using Avalonia.Media;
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
            MountActions.IsVisible = !Empty.IsVisible;
        }
    }

    private void ShowError(string message)
    {
        Message.Text = message;
        MessageArea.IsVisible = message.Length > 0;
    }

    private void ShowService(MountStatus? status)
    {
        StartServiceItem.IsVisible = status?.Mode is HostMode.Stopped or HostMode.OnDemand;
        StartServiceItem.Content = status?.Mode == HostMode.OnDemand ? "Keep running" : "Start service";
        StopServiceItem.IsVisible = status is { CanStop: true };
        var running = status is { Mode: not HostMode.Stopped };
        ServiceIndicator.Fill = (IBrush)App.Current!.Resources[running ? "Accent" : "Muted"]!;
        ServiceState.Text = status?.Description ?? "Service unavailable";
    }

    private async Task RefreshAsync()
    {
        if (refreshing)
            return;
        refreshing = true;
        try
        {
            var status = await MountClient.StatusAsync();
            ShowMounts(status.Mounts);
            ShowService(status);
            ShowError(actionError);
        }
        catch (Exception error)
        {
            ShowService(null);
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

    private async void LoadKeys(object? sender, RoutedEventArgs e) => await RunAsync(() => KeyFile.LoadAsync(this));

    private async void Pick(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions
        {
            Title = "Mount image",
            AllowMultiple = true,
            FileTypeFilter = [Pickers.All, Pickers.Images, Pickers.Profiles]
        });
        if (files.Count > 0)
            await MountFilesAsync(Pickers.Paths(files));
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
        if (Pickers.DropFiles(e, Layout.IsEnabled) is { Length: > 0 } files)
            await RunAsync(() => MountFilesAsync(Pickers.Paths(files)));
    }

    private async Task MountFilesAsync(string[] paths)
    {
        if (paths.Length == 0)
            throw new InvalidDataException("Drop an image file or a JSON profile.");
        var batch = await Task.Run(() => MainModel.Batch(paths));
        if (!IsVisible) return;
        if (batch.Count == 1)
            await new MountWindow(new MountModel(batch[0], 1, 1)).ShowDialog(this);
        else
            await new BatchWindow(batch).ShowDialog(this);
    }

    private async void SaveProfile(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        var current = await MountClient.ListAsync();
        if (current.Length == 0)
            throw new InvalidOperationException("There are no active mounts to save.");
        await ProfilePicker.SaveAsync(this, Profile.FromMounts(current));
    });

    private async void RefreshMenu(object? sender, EventArgs e) => await RefreshAsync();

    private async void StartService(object? sender, RoutedEventArgs e)
    {
        MenuButton.Flyout!.Hide();
        await RunAsync(() => MountClient.StartServiceAsync());
    }

    private async void StopService(object? sender, RoutedEventArgs e)
    {
        MenuButton.Flyout!.Hide();
        await RunAsync(() => MountClient.StopServiceAsync());
    }

    private async void Associations(object? sender, RoutedEventArgs e)
    {
        MenuButton.Flyout!.Hide();
        await RunAsync(() => new AssociationsWindow().ShowDialog(this));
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
