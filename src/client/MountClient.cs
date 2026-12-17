using System.Diagnostics;
using System.IO.Pipes;
using System.Security.Principal;
using System.Text;

namespace SgFscrypt.Client;

public enum HostMode { Stopped, OnDemand, Manual, Installed, Unknown }

public sealed record MountStatus(MountedImage[] Mounts, HostMode Mode, bool CanStop)
{
    public string Description => Mode switch
    {
        HostMode.Stopped => "Service stopped",
        HostMode.OnDemand => "Running on demand",
        HostMode.Manual => "Started manually",
        HostMode.Installed => "Windows service running",
        _ => "Service running"
    };
}

public static class MountClient
{
    private const string PipeName = "sgfscrypt.mount.v1";
    private static readonly string Host = Path.Combine(AppContext.BaseDirectory, "sgfscrypthost.exe");
    private static readonly SemaphoreSlim Startup = new(1, 1);

    public static void Connect(string image, string user, string password) => WindowsPaths.Connect(image, user, password);

    public static async Task<ImageInfo> InfoAsync(MountRequest request, CancellationToken cancellationToken = default)
    {
        var data = await PrepareAsync("info", request, cancellationToken).ConfigureAwait(false);
        var reply = await InspectAsync(data, cancellationToken).ConfigureAwait(false);
        return reply.Info ?? throw new InvalidDataException("The mount host did not return image information.");
    }

    public static Task ValidateKeysAsync(string path) =>
        InspectAsync(Protocol.Encode(new Request("validateKeys") { Image = path }), CancellationToken.None);

