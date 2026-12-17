using System.ComponentModel;
using SgFscrypt.Client;

namespace SgFscrypt.Gui;

public sealed class BatchRow : INotifyPropertyChanged
{
    private MountModel model;
    private bool selected = true;
    private string? inspectionError;
    private string? mountError;
    private string? destinationError;
    private string? destination;

    internal BatchRow(MountRequest request) => model = new(request, 1, 1);

    public event PropertyChangedEventHandler? PropertyChanged;

    internal MountRequest Request => model.Request;
    internal ImageInfo? Info => model.Info;
    internal string[] Disks => model.Disks;
    internal bool Pending => Selected && !Mounted;
    internal string? InspectProblem => inspectionError ?? (model.HasWarning ? model.Warning : model.NeedsParent
        ? string.IsNullOrEmpty(Info!.Missing) ? "Choose a parent image." : $"Choose a parent image for {Info.Missing}."
        : null);
    internal bool CanMount => Info is not null && destination is not null && InspectProblem is null && Disks.Length == 0;

    public string FileName => model.FileName;
    public string Source => Request.Image;
    public string SelectionName => $"Include {FileName}";
    public string ModeName => $"Mount mode for {FileName}";
    public string EditName => $"Edit {FileName}";
    public string RemoveName => $"Remove {FileName} from batch";
    public string DestinationName => $"Destination for {FileName}";
    public string Summary => model.HasParents ? $"Parent: {Path.GetFileName(Info!.Parents[^1])}" : model.Folder;
    public bool CanEdit => Selected && Editable;
    public string Destination
    {
        get => Request.At ?? destination ?? Info?.Destination ?? "";
        set
        {
            if (value == Destination || Mounted) return;
            model = model with { Request = Request with { At = value } };
            mountError = null;
            Changed(nameof(Destination));
        }
    }

    internal MountRequest Prepared(bool save)
    {
        var request = model.ForMount(destination!, Request.Child, Request.Vhd);
        return save && Request.At is null ? request with { At = null } : request with { At = destination };
    }
    public bool Mounted { get; private set; }
    public bool Editable => !Mounted;
    public bool ShowMode => Editable && model.HasMode;
    public string ModeLabel => ModeIndex == 0 ? "Contents" : "Image";
    public string Error => (model.NeedsKey ? null : InspectProblem) ?? destinationError ?? mountError ?? "";
    public bool HasError => Pending && Error.Length > 0;

    public bool Selected
    {
        get => selected;
        set
        {
            if (selected == value)
                return;
            selected = value;
            Changed(nameof(CanEdit));
            Changed(nameof(HasError));
            Changed(nameof(Selected));
        }
    }

    public int ModeIndex
    {
        get => model.Contents ? 0 : 1;
        set
        {
            if (value is not (0 or 1) || value == ModeIndex)
                return;
            Reset(Request with { Mode = value == 0 ? "contents" : "image" });
            Changed(nameof(ModeIndex));
        }
    }

    internal void SetCandidates(string[] candidates)
    {
        if (Mounted) return;
        var request = Request with { Candidates = candidates };
        if (model.Contents && (model.NeedsParent || model.HasParents || inspectionError is not null))
            Reset(request);
        else
            model = model with { Request = request };
    }

    internal void Reset(MountRequest request)
    {
        model = model with { Request = request, Info = null, Disks = [] };
        inspectionError = mountError = destinationError = destination = null;
        Changed();
    }

    internal void Inspected(ImageInfo? info, string? error)
    {
        model = model with { Info = info };
        inspectionError = error;
        Changed();
    }

    internal void Plan(string? target, string? error)
    {
        if (destination == target && destinationError == error) return;
        destination = target;
        destinationError = error;
        Changed();
    }

    internal void Failed(Exception error)
    {
        model = model with { Disks = error is HostException host ? host.Choices : [] };
        mountError = error.Message;
        Changed();
    }

    internal void Complete(MountedImage mount)
    {
        Mounted = true;
        destination = mount.At;
        mountError = null;
        Changed();
    }

    private void Changed(string? property = null) => PropertyChanged?.Invoke(this, new(property));
}
