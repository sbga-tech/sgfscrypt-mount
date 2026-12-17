using SgFscrypt.Client;
using Xunit;

public sealed class ProfileTests : IDisposable
{
    private readonly DirectoryInfo folder = Directory.CreateTempSubdirectory();
    private string FilePath => Path.Combine(folder.FullName, "setup.json");
    private string Absolute(string relative) => Path.GetFullPath(relative, folder.FullName);
    public void Dispose() => folder.Delete(recursive: true);

    [Fact]
    public void MissingOptionalFieldsStillOpenContents()
    {
        File.WriteAllText(FilePath, """
            {"mounts":[{"image":"file.pack"},{"image":"opt/A001.opt","at":"x:"}]}
            """);
        var mounts = Profile.Load(FilePath);
        Assert.Equal("contents", mounts[0].Mode);
        Assert.Equal(Absolute("file.pack"), mounts[0].Image);
        Assert.Equal("X:", mounts[1].At);
        Assert.Equal(new[] { Absolute("file.pack"), Absolute("opt/A001.opt") }, mounts[0].Candidates);
        Assert.Empty(mounts[1].Parents);
    }

    [Fact]
    public void NestedPathsResolveAgainstTheProfileInParentOrder()
    {
        File.WriteAllText(FilePath, """
            {"search":["base"],"mounts":[{"image":"new.app","parents":["base/a.app","b.app"],
              "child":"local/test.vhd","search":["updates"],"at":"mounts/game"}]}
            """);
        var item = Assert.Single(Profile.Load(FilePath));
        Assert.Equal(new[] { Absolute("base/a.app"), Absolute("b.app") }, item.Parents);
        Assert.Equal(new[] { Absolute("updates"), Absolute("base") }, item.Search);
        Assert.Equal(Absolute("mounts/game"), item.At);
        Assert.Equal(Absolute("local/test.vhd"), item.Child);
    }

    [Theory]
    [InlineData("../escape.vhd")]
    [InlineData("C:/outside.vhd")]
    [InlineData("wrong.opt")]
    public void RejectsInvalidInnerDiskBeforeStartingTheHost(string name)
    {
        File.WriteAllText(FilePath, "{\"mounts\":[{\"image\":\"in.app\",\"vhd\":\"" + name + "\"}]}");
        Assert.Throws<InvalidDataException>(() => Profile.Load(FilePath));
    }

    [Fact]
    public void SavedProfileRoundTripsLayersVhdChildModeAndDestination()
    {
        var requests = new[]
        {
            new MountRequest
            {
                Image = Absolute("images/base.app"), Parents = [Absolute("images/old.app"), Absolute("images/new.app")],
                Search = [Absolute("updates")], Child = Absolute("images/test.vhd"), Vhd = @"vhd\inner.vhd",
                At = Absolute("mounts/game")
            },
            new MountRequest { Image = Absolute("images/A001.opt"), Mode = "image", At = "X:" }
        };
        Profile.Save(FilePath, requests);

        var json = File.ReadAllText(FilePath);
        Assert.Contains(@"""image"": ""images\\base.app""", json);
        Assert.Contains(@"""child"": ""images\\test.vhd""", json);
        Assert.DoesNotContain("password", json, StringComparison.OrdinalIgnoreCase);

        var mounts = Profile.Load(FilePath);
        Assert.Equal(2, mounts.Length);
        Assert.Equal(requests[0].Image, mounts[0].Image);
        Assert.Equal(requests[0].Parents, mounts[0].Parents);
        Assert.Equal(requests[0].Search, mounts[0].Search);
        Assert.Equal(requests[0].Child, mounts[0].Child);
        Assert.Equal(requests[0].Vhd, mounts[0].Vhd);
        Assert.Equal(requests[0].At, mounts[0].At);
        Assert.Equal("image", mounts[1].Mode);
        Assert.Equal("X:", mounts[1].At);
    }

    [Fact]
    public void MountedImagesConvertAndRoundTrip()
    {
        var image = Absolute("images/update.app");
        var parent = Absolute("images/base.app");
        var child = Absolute("local/test.vhd");
        var at = Absolute("mounts/game");
        var request = Assert.Single(Profile.FromMounts([new MountedImage
        {
            Image = image, At = at, Mode = "contents", Vhd = @"vhd\inner.vhd", Parents = [parent], Child = child
        }]));
        var plain = Assert.Single(Profile.FromMounts([new MountedImage { Image = Absolute("system.pack"), At = "Y:", Mode = "image" }]));
        Assert.Null(plain.Vhd);
        Assert.Null(plain.Child);

        Profile.Save(FilePath, [request]);
        var loaded = Assert.Single(Profile.Load(FilePath));
        Assert.Equal(image, loaded.Image);
        Assert.Equal(new[] { parent }, loaded.Parents);
        Assert.Equal(@"vhd\inner.vhd", loaded.Vhd);
        Assert.Equal(child, loaded.Child);
        Assert.Equal("contents", loaded.Mode);
        Assert.Equal(at, loaded.At);
    }

    [Fact]
    public void SavedProfileKeepsNetworkSourcesAbsolute()
    {
        Profile.Save(FilePath, [new MountRequest
        {
            Image = @"\\server\share\system.pack", Parents = [@"\\server\share\base.app"], At = "Y:"
        }]);

        var json = File.ReadAllText(FilePath);
        Assert.Contains(@"""image"": ""\\\\server\\share\\system.pack""", json);
        var item = Assert.Single(Profile.Load(FilePath));
        Assert.Equal(@"\\server\share\system.pack", item.Image);
        Assert.Equal(new[] { @"\\server\share\base.app" }, item.Parents);
        Assert.Equal("Y:", item.At);
    }

    [Theory]
    [InlineData("")]
    [InlineData("null")]
    [InlineData("{}")]
    [InlineData("{\"mounts\":[]}")]
    [InlineData("{\"mounts\":null}")]
    [InlineData("{\"mounts\":[null]}")]
    [InlineData("{\"mounts\":[{\"image\":\"a.app\",\"mode\":\"bogus\"}]}")]
    [InlineData("{\"mounts\":[{\"image\":\"a.app\"}],\"extra\":1}")]
    public void InvalidProfilesFailToLoad(string content)
    {
        File.WriteAllText(FilePath, content);
        Assert.Throws<InvalidDataException>(() => Profile.Load(FilePath));
    }

    [Fact]
    public void EmptySaveWritesNothing()
    {
        Assert.Throws<InvalidDataException>(() => Profile.Save(FilePath, []));
        Assert.False(File.Exists(FilePath));
    }
}
