# How mounting works

The [image reader](../src/core/image.h) exposes the decrypted payload as a read-only byte range. `sgfscrypt::inspect` returns image metadata. `sgfscrypt::Image` takes the path and a key, and `read` fills a caller-provided buffer at a payload offset. The reader has no dependency on the GUI, Windows service or filesystem driver.

## From an image to files

The [disk backend](../src/disk) presents a virtual `disk.vhdx` file through WinFsp. It supplies the disk metadata and partition layout, then maps reads of the partition to the encrypted backing file. Windows attaches this disk read-only and recognizes the filesystem. No full decrypted disk copy is written to storage.

**Image** exposes that filesystem directly. **Contents** searches it for an internal VHD or VHDX and exposes the attached disk chain instead. If there is no internal disk, Contents exposes the filesystem directly. Standalone VHD and VHDX inputs go straight to the Windows Virtual Disk API.

For a differencing disk, the host opens the newest layer and supplies its parents in reverse order, ending at the base. A user-supplied child becomes the newest layer. The same caller can share an encrypted source across several mounts. Removing one mount keeps the source open while another mount still uses it.

## Processes and access

The [desktop app](../src/gui) and [CLI](../src/cli) use the same [client](../src/client). Inspection runs locally without elevation. Mount, list and unmount requests go over a local named pipe to the elevated [mount host](../src/host), which runs on demand, manually for the current session or as a Windows service.

The host opens source files as the requesting Windows user. The caller's Windows identity determines which mounts the client can list and unmount. The attached disk grants that caller read access; permissions within the filesystem still apply. Only an administrator can switch an on-demand host to manual mode. This changes its lifetime in place. The host accepts an administrator's stop request only when all mounts are closed.

A folder mount has a cleanup process that watches for the host to exit. It checks the folder identity and volume name before removing a stale mount point. Normal unmounting releases the visible mount, then the attached disk and any unused sources.

[WinFsp - Windows File System Proxy, Copyright (C) Bill Zissimopoulos](https://github.com/winfsp/winfsp)
