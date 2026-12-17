using System.Diagnostics;
using System.IO.Pipes;
using System.Security.Principal;
using System.Text;

namespace SgFscrypt.Client;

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
        var reply = await SendAsync(data, true, cancellationToken).ConfigureAwait(false);
        return reply?.Mounts is [var mount] ? mount : throw new InvalidDataException("The mount host did not return the mounted image.");
    }

    public static async Task<MountedImage[]> ListAsync(CancellationToken cancellationToken = default)
    {
        var reply = await SendAsync(Protocol.Encode(new Request("list")), false, cancellationToken).ConfigureAwait(false);
        if (reply is null)
            return [];
        return reply.Mounts ?? throw new InvalidDataException("The mount host did not return a list of mounted images.");
    }

    public static async Task UnmountAsync(string at, CancellationToken cancellationToken = default)
    {
        var target = WindowsPaths.Destination(at, Environment.CurrentDirectory);
        var data = Protocol.Encode(new Request("unmount") { At = target });
        if (await SendAsync(data, false, cancellationToken).ConfigureAwait(false) is null)
            throw new InvalidOperationException($"No image is mounted at {target}.");
    }

    public static async Task UnmountAllAsync(CancellationToken cancellationToken = default)
    {
        var data = Protocol.Encode(new Request("unmount") { All = true });
        _ = await SendAsync(data, false, cancellationToken).ConfigureAwait(false);
    }

    public static Task InstallServiceAsync(CancellationToken cancellationToken = default) => RunServiceCommandAsync("install", cancellationToken);
    public static Task UninstallServiceAsync(CancellationToken cancellationToken = default) => RunServiceCommandAsync("uninstall", cancellationToken);

    private static async Task RunServiceCommandAsync(string command, CancellationToken token)
    {
        token.ThrowIfCancellationRequested();
        using var process = Elevate(command);
        await process.WaitForExitAsync(token).ConfigureAwait(false);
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

    private static async Task<Response?> SendAsync(byte[] data, bool start, CancellationToken token)
    {
        using var pipe = new NamedPipeClientStream(".", PipeName, PipeDirection.InOut,
            PipeOptions.Asynchronous, TokenImpersonationLevel.Impersonation);
        if (start)
            await Startup.WaitAsync(token).ConfigureAwait(false);
        try
        {
            var online = WindowsPaths.HostPresent(PipeName);
            if (!online && !start)
                return null;
            token.ThrowIfCancellationRequested();
            using var process = online ? null : Elevate("run");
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
            if (start)
                Startup.Release();
        }
        pipe.ReadMode = PipeTransmissionMode.Message;
        await pipe.WriteAsync(data, token).ConfigureAwait(false);
        return await Protocol.ReadAsync(pipe, token).ConfigureAwait(false);
    }
}
