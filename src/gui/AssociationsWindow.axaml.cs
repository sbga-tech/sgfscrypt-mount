using Avalonia.Controls;
using Avalonia.Interactivity;
using Microsoft.Win32;

namespace SgFscrypt.Gui;

public sealed partial class AssociationsWindow : Window
{
    private readonly FileAssociations? associations;

    public AssociationsWindow()
    {
        InitializeComponent();
        var exe = Environment.ProcessPath;
        associations = exe is null || string.Equals(Path.GetFileName(exe), "dotnet.exe", StringComparison.OrdinalIgnoreCase)
            ? null
            : new FileAssociations(Registry.CurrentUser, exe);
        ShowState();
    }

    private void ShowState()
    {
        var state = associations?.State() ?? AssociationState.Absent;
        Status.Text = associations is null ? "Open the sgfscrypt-mount program file itself to change these settings"
            : state switch
            {
                AssociationState.Current => "Available in Open with and Default apps",
                AssociationState.Outdated => "Registration needs updating for this copy of sgfscrypt-mount",
                _ => "Not available in Open with or Default apps"
            };
        AddButton.Content = state == AssociationState.Outdated ? "Update" : "Add";
        AddButton.IsEnabled = associations is not null && state != AssociationState.Current;
        RemoveButton.IsEnabled = state == AssociationState.Current;
    }

    private void Run(Action action)
    {
        try
        {
            action();
            Message.Text = "";
        }
        catch (Exception error)
        {
            Message.Text = error.Message;
        }
        MessageArea.IsVisible = Message.Text.Length > 0;
        ShowState();
    }

    private void Add(object? sender, RoutedEventArgs e) => Run(() =>
    {
        associations!.Register();
        DefaultApps.NotifyChanged();
    });

    private void Remove(object? sender, RoutedEventArgs e) => Run(() =>
    {
        associations!.Remove();
        DefaultApps.NotifyChanged();
    });

    private void OpenDefaultApps(object? sender, RoutedEventArgs e) => Run(DefaultApps.OpenSettings);

    private void Close(object? sender, RoutedEventArgs e) => Close();
}
