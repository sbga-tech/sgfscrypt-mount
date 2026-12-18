# Using sgfscrypt-mount

## Choose what to open

Drop files from Explorer onto the sgfscrypt-mount window or choose **Mount image…**. You can open `.app`, `.opt`, `.pack`, `.vhd`, `.vhdx` and JSON mount profiles.

- **Contents** opens the files inside the virtual disk, combining an update with its parents. If the image has no internal disk, you get the files directly.
- **Image** opens the decrypted filesystem itself. Choose this to copy an internal VHD without mounting it or finding its parents.

The destination can be an unused drive letter or an empty folder on a local NTFS drive. Without a destination, sgfscrypt-mount suggests a folder under `C:\Mounts` such as `TEST_1.10.00`, `TEST_A001` or `SYS_0001.00.00`. Image mode adds `_Image`. If the folder is in use, sgfscrypt-mount adds a build timestamp when available, then a number if needed.

## Keys

Choose **Load keys…** or put `keys.json` beside `sgfscrypthost.exe`. Loading validates the selected file and asks before replacing the entire existing file. It does not merge entries. If you added the file by hand, choose **Retry**.

Use the game ID for applications, `OPT` for options and `PACK` for packs. Each entry has a `key` and an `iv`, each written as 32 hexadecimal digits. The [sample file](../examples/keys.example.json) uses a public test vector. Keep your own file private.

## Batches and profiles

![Reviewing a batch with a base dependency, an option and an image-only mount](images/batch.png)

Drop more files or profiles onto **Mount images** to append them. Each checked row creates a separate mount. To use a base as a parent without giving it its own drive, uncheck its row. Removing a row also removes it from the batch's parent candidates. Neither action deletes the source file.

Choose **Edit…** to change a parent, add a child disk or select a network account. Resolve missing parents and conflicting destinations before mounting. If a later entry fails, completed mounts remain open.

**Save profile…** saves checked entries in the batch window or current mounts in the main window. Open the resulting JSON file to recreate the setup. The profile records file paths, not passwords or keys. Review the paths before sharing it.

The [example profile](../examples/mounts.example.json) mounts an application update, an option and a pack. Each entry needs an `image`. You can specify `at`, `parents`, `child`, `vhd` and `mode` (`contents` or `image`). A `search` array on an entry or the document supplies additional parent folders. Relative paths start at the profile's directory.

## Command line

Run these examples in PowerShell from the application folder. `info` reads metadata without mounting or requesting elevation.

```powershell
.\sgfscrypt.exe info update.app
.\sgfscrypt.exe mount update.app --at X:
.\sgfscrypt.exe mount update.app --image --at Y:
.\sgfscrypt.exe mount A001.opt --at C:\Mount\Option\A001
.\sgfscrypt.exe mount system.pack
.\sgfscrypt.exe list
.\sgfscrypt.exe unmount X:
.\sgfscrypt.exe unmount --all
```

Use `.\sgfscrypt.exe mount setup.json` to mount a profile in order. Configure each destination and disk chain in the profile itself.

### Parents and child disks

For encrypted images, sgfscrypt-mount checks other batch candidates first, then the image's directory, then any profile search folders. If the base is missing or ambiguous, choose it explicitly. Repeat `--parent` from the oldest base to the nearest parent. `--child` adds an existing differencing VHD or VHDX on top. All layers remain read-only.

```powershell
.\sgfscrypt.exe mount update.app --parent base.app --at X:
.\sgfscrypt.exe mount update.app --parent base.app --child test.vhd --at X:
.\sgfscrypt.exe mount update.vhd --parent base.vhd
.\sgfscrypt.exe mount system.pack --vhd vhd\internal_0.vhd
```

sgfscrypt-mount looks for internal disks at the root and in `vhd\`. When several disks match, use `--vhd` with the relative path. Use `--image` without chain options to bypass the internal disk entirely.

### Network shares

Use a share as the source, not the mount destination. Windows uses your existing access. To connect as another user, specify the account and enter the password at the prompt:

```powershell
.\sgfscrypt.exe mount \\server\share\update.app --user DOMAIN\name
```

If a connection drops, close files on the affected mount, unmount it and reopen the image after reconnecting.

## Windows integration

Open **… → File associations…** to register this copy of sgfscrypt-mount for your Windows account. Choose sgfscrypt-mount in Windows Default Apps to open `.app`, `.opt` and `.pack` by double-clicking. Remove the registration before moving or deleting the application folder.

Mounting starts the host on demand. It stays running while anyone has images mounted and exits 30 seconds after the last unmount. Checking status or leaving the GUI open does not extend that time.

To keep the host available between mounts, choose **… → Start service** before mounting or **… → Keep running** while it is running on demand. Both keep it running until you stop it or sign out. Existing mounts stay open. Choose **Stop service** after everyone has unmounted their images.

The CLI uses `start` for both starting and keeping the host running. Checking status does not start the host or request administrator permission. Windows asks for approval when you change how the host runs.

```powershell
.\sgfscrypt.exe service status
.\sgfscrypt.exe service start
.\sgfscrypt.exe service stop
```

To run the optional service at Windows startup, unmount everything and copy the complete application folder under `Program Files`. Run `.\sgfscrypt.exe service install` from that folder. Use the clients from the same folder and place `keys.json` beside the installed host with administrator permission. The installed service starts at boot, stays running across sign-outs and does not mount images automatically. Starting it manually does not change its installed mode. Unmount everything before running `.\sgfscrypt.exe service uninstall`.

[WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos](https://github.com/winfsp/winfsp)
