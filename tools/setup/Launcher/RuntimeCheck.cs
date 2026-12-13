using System.IO;
using System.Reflection.PortableExecutable;
using System.Text;

namespace FreeFalcon.Setup;

// Read only PE headers and direct import names. Never load a game DLL into the launcher.
internal static class RuntimeCheck
{
    internal static readonly string[] X64 = [
        "FFViper.exe", "OpenAL32.dll", "openxr_loader.dll", "nvtt30205.dll", "dxcompiler.dll", "dxil.dll"
    ];
    private static readonly string[] X86 = ["st80conv.exe", "ST80W.dll", "ST48W.dll"];

    internal static HashSet<string> Validate(string game)
    {
        if (File.Exists(Path.Combine(game, "dbghelp.dll")))
            throw new InvalidDataException("A local dbghelp.dll would shadow the Windows debug library.");
        var system = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var file in X64.Concat(X86))
        {
            bool win32 = X86.Contains(file);
            var arch = win32 ? Machine.I386 : Machine.Amd64;
            var folder = win32 ? Environment.SpecialFolder.SystemX86 : Environment.SpecialFolder.System;
            var path = Path.Combine(game, file);
            using var stream = File.OpenRead(path);
            using var image = new PEReader(stream);
            CheckMachine(image, file, arch);
            foreach (var name in Imports(image))
            {
                // Windows API set names are virtual contracts, not files on disk.
                if (name.StartsWith("api-ms-", StringComparison.OrdinalIgnoreCase) ||
                    name.StartsWith("ext-ms-", StringComparison.OrdinalIgnoreCase)) continue;
                string dependency = Path.Combine(game, name);
                if (!File.Exists(dependency))
                {
                    dependency = Path.Combine(Environment.GetFolderPath(folder), name);
                    if (!system.Add(dependency)) continue;
                }
                if (!File.Exists(dependency))
                    throw new InvalidDataException($"{file} needs {name} ({arch}). Install the missing runtime and retry.");
                using var dependencyStream = File.OpenRead(dependency);
                using var imported = new PEReader(dependencyStream);
                CheckMachine(imported, name, arch);
            }
        }
        return system;
    }

    private static void CheckMachine(PEReader pe, string file, Machine expected)
    {
        if (pe.PEHeaders.PEHeader == null || pe.PEHeaders.CoffHeader.Machine != expected)
            throw new InvalidDataException($"Incorrect architecture for {file}. Expected {expected}.");
    }

    private static IEnumerable<string> Imports(PEReader pe)
    {
        var directory = pe.PEHeaders.PEHeader!.ImportTableDirectory;
        if (directory.Size == 0) yield break;
        var descriptors = pe.GetSectionData(directory.RelativeVirtualAddress).GetReader(0, directory.Size);
        while (descriptors.RemainingBytes >= 20)
        {
            descriptors.Offset += 12;
            int address = descriptors.ReadInt32();
            if (address == 0) yield break;
            descriptors.Offset += 4;
            var name = pe.GetSectionData(address).GetReader();
            var text = new StringBuilder();
            byte c;
            while ((c = name.ReadByte()) != 0) text.Append((char)c);
            var dll = text.ToString();
            if (dll.Length == 0 || dll.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || dll is "." or "..")
                throw new InvalidDataException("Invalid runtime dependency name.");
            yield return dll;
        }
    }
}