    private static async Task<Response> InspectAsync(byte[] data, CancellationToken cancellationToken)
    {
        using var process = Start(new ProcessStartInfo(Host, "inspect")
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardInput = true,
            RedirectStandardOutput = true,
            StandardInputEncoding = new UTF8Encoding(false)
        });
        await process.StandardInput.BaseStream.WriteAsync(data, cancellationToken).ConfigureAwait(false);
        process.StandardInput.Close();
        var reply = await Protocol.ReadAsync(process.StandardOutput.BaseStream, cancellationToken).ConfigureAwait(false);
        await process.WaitForExitAsync(cancellationToken).ConfigureAwait(false);
        CheckExit(process);
        return reply;
    }

    public static async Task<MountedImage> MountAsync(MountRequest request, CancellationToken cancellationToken = default)
    {
        var data = await PrepareAsync("mount", request, cancellationToken).ConfigureAwait(false);
        var reply = await SendAsync(data, "run", cancellationToken).ConfigureAwait(false);
        return reply?.Mounts is [var mount] ? mount : throw new InvalidDataException("The mount host did not return the mounted image.");
    }

    public static async Task<MountedImage[]> ListAsync(CancellationToken cancellationToken = default) =>
        (await StatusAsync(cancellationToken).ConfigureAwait(false)).Mounts;

    public static async Task<MountStatus> StatusAsync(CancellationToken cancellationToken = default)
    {
        var reply = await SendAsync(Protocol.Encode(new Request("list")), null, cancellationToken).ConfigureAwait(false);
        if (reply is null) return new([], HostMode.Stopped, false);
        return ReadStatus(reply);
    }

    private static MountStatus ReadStatus(Response reply)
    {
        var mounts = reply.Mounts ?? throw new InvalidDataException("The mount host did not return a list of mounted images.");
        var mode = reply.HostMode switch
        {
            "onDemand" => HostMode.OnDemand,
            "manual" => HostMode.Manual,
            "installed" => HostMode.Installed,
            _ => HostMode.Unknown
        };
        return new(mounts, mode, reply.CanStop);
    }

    public static async Task StartServiceAsync(CancellationToken cancellationToken = default)
    {
        var reply = await SendAsync(Protocol.Encode(new Request("list")), "start", cancellationToken).ConfigureAwait(false);
        var status = ReadStatus(reply!);
        if (status.Mode == HostMode.OnDemand)
            await RunServiceCommandAsync("keep", cancellationToken).ConfigureAwait(false);
        else if (status.Mode == HostMode.Unknown)
            throw new InvalidOperationException("The running host does not report its mode. Unmount all images and restart it with this version.");
    }

    public static async Task StopServiceAsync(CancellationToken cancellationToken = default)
    {
        var status = await StatusAsync(cancellationToken).ConfigureAwait(false);
        if (status.Mode == HostMode.Stopped) return;
        if (!status.CanStop) throw new InvalidOperationException(MountsActive);
        await RunServiceCommandAsync("stop", cancellationToken).ConfigureAwait(false);
    }

    private const string MountsActive = "Unmount all images before stopping the service.";

    public static async Task UnmountAsync(string at, CancellationToken cancellationToken = default)
    {
        var target = WindowsPaths.Destination(at, Environment.CurrentDirectory);
        var data = Protocol.Encode(new Request("unmount") { At = target });
        if (await SendAsync(data, null, cancellationToken).ConfigureAwait(false) is null)
            throw new InvalidOperationException($"No image is mounted at {target}.");
    }

    public static async Task UnmountAllAsync(CancellationToken cancellationToken = default)
    {
        var data = Protocol.Encode(new Request("unmount") { All = true });
        _ = await SendAsync(data, null, cancellationToken).ConfigureAwait(false);
    }

    public static Task InstallServiceAsync(CancellationToken cancellationToken = default) => RunServiceCommandAsync("install", cancellationToken);
    public static Task UninstallServiceAsync(CancellationToken cancellationToken = default) => RunServiceCommandAsync("uninstall", cancellationToken);

    private static async Task RunServiceCommandAsync(string command, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        using var process = Elevate(command);
        await process.WaitForExitAsync(token).ConfigureAwait(false);
        if (command == "stop" && process.ExitCode == 170)
            throw new InvalidOperationException(MountsActive);
        if (command == "keep" && process.ExitCode == 1062)
            throw new InvalidOperationException("The on-demand host exited while waiting for approval. Start the service again.");
        if (command == "install" && process.ExitCode != 0)
            throw new InvalidOperationException($"Service installation failed (code {process.ExitCode}). Copy the entire release folder to Program Files and run the install command from there.");
        CheckExit(process);
    }

    private static Process Start(ProcessStartInfo options)
    {
        if (!File.Exists(Host))
            throw new FileNotFoundException("sgfscrypthost.exe is missing. Restore it beside the application and reopen the images.", Host);
        return Process.Start(options) ?? throw new InvalidOperationException("Could not start sgfscrypthost.exe.");
    }

    private static Process Elevate(string command) => Start(new ProcessStartInfo(Host, command)
    {
        UseShellExecute = true,
        Verb = "runas",
        WindowStyle = ProcessWindowStyle.Hidden,
        WorkingDirectory = AppContext.BaseDirectory
    });

    private static void CheckExit(Process process)
    {
        if (process.ExitCode != 0)
            throw new InvalidOperationException($"The mount host exited with code {process.ExitCode}.");
    }

    private static Task<byte[]> PrepareAsync(string command, MountRequest request, CancellationToken token) => Task.Run(() =>
    {
        var directory = Environment.CurrentDirectory;
        var entry = Profile.Resolve(request, directory);
        var image = WindowsPaths.NetworkPath(entry.Image);
        if ((File.GetAttributes(image) & FileAttributes.Directory) != 0)
            throw new InvalidDataException($"Expected an image file, not a directory: {image}");
        var contents = entry.Mode == "contents";
        return Protocol.Encode(new Request(command)
        {
            Image = image,
            Mode = entry.Mode,
            At = entry.At,
            Parents = contents && entry.Parents.Length > 0 ? Array.ConvertAll(entry.Parents, WindowsPaths.NetworkPath) : null,
            Search = contents && entry.Search.Length > 0 ? Array.ConvertAll(entry.Search, WindowsPaths.NetworkPath) : null,
            Candidates = contents && entry.Candidates.Length > 0
                ? Array.ConvertAll(entry.Candidates, path => WindowsPaths.NetworkPath(Path.GetFullPath(path, directory))) : null,
            Vhd = contents ? entry.Vhd : null,
            Child = contents && entry.Child is not null ? WindowsPaths.NetworkPath(entry.Child) : null
        });
    }, token);

    private static async Task<Response?> SendAsync(byte[] data, string? start, CancellationToken token)
    {
        using var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut,
            PipeOptions.Asynchronous, TokenImpersonationLevel.Impersonation);
        if (start is not null)
            await Startup.WaitAsync(token).ConfigureAwait(false);
        try
        {
            var online = WindowsPaths.HostPresent(PipeName);
            if (!online && start is null)
                return null;
            token.ThrowIfCancellationRequested();
            using var process = online ? null : Elevate(start!);
            try
            {
                await pipe.ConnectAsync(30000, token).ConfigureAwait(false);
            }
            catch (TimeoutException) when (process is { HasExited: true })
            {
                CheckExit(process);
                throw;
            }
        }
        finally
        {
            if (start is not null)
                Startup.Release();
        }
        pipe.ReadMode = PipeTransmissionMode.Message;
        await pipe.WriteAsync(data, token).ConfigureAwait(false);
        return await Protocol.ReadAsync(pipe, token).ConfigureAwait(false);
    }
}
