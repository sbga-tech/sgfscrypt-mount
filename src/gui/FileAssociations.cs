using System.Diagnostics;
using System.Runtime.InteropServices;
using Microsoft.Win32;

namespace SgFscrypt.Gui;

internal enum AssociationState { Absent, Outdated, Current }

internal sealed class FileAssociations
{
    internal const string AppName = "sgfscrypt-mount";
    internal const string ProgId = "SgFscrypt.Image";
    internal static readonly string[] Extensions = [".app", ".opt", ".pack"];

    private const string ProgIdPath = @"Software\Classes\" + ProgId;
    private const string CommandPath = ProgIdPath + @"\shell\open\command";
    private const string VendorPath = @"Software\SgFscryptMount";
    private const string CapabilitiesPath = VendorPath + @"\Capabilities";
    private const string RegisteredPath = @"Software\RegisteredApplications";
    private const string MappingPath = CapabilitiesPath + @"\FileAssociations";
    private const string ImageLabel = "SgFscrypt image";
    private const string Description = "Open and mount encrypted images";

    private readonly RegistryKey root;
    private readonly string command;

    public FileAssociations(RegistryKey root, string exe)
    {
        if (!Path.IsPathFullyQualified(exe) || exe.Contains('"'))
            throw new ArgumentException("The sgfscrypt-mount program path must be a full path without quotes.", nameof(exe));
        this.root = root;
        command = $"\"{exe}\" \"%1\"";
    }

    private static string OpenWithPath(string extension) => $@"Software\Classes\{extension}\OpenWithProgids";

    public AssociationState State()
    {
        var command = Read(CommandPath, null) as string;
        var capabilities = Read(RegisteredPath, AppName) as string;
        if (command is null && capabilities is null)
            return AssociationState.Absent;
        var current = string.Equals(command, this.command, StringComparison.OrdinalIgnoreCase) && capabilities == CapabilitiesPath
            && Extensions.All(extension => Read(OpenWithPath(extension), ProgId) is not null && Read(MappingPath, extension) as string == ProgId);
        return current ? AssociationState.Current : AssociationState.Outdated;
    }

    public void Register()
    {
        using (var progId = root.CreateSubKey(ProgIdPath))
        {
            progId.SetValue(null, ImageLabel);
            using var command = progId.CreateSubKey(@"shell\open\command");
            command.SetValue(null, this.command);
        }
        foreach (var extension in Extensions)
        {
            using var openWith = root.CreateSubKey(OpenWithPath(extension));
            openWith.SetValue(ProgId, Array.Empty<byte>(), RegistryValueKind.None);
        }
        using (var capabilities = root.CreateSubKey(CapabilitiesPath))
        {
            capabilities.SetValue("ApplicationName", AppName);
            capabilities.SetValue("ApplicationDescription", Description);
            using var associations = capabilities.CreateSubKey("FileAssociations");
            foreach (var extension in Extensions)
                associations.SetValue(extension, ProgId);
        }
        using var registered = root.CreateSubKey(RegisteredPath);
        registered.SetValue(AppName, CapabilitiesPath);
    }

    public void Remove()
    {
        if (State() != AssociationState.Current)
            throw new InvalidOperationException("This copy is not registered. Update the registration first.");
        RemoveValue(RegisteredPath, AppName, CapabilitiesPath);
        foreach (var extension in Extensions)
        {
            using var openWith = root.OpenSubKey(OpenWithPath(extension), writable: true);
            openWith?.DeleteValue(ProgId, throwOnMissingValue: false);
            RemoveValue(MappingPath, extension, ProgId);
        }
        RemoveValue(CommandPath, "", command);
        RemoveValue(ProgIdPath, "", ImageLabel);
        RemoveValue(CapabilitiesPath, "ApplicationName", AppName);
        RemoveValue(CapabilitiesPath, "ApplicationDescription", Description);
        foreach (var path in new[] { CommandPath, ProgIdPath + @"\shell\open", ProgIdPath + @"\shell", ProgIdPath,
                                     MappingPath, CapabilitiesPath, VendorPath })
        {
            using var key = root.OpenSubKey(path);
            if (key is { SubKeyCount: 0, ValueCount: 0 })
                root.DeleteSubKey(path, throwOnMissingSubKey: false);
        }
    }

    private void RemoveValue(string path, string name, string expected)
    {
        using var key = root.OpenSubKey(path, writable: true);
        if (key is not null && string.Equals(key.GetValue(name) as string, expected, StringComparison.OrdinalIgnoreCase))
            key.DeleteValue(name, throwOnMissingValue: false);
    }

    private object? Read(string path, string? name)
    {
        using var key = root.OpenSubKey(path);
        return key?.GetValue(name);
    }
}

internal static class DefaultApps
{
    private const int AssociationsChanged = 0x08000000;

    [DllImport("shell32.dll", EntryPoint = "SHChangeNotify", ExactSpelling = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static extern void ChangeNotify(int eventId, uint flags, nint item1, nint item2);

    public static void NotifyChanged() => ChangeNotify(AssociationsChanged, 0, 0, 0);

    public static void OpenSettings()
    {
        using var process = Process.Start(new ProcessStartInfo("ms-settings:defaultapps") { UseShellExecute = true });
    }
}
