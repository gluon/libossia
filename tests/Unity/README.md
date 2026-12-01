# Tests of the Unity package without Unity

What of `src/ossia-unity3d` does not depend on UnityEngine, compiled into a
console program with the C# compiler and the .NET runtime that come with the
Unity Editor (or any .NET SDK), and run. The tests of the package itself, in
the Editor, are in `src/ossia-unity3d/Tests`.

```
U=/Applications/Unity/Hub/Editor/<version>/Unity.app/Contents/Resources/Scripting
FX=$(ls -d $U/NetCoreRuntime/shared/Microsoft.NETCore.App/*)
$U/NetCoreRuntime/dotnet $U/DotNetSdkRoslyn/csc.dll -nologo -nostdlib -out:PublishedTest.dll \
  $(for r in System.Runtime System.Console System.Collections System.Private.CoreLib; do echo -r:$FX/$r.dll; done) \
  src/ossia-unity3d/unity3d/impl/Published.cs tests/Unity/PublishedTest.cs
# a runtimeconfig naming the framework of $FX, then
$U/NetCoreRuntime/dotnet PublishedTest.dll
```

`PublishedTest.cs`: a value published by an exposed field comes back
through the message queue as the library holds it (a double as a float, an
array as another array); the binding recognizes it as its own.
