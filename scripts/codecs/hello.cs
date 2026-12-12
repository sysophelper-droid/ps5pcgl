// SPDX-License-Identifier: GPL-3.0-or-later
// PS5 PC Game Launcher - the smallest .NET program for the Wine Mono host test
// (host-test.sh, docs/research/WINE_MONO.md): runtime, bitness, a P/Invoke into
// kernel32 (what mixed-mode and C++/CLI code leans on) and a JIT-compiled loop.
using System;
using System.Runtime.InteropServices;

static class Hello
{
    [DllImport("kernel32.dll")] static extern uint GetCurrentProcessId();

    static int Main()
    {
        long sum = 0;
        for (int i = 0; i < 1000000; i++) sum += i % 7;
        Console.WriteLine("hello from .NET {0} 64bit={1} pinvoke={2} sum={3}", Environment.Version,
                          Environment.Is64BitProcess, GetCurrentProcessId() != 0, sum);
        return sum == 2999997 ? 0 : 2;
    }
}
