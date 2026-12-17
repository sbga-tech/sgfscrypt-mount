using System.CommandLine;
using System.ComponentModel;
using System.Text;
using System.Text.Json;
using SgFscrypt.Client;

var root = new RootCommand("Open APP, OPT, PACK, VHD and VHDX files or JSON profiles read-only.\n" +
    "WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos\nhttps://github.com/winfsp/winfsp");
root.Subcommands.Add(FileCommand(true));
root.Subcommands.Add(FileCommand(false));
var list = new Command("list", "Show mounted images and their locations.");
list.SetAction(async (_, token) =>
{
    foreach (var mount in await MountClient.ListAsync(token))
        ShowMount(mount);
});
root.Subcommands.Add(list);
root.Subcommands.Add(UnmountCommand());
root.Subcommands.Add(ServiceCommand());

try
{
    return await root.Parse(args).InvokeAsync(new InvocationConfiguration { EnableDefaultExceptionHandler = false });
}
catch (OperationCanceledException)
{
    return 130;
}
catch (HostException ex)
{
    Console.Error.WriteLine(ex.Message);
    foreach (var choice in ex.Choices)
        Console.Error.WriteLine($"  {choice}");
    return 1;
}
catch (Exception ex) when (ex is ArgumentException or InvalidOperationException or IOException or InvalidDataException
    or UnauthorizedAccessException or Win32Exception or JsonException or TimeoutException or NotSupportedException)
{
    Console.Error.WriteLine(ex.Message);
    return 1;
}

static Command FileCommand(bool mount)
{
    var command = mount
        ? new Command("mount", "Open the contents of a file or profile. Example: sgfscrypt mount game.app --at X:")
        : new Command("info", "Inspect a file or profile without mounting it.");
    var file = new Argument<string>("FILE") { Description = "An APP, OPT, PACK, VHD, VHDX or JSON profile." };
    var user = new Option<string>("--user") { HelpName = "USER", Description = "Prompt for a password for the file's network share." };
    var image = new Option<bool>("--image") { Description = "Open the decrypted filesystem without parents or an inner disk." };
    var parent = new Option<string[]>("--parent")
    {
        HelpName = "FILE", Arity = ArgumentArity.OneOrMore,
        Description = "Specify a parent file. Repeat from the base to the nearest parent."
    };
    var child = new Option<string>("--child") { HelpName = "VHD", Description = "Open a child VHD or VHDX on top of the chain." };
    var at = new Option<string>("--at") { HelpName = "PATH", Description = "Use a drive letter such as X: or an empty local folder." };
    var vhd = new Option<string>("--vhd") { HelpName = "NAME", Description = "Select an inner VHD or VHDX by relative path." };
    command.Arguments.Add(file);
    command.Options.Add(user);
    if (mount)
    {
        command.Options.Add(image);
        command.Options.Add(parent);
        command.Options.Add(child);
        command.Options.Add(at);
        command.Options.Add(vhd);
    }
    command.SetAction(async (result, token) =>
    {
        var path = result.GetRequiredValue(file);
        var profile = path.EndsWith(".json", StringComparison.OrdinalIgnoreCase);
        var raw = mount && result.GetValue(image);
        var entry = mount ? new MountRequest
        {
            Image = path, Mode = raw ? "image" : "contents", Parents = result.GetValue(parent) ?? [],
            Child = result.GetValue(child), Vhd = result.GetValue(vhd), At = result.GetValue(at)
        } : new MountRequest { Image = path };
        var chain = entry.Parents.Length > 0 || entry.Child is not null || entry.Vhd is not null;
        if (raw && chain)
            throw new ArgumentException("Use --image without --parent, --child or --vhd.");
        if (profile && (chain || entry.At is not null))
            throw new ArgumentException("Set parents, child, vhd and at on each mount in the JSON profile.");
        if (result.GetValue(user) is { } username)
            MountClient.Connect(path, username, ReadPassword());

        MountRequest[] requests = profile ? Profile.Load(path) : [entry];
        foreach (var request in requests)
        {
            if (mount)
                ShowMount(await MountClient.MountAsync(raw ? request with { Mode = "image" } : request, token));
            else
                ShowInfo(await MountClient.InfoAsync(request, token));
        }
    });
    return command;
}

