using System.Collections.ObjectModel;
using System.ComponentModel;
using Avalonia.Controls;
using Avalonia.Input;
using Avalonia.Interactivity;
using Avalonia.Threading;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed partial class BatchWindow : Window
{
    private readonly ObservableCollection<BatchRow> rows = [];
    private readonly DispatcherTimer validation = new() { Interval = TimeSpan.FromMilliseconds(180) };
    private bool busy;
    private bool mounting;
    private bool cancelled;
    private int keyRevision = KeyFile.Revision;

    public BatchWindow() => InitializeComponent();

    internal BatchWindow(List<MountRequest> requests) : this()
    {
        Append(requests);
        Entries.ItemsSource = rows;
        AddHandler(DragDrop.DragOverEvent, DragOver, handledEventsToo: true);
        AddHandler(DragDrop.DragLeaveEvent, (_, _) => DropHint.IsVisible = rows.Count == 0, handledEventsToo: true);
        AddHandler(DragDrop.DropEvent, Drop, handledEventsToo: true);
        validation.Tick += async (_, _) => await RunAsync(RefreshAsync);
        Opened += async (_, _) => await RunAsync(RefreshAsync);
        Closing += (_, e) => e.Cancel = mounting;
        Closed += (_, _) =>
        {
            cancelled = true;
            validation.Stop();
        };
    }

    private void Append(List<MountRequest> requests)
    {
        foreach (var request in requests)
        {
            var row = new BatchRow(request);
            row.PropertyChanged += Changed;
            rows.Add(row);
        }
    }

    private void DragOver(object? sender, DragEventArgs e)
    {
        var allowed = !busy && e.DataTransfer.Contains(DataFormat.File);
        DropHint.IsVisible = allowed || rows.Count == 0;
        e.DragEffects = allowed ? DragDropEffects.Copy : DragDropEffects.None;
        e.Handled = true;
    }

    private async void Drop(object? sender, DragEventArgs e)
    {
        DropHint.IsVisible = rows.Count == 0;
        if (Pickers.DropFiles(e, !busy) is not { Length: > 0 } files) return;
        await RunAsync(async () =>
        {
            var paths = Pickers.Paths(files);
            Entries.IsEnabled = false;
            var additions = await Task.Run(() => MainModel.Batch(paths));
            if (cancelled) return;
            Append(additions);
            await ReplanAsync();
            if (!cancelled) Entries.ScrollIntoView(rows.Count - additions.Count);
        });
    }

    private async void Remove(object? sender, RoutedEventArgs e)
    {
        if (sender is not Button { DataContext: BatchRow { Editable: true } row }) return;
        await RunAsync(() =>
        {
            row.PropertyChanged -= Changed;
            rows.Remove(row);
            return ReplanAsync();
        });
    }

    private Task ReplanAsync()
    {
        DropHint.IsVisible = rows.Count == 0;
        var candidates = rows.Count > 1 ? rows.Select(row => row.Source).ToArray() : [];
        foreach (var row in rows) row.SetCandidates(candidates);
        return RefreshAsync();
    }

    private BatchRow[] Pending() => rows.Where(row => row.Pending).ToArray();

    private async void Changed(object? sender, PropertyChangedEventArgs e)
    {
        if (busy || cancelled) return;
        if (e.PropertyName == nameof(BatchRow.Destination))
        {
            validation.Stop();
            Submit.IsEnabled = SaveButton.IsEnabled = false;
            validation.Start();
        }
        else if (e.PropertyName is nameof(BatchRow.Selected) or nameof(BatchRow.ModeIndex))
            await RunAsync(RefreshAsync);
    }

    private async Task RunAsync(Func<Task> operation)
    {
        if (busy || cancelled) return;
        validation.Stop();
        busy = true;
        KeyNotice.IsEnabled = false;
        Submit.IsEnabled = SaveButton.IsEnabled = false;
        Message.IsVisible = false;
        try
        {
            await operation();
        }
        catch (Exception error)
        {
            Message.Text = error.Message;
            Message.IsVisible = true;
        }
        finally
        {
            busy = false;
            Entries.IsEnabled = true;
            Status.Text = "";
            var selected = Pending();
            var missing = selected.Select(row => row.Info?.KeyRequired).OfType<string>().Where(id => id.Length > 0).Distinct().ToArray();
            KeyNotice.IsEnabled = true;
            KeyNotice.IsVisible = missing.Length > 0;
            KeyWarning.Text = $"Keys required: {string.Join(", ", missing)}";
            Submit.Content = $"Mount selected ({selected.Length})";
            Submit.IsEnabled = SaveButton.IsEnabled = selected.Length > 0 && selected.All(row => row.CanMount);
        }
    }

    private async void LoadKeys(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        if (await KeyFile.LoadAsync(this)) await RefreshAsync();
    });

    private async void RetryKeys(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        InvalidateKeys();
        await RefreshAsync();
    });

    private void InvalidateKeys()
    {
        keyRevision = KeyFile.Revision;
        foreach (var row in rows)
            if (!row.Mounted && row.Info is { Type: not ("vhd" or "vhdx") })
                row.Inspected(null, null);
    }

    private async Task RefreshAsync()
    {
        if (keyRevision != KeyFile.Revision) InvalidateKeys();
        var selected = Pending();
        var unread = selected.Where(row => row.Info is null && row.InspectProblem is null).ToArray();
        Entries.IsEnabled = unread.Length == 0;
        for (var i = 0; i < unread.Length && !cancelled; i++)
        {
            var row = unread[i];
            Status.Text = $"Reading {i + 1} of {unread.Length}…";
            try
            {
                row.Inspected(await MountClient.InfoAsync(row.Request), null);
            }
            catch (FileNotFoundException error) when (Path.GetFileName(error.FileName) == "sgfscrypthost.exe")
            {
                throw;
            }
            catch (Exception error)
            {
                row.Inspected(null, error.Message);
            }
        }
        if (cancelled) return;
        var plans = BatchPlan.Create(selected, rows.Where(row => row.Mounted).Select(row => row.Destination).ToArray());
        for (var i = 0; i < selected.Length; i++)
            selected[i].Plan(plans[i].Destination, plans[i].Error);
    }

    private async void Edit(object? sender, RoutedEventArgs e)
    {
        if (sender is not Button { DataContext: BatchRow row }) return;
        await RunAsync(async () =>
        {
            if (await MountWindow.EditAsync(this, row.Request, row.Disks) is { } request)
                row.Reset(request);
            await RefreshAsync();
        });
    }

    private async void Save(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        var selected = Pending();
        await ProfilePicker.SaveAsync(this, selected.Select(row => row.Prepared(save: true)).ToArray());
    });

    private async void Mount(object? sender, RoutedEventArgs e) => await RunAsync(async () =>
    {
        await RefreshAsync();
        var selected = Pending();
        if (selected.Any(row => !row.CanMount)) return;
        Entries.IsEnabled = false;
        mounting = true;
        try
        {
            for (var i = 0; i < selected.Length; i++)
            {
                var row = selected[i];
                Status.Text = $"Mounting {i + 1} of {selected.Length}…";
                try
                {
                    row.Complete(await MountClient.MountAsync(row.Prepared(save: false)));
                }
                catch (Exception error)
                {
                    row.Failed(error);
                    return;
                }
            }
        }
        finally
        {
            mounting = false;
        }
        Close();
    });

    private void Cancel(object? sender, RoutedEventArgs e) => Close();
}
