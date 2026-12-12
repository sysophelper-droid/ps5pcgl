// SPDX-License-Identifier: GPL-3.0-or-later
// PS5 PC Game Launcher package builder (docs/PACKAGING.md): one debug fPKG (PS5 homebrew, license-free mount key from the
// content id and the zero passcode) from the staged app folder of scripts/pkg_build.py.
//
// Modules are NOT fake-signed here: eboot.bin and psfwd/eboot.bin are already signed by scripts/native_app.py, libc.prx is
// the signed system shim, and lapy.elf / psfwd/launcher.elf are raw ELF payloads the app itself sends to the ELF loader
// (fake-signing them, as the library's homebrew packager does with every *.elf, would break them).
//
// Optional sixth argument (2026-11-02, the first .pkg did not start; docs/PACKAGING.md §6): a comma-separated list of files of the
// source folder that are raw ELFs to fake-sign here with the library's ProsperoFself (authority id derived from the ELF type,
// e.g. 0x3100000000000001 for an executable) — the variant "b" of scripts/pkg_build.py for eboot.bin and sce_module/libc.prx.
//
// Usage: ps5pcgl-pkgtool <source folder> <output folder> <content id> <title> <version NN.NN> [fake-sign list]
// Prints one JSON object (output path, size, readiness, warnings); exit code 0 only for a finished package.
using LibProsperoPkg;
using LibProsperoPkg.Content;
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text.Json;

internal static class Program
{
    private static int Main(string[] args)
    {
        if (args.Length != 5 && args.Length != 6)
        {
            Console.Error.WriteLine("usage: ps5pcgl-pkgtool <source> <output> <content id> <title> <version NN.NN> [fake-sign list]");
            return 2;
        }
        var log = new List<string>();
        var clock = System.Diagnostics.Stopwatch.StartNew();
        // Progress goes to stderr at once (scripts/pkg_build.py shows it live); stdout carries only the final JSON.
        void Log(string line) { log.Add(line); Console.Error.WriteLine($"[pkgtool {clock.Elapsed.TotalSeconds,7:F1} s] {line}"); }
        try
        {
            var signed = new List<string>();
            foreach (var rel in args.Length == 6 ? args[5].Split(',', StringSplitOptions.RemoveEmptyEntries) : Array.Empty<string>())
            {
                string path = Path.Combine(args[0], rel);
                byte[] raw = File.ReadAllBytes(path);
                if (!ProsperoFself.IsElf(raw) || ProsperoFself.IsSelf(raw))
                    throw new ArgumentException($"{rel}: expected a raw ELF to fake-sign.");
                Log($"fake-signing {rel} ({raw.Length} B)");
                File.WriteAllBytes(path, ProsperoFself.MakeFself(raw, null));
                signed.Add(rel);
            }
            var result = ProsperoPackageBuilder.Build(new ProsperoBuildOptions
            {
                Mode = ProsperoPackageMode.Homebrew,
                OutputFormat = ProsperoOutputFormat.DebugImage,
                SourceFolder = args[0],
                OutputFolder = args[1],
                ContentId = args[2],
                Title = args[3],
                Version = args[4],
                LicenseFree = false,
                FakeSignSelfModules = false,
                GenerateParamJsonIfMissing = false,
            }, Log);
            Log("checking launch readiness");
            var readiness = ProsperoLaunchReadiness.InspectAppRoot(args[0]);
            var info = new FileInfo(result.OutputPath);
            Console.WriteLine(JsonSerializer.Serialize(new Dictionary<string, object?>
            {
                ["output"] = result.OutputPath,
                ["bytes"] = info.Exists ? info.Length : 0,
                ["launch_ready"] = readiness.IsLaunchReady,
                ["issues"] = readiness.Issues.ToArray(),
                ["modules"] = readiness.Modules.Select(m => $"{m.Path}: {m.Kind}").ToArray(),
                ["warnings"] = result.Warnings.ToArray(),
                ["fake_signed"] = signed.ToArray(),
            }));
            return info.Exists ? 0 : 1;
        }
        catch (Exception e) when (e is ArgumentException or InvalidOperationException or IOException or UnauthorizedAccessException)
        {
            Console.Error.WriteLine($"ps5pcgl-pkgtool: {e.GetType().Name}: {e.Message}");
            return 1;
        }
    }
}
