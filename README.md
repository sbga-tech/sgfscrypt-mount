# sgfscrypt-mount

sgfscrypt-mount mounts encrypted `.app`, `.opt` and `.pack` files as **read-only drives or folders** on Windows. It decrypts data as you read it, without extracting a second copy of the image. You can also mount VHD and VHDX files directly.

![Active mounts in sgfscrypt-mount, including an application, a pack and an option](docs/images/mounts.png)

## Quick start

On Windows 10 or 11 x64, install [WinFsp](https://github.com/winfsp/winfsp/releases/latest). Extract `sgfscrypt-mount-win-x64.zip` into a writable folder, or [build from source](docs/building.md). Keep the three executables together. You don't need a separate .NET installation or graphics DLLs.

1. Open `sgfscryptgui.exe`. For encrypted images, choose **Load keys…** and select your own key file. The [example](examples/keys.example.json) shows the format.
2. Drop an image onto the window. Choose **Contents** to open the files inside its virtual disk, or **Image** to access the decrypted image itself. Image mode lets you copy an update's VHD even if you don't have its base.
3. Choose a destination and click **Mount**. Approve the Windows prompt, then choose **Open** to browse the files in Explorer.

Closing the GUI leaves mounts open. Choose **Unmount** when you're finished.

The command line works from the same folder:

```powershell
.\sgfscrypt.exe info update.app
.\sgfscrypt.exe mount update.app --image --at X:
.\sgfscrypt.exe unmount X:
```

See [Using sgfscrypt-mount](docs/usage.md) for batches, profiles, network shares and VHD chains, or [Architecture](docs/architecture.md) for how the reader and mount host work.

## License

sgfscrypt-mount is licensed under the [MIT License](LICENSE). Third-party components retain their own terms. The Windows package includes `THIRD-PARTY-NOTICES.txt`.

[WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos](https://github.com/winfsp/winfsp)
