using Avalonia.Controls;
using Avalonia.Interactivity;
using Avalonia.Platform.Storage;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed partial class MountWindow : Window
{
    private MountModel Model
    {
        get => (MountModel)DataContext!;
        set
        {
            DataContext = value;
            UpdateSubmit();
        }
    }

    public MountWindow()
    {
        InitializeComponent();
        Closing += (_, e) => e.Cancel = !Form.IsEnabled;
    }

    public MountWindow(MountModel model) : this()
    {
        Model = model;
        Destination.Text = model.Request.At ?? model.Info?.Destination;
        Child.Text = model.Request.Child;
        Advanced.IsExpanded = model.Request.Child is not null;
        NetworkPath.Text = model.Request.Image;
        if (model.Info is null)
            Opened += async (_, _) => await InspectAsync(model.Request);
    }

    private void UpdateSubmit()
    {
        var path = Destination.Text?.Trim();
        Submit.IsEnabled = Model.CanMount && Credentials.IsChecked != true &&
            (!Model.HasDisks || Disks.SelectedItem is string) &&
            path is [var drive, ':', ..] && char.IsAsciiLetter(drive) &&
            (path.Length == 2 || Path.IsPathFullyQualified(path));
    }

    private void Validate(object? sender, RoutedEventArgs e)
    {
        if (DataContext is MountModel)
            UpdateSubmit();
    }

    private async Task RunAsync(string status, Func<Task> action)
    {
        Form.IsEnabled = false;
        MessageArea.IsVisible = false;
        Status.Text = status;
        try
        {
            await action();
        }
        catch (Exception error)
        {
            Message.Text = error.Message;
            MessageArea.IsVisible = true;
        }
        finally
        {
            Form.IsEnabled = true;
            Status.Text = "";
            UpdateSubmit();
        }
    }

    private Task InspectAsync(MountRequest request) => RunAsync("Reading image…", () => ReadAsync(request));

    private async Task ReadAsync(MountRequest request)
    {
        var info = await MountClient.InfoAsync(request);
        if (string.IsNullOrEmpty(Destination.Text))
            Destination.Text = info.Destination;
        Model = Model with { Request = request, Info = info, Disks = [] };
    }

    private async void ChangeMode(object? sender, RoutedEventArgs e)
    {
        if (sender is not RadioButton { IsChecked: true } || DataContext is not MountModel model)
            return;
        var mode = sender == ImageMode ? "image" : "contents";
        if (mode == model.Request.Mode)
            return;
        Model = model with { Request = model.Request with { Mode = mode }, Info = mode == "image" ? model.Info : null, Disks = [] };
        if (Model.Info is null)
            await InspectAsync(Model.Request);
    }

    private async void PickFolder(object? sender, RoutedEventArgs e) => await RunAsync("", async () =>
    {
        var folders = await StorageProvider.OpenFolderPickerAsync(new FolderPickerOpenOptions { Title = "Mount folder" });
        if (folders.Count > 0)
            Destination.Text = Pickers.PathOf(folders[0]);
    });

    private async Task<string?> PickFileAsync(string title, FilePickerFileType type)
    {
        var files = await StorageProvider.OpenFilePickerAsync(new FilePickerOpenOptions { Title = title, FileTypeFilter = [type] });
        return files.Count == 0 ? null : Pickers.PathOf(files[0]);
    }

    private async void PickParent(object? sender, RoutedEventArgs e) => await RunAsync("", async () =>
    {
        if (await PickFileAsync("Locate parent", Pickers.Images) is { } path)
            await ReadAsync(Model.WithParent(path));
    });

    private async void SelectParent(object? sender, SelectionChangedEventArgs e)
    {
        if (Parents.SelectedItem is string path)
        {
            await InspectAsync(Model.WithParent(path));
            Parents.SelectedIndex = -1;
        }
    }

    private async void PickChild(object? sender, RoutedEventArgs e) => await RunAsync("", async () =>
    {
        if (await PickFileAsync("Choose child disk", Pickers.Disks) is { } path)
            Child.Text = path;
    });

    private async void Connect(object? sender, RoutedEventArgs e) => await RunAsync("Connecting…", async () =>
    {
        var path = NetworkPath.Text ?? "";
        var user = UserName.Text ?? "";
        var password = Password.Text ?? "";
        Password.Clear();
        await Task.Run(() => MountClient.Connect(path, user, password));
        Credentials.IsChecked = false;
        await ReadAsync(Model.Request);
    });

    private async void Mount(object? sender, RoutedEventArgs e) => await RunAsync("Mounting…", async () =>
    {
        var request = Model.ForMount(Destination.Text!, Child.Text, Disks.SelectedItem as string);
        try
        {
            await MountClient.MountAsync(request);
        }
        catch (HostException error) when (error.Choices.Length > 0)
        {
            Model = Model with { Disks = error.Choices };
            throw;
        }
        Form.IsEnabled = true;
        Close(true);
    });

    private void Cancel(object? sender, RoutedEventArgs e) => Close(false);
}
