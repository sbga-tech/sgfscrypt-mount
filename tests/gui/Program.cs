using Avalonia;
using Avalonia.Controls;
using Avalonia.Headless;
using Avalonia.VisualTree;
using SgFscrypt.Client;
using SgFscrypt.Gui;

if (args is not [var output])
    throw new ArgumentException("Expected an output directory for screenshots.");
Directory.CreateDirectory(output);
AppBuilder.Configure<App>()
    .UseSkia()
    .UseHeadless(new AvaloniaHeadlessPlatformOptions { UseHeadlessDrawing = false })
    .SetupWithoutStarting();

void Capture(Window window, string name)
{
    window.Show();
    using var frame = window.CaptureRenderedFrame() ?? throw new InvalidOperationException($"No frame for {name}.");
    frame.Save(Path.Combine(output, name + ".png"));
    Console.WriteLine($"{name}: {frame.PixelSize}");
    window.Close();
}

const string source = @"C:\Images\Update.app";
const string parent = @"C:\Images\Patch.app";
const string first = @"C:\Images\Base.app";
const string second = @"D:\Backup\Base.app";
const string child = @"C:\Images\Child.vhdx";
var destination = @"C:\Mounts\Update";
var images = MainModel.Batch([source, parent]);
var request = images[0];
if (request.Candidates is not [source, parent])
    throw new InvalidOperationException("The batch lost a parent candidate.");

Capture(new MainWindow(), "empty");
Capture(new AssociationsWindow(), "associations");
var active = new MainWindow();
active.ShowMounts([
    new MountedImage { Image = source, Mode = "contents", At = destination, Vhd = "System.vhd", Parents = [first, parent] },
    new MountedImage { Image = @"D:\Archive\System.pack", Mode = "image", At = "S:", Filesystem = "NTFS" },
    new MountedImage { Image = @"D:\Archive\System.pack", Mode = "contents", At = @"C:\Mounts\Preview\System\Versions\Expanded\TestConfiguration\SystemFiles", Filesystem = "NTFS" },
    new MountedImage { Image = @"D:\Archive\A001.opt", Mode = "contents", At = @"C:\Mounts\A001", Filesystem = "exFAT" }
]);
active.Show();
active.UpdateLayout();
var list = active.GetVisualDescendants().OfType<ScrollViewer>().Single(v => v.Content is ItemsControl);
if (list.Viewport.Height <= 0 || list.Extent.Height > list.Viewport.Height)
    throw new InvalidOperationException("Four mounts must fit without scrolling at the default window size.");
Capture(active, "active");

var info = new ImageInfo
{
    Image = source, Type = "app", Version = "1.30", Size = 12L << 30, Game = "ABCD", Date = "2025-12-10",
    Filesystem = "NTFS", Destination = destination, ImageDestination = destination + "_Image", Missing = "1.00", Parents = [parent]
};
var missing = new MountModel(request, 1, images.Count) { Info = info };
if (missing.CanMount || missing.WithParent(first).Parents is not [first, parent])
    throw new InvalidOperationException("A missing ancestor must be resolved before the nearer parent.");
Capture(new MountWindow(missing), "missing");
var needsKey = missing with { Info = info with { Warning = "No key for ABCD. Put keys.json beside sgfscrypthost.exe or in C:\\ProgramData\\sgfscrypt.", Missing = "" } };
if (needsKey.CanMount) throw new InvalidOperationException("The mount dialog must wait for the missing key.");
Capture(new MountWindow(needsKey), "key");
var selection = new MountWindow(missing);
selection.Show();
selection.GetVisualDescendants().OfType<RadioButton>().Single(r => r.Content is "Image").IsChecked = true;
var selected = (MountModel)selection.DataContext!;
if (selection.GetVisualDescendants().OfType<TextBox>().Single(box => box.Name == "Destination").Text != info.ImageDestination)
    throw new InvalidOperationException("Switching to Image must update the suggested folder.");
if (!selected.CanMount || selected.ForMount(destination, null, null) is not { Mode: "image", Parents: [] })
    throw new InvalidOperationException("Selecting Image without a click must bypass missing parents.");
selection.Close();
var ambiguous = missing with { Info = info with { Choices = [first, second] } };
Capture(new MountWindow(ambiguous), "ambiguous");
var resolved = missing with { Info = info with { Missing = "", Parents = [first, parent] }, Disks = ["OS.vhd", "Data.vhd"] };
if (resolved.ForMount(destination, child, "Data.vhd") is not { Vhd: "Data.vhd", Child: child, Parents: [first, parent] })
    throw new InvalidOperationException("The selected chain was lost.");
Capture(new MountWindow(resolved), "disks");
var longPath = @"\\server\share\images\ABCD\releases\1.00\ABCD_1.00.00_20250101000000_0.app";
var longChain = resolved with { Info = info with { Missing = "", Parents = [longPath, parent], Platform = "ACA", Size = 421L << 20 }, Disks = [] };
Capture(new MountWindow(longChain), "parents");
var raw = missing with { Request = request with { Mode = "image" } };
if (!raw.CanMount || raw.ForMount(destination, child, "Data.vhd") is not { Parents: [], Vhd: null, Child: null })
    throw new InvalidOperationException("Image mode must be independent of the disk chain.");
Capture(new MountWindow(raw), "image");
var advanced = resolved with { Request = request with { Child = child }, Disks = [] };
Capture(new MountWindow(advanced), "advanced");