static Command UnmountCommand()
{
    var command = new Command("unmount", "Remove a mount by drive letter or folder. Example: sgfscrypt unmount X:");
    var path = new Argument<string>("PATH") { Arity = ArgumentArity.ZeroOrOne, Description = "The drive letter or mount folder." };
    var all = new Option<bool>("--all") { Description = "Unmount all images." };
    command.Arguments.Add(path);
    command.Options.Add(all);
    command.SetAction(async (result, token) =>
    {
        var at = result.GetValue(path);
        if (result.GetValue(all) == (at is not null))
            throw new ArgumentException("Specify a mount path or --all, but not both.");
        if (at is null)
            await MountClient.UnmountAllAsync(token);
        else
            await MountClient.UnmountAsync(at, token);
    });
    return command;
}

static Command ServiceCommand()
{
    var service = new Command("service", "Manage the mount host or installed Windows service.");
    var start = new Command("start", "Start the host or keep it running until stopped or signed out.");
    var stop = new Command("stop", "Stop the host after all images are unmounted.");
    var status = new Command("status", "Show whether the host is stopped, on demand, manual or installed.");
    start.SetAction((_, token) => MountClient.StartServiceAsync(token));
    stop.SetAction((_, token) => MountClient.StopServiceAsync(token));
    status.SetAction(async (_, token) => Console.WriteLine((await MountClient.StatusAsync(token)).Description));
    service.Subcommands.Add(start);
    service.Subcommands.Add(stop);
    service.Subcommands.Add(status);
    var install = new Command("install", "Install and start the mount service from a release folder under Program Files.");
    var uninstall = new Command("uninstall", "Remove the mount service.");
    install.SetAction((_, token) => MountClient.InstallServiceAsync(token));
    uninstall.SetAction((_, token) => MountClient.UninstallServiceAsync(token));
    service.Subcommands.Add(install);
    service.Subcommands.Add(uninstall);
    return service;
}

static string ReadPassword()
{
    if (Console.IsInputRedirected)
        throw new InvalidOperationException("--user requires an interactive console.");
    Console.Error.Write("Password: ");
    var password = new StringBuilder();
    while (true)
    {
        var key = Console.ReadKey(intercept: true);
        if (key.Key == ConsoleKey.Enter)
        {
            Console.Error.WriteLine();
            return password.ToString();
        }
        if (key.Key == ConsoleKey.Escape)
            throw new OperationCanceledException();
        if (key.Key == ConsoleKey.Backspace && password.Length > 0)
            password.Length--;
        else if (!char.IsControl(key.KeyChar))
            password.Append(key.KeyChar);
    }
}

static void ShowMount(MountedImage mount)
{
    Console.WriteLine($"{mount.At}\t{mount.Mode}\t{mount.Image}");
    Show("Inner disk", mount.Vhd);
    Show("Child", mount.Child);
}

static void ShowInfo(ImageInfo info)
{
    Show("File", info.Image);
    Show("Type", info.Type);
    Show("Game", info.Game);
    Show("Platform", info.Platform);
    Show("Version", info.Version);
    Show("Base", info.Base);
    Show("Date", info.Date);
    Show("Size", $"{info.Size} bytes");
    Show("Filesystem", info.Filesystem);
    Show("Destination", info.Destination);
    foreach (var parent in info.Parents)
        Show("Parent", parent);
    foreach (var candidate in info.Choices)
        Show("Possible parent", candidate);
    Show("Missing parent", info.Missing);
    Show("Warning", info.Warning);
}

static void Show(string label, string value)
{
    if (value.Length > 0)
        Console.WriteLine($"{label}: {value}");
}
