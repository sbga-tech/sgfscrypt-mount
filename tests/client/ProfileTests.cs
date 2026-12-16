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
}
