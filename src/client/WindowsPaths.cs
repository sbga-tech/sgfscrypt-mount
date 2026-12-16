using System.ComponentModel;
using System.Runtime.InteropServices;

namespace SgFscrypt.Client;

internal static unsafe partial class WindowsPaths
{
    [StructLayout(LayoutKind.Sequential)]
    private struct NetworkResource
    {
        public uint Scope, Type, DisplayType, Usage;
        public char* LocalName, RemoteName, Comment, Provider;
    }

    [LibraryImport("mpr.dll", EntryPoint = "WNetAddConnection2W", StringMarshalling = StringMarshalling.Utf16)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static partial int AddConnection(in NetworkResource resource, string password, string user, uint flags);

    [LibraryImport("mpr.dll", EntryPoint = "WNetGetConnectionW", StringMarshalling = StringMarshalling.Utf16)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static partial int GetConnection(string drive, char* remote, ref uint length);

    [LibraryImport("kernel32.dll", EntryPoint = "WaitNamedPipeW", StringMarshalling = StringMarshalling.Utf16, SetLastError = true)]
    [DefaultDllImportSearchPaths(DllImportSearchPath.System32)]
    private static partial int WaitNamedPipe(string pipe, uint timeout);

    internal static bool HostPresent(string name)
    {
        if (WaitNamedPipe(@"\\.\pipe\" + name, 1) != 0)
            return true;
        var error = Marshal.GetLastPInvokeError();
        return error switch
        {
            2 => false,
            121 or 231 => true,
            _ => throw new Win32Exception(error)
        };
    }

    internal static void Connect(string image, string user, string password)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(user);
        var path = NetworkPath(Path.GetFullPath(image));
        var share = Path.GetPathRoot(path);
        if (share is null || !share.StartsWith(@"\\", StringComparison.Ordinal) || share.StartsWith(@"\\?\", StringComparison.Ordinal))
            throw new ArgumentException("Network credentials require a path on a network share.");

        const uint disk = 1, temporary = 4;
        fixed (char* remote = share)
        {
            var resource = new NetworkResource { Type = disk, RemoteName = remote };
            var error = AddConnection(in resource, password, user, temporary);
            if (error != 0)
                throw new Win32Exception(error);
        }
    }

    internal static string NetworkPath(string path)
    {
        if (path.StartsWith(@"\\?\UNC\", StringComparison.OrdinalIgnoreCase))
            return string.Concat(@"\\", path.AsSpan(8));
        if (path[1] != ':' || new DriveInfo(path).DriveType != DriveType.Network)
            return path;

        const int moreData = 234;
        var drive = path[..2];
        uint length = 260;
        Span<char> buffer = stackalloc char[(int)length];
        int error;
        fixed (char* remote = buffer)
            error = GetConnection(drive, remote, ref length);
        if (error == moreData)
        {
            buffer = new char[length];
            fixed (char* remote = buffer)
                error = GetConnection(drive, remote, ref length);
        }
        if (error != 0)
            throw new Win32Exception(error);
        return Path.Join(buffer[..buffer.IndexOf('\0')], path.AsSpan(3));
    }

    internal static string Destination(string value, string directory)
    {
        ArgumentException.ThrowIfNullOrWhiteSpace(value);
        if (value is [_, ':'] or [_, ':', '\\' or '/'])
        {
            if (!char.IsAsciiLetter(value[0]))
                throw new ArgumentException($"Invalid drive letter: {value}");
            return char.ToUpperInvariant(value[0]) + ":";
        }
        var path = Path.GetFullPath(value, directory);
        if (path.StartsWith(@"\\", StringComparison.Ordinal) || new DriveInfo(path).DriveType == DriveType.Network)
            throw new ArgumentException($"The mount folder must be local: {path}");
        return Path.TrimEndingDirectorySeparator(path);
    }
}
