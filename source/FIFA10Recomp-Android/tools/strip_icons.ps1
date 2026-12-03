# Removes the icon resources from an exe (in place): release builds carry no art cut from the game's
# disc (game/res/fifa10.ico, launcher/launcher.ico come from its dashboard art; see mods/make_icons.py).
#   powershell -ExecutionPolicy Bypass -File tools\strip_icons.ps1 <exe>
param([Parameter(Mandatory = $true)][string]$Exe)
$ErrorActionPreference = 'Stop'
Add-Type -TypeDefinition @"
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
public static class IconStrip {
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr LoadLibraryEx(string f, IntPtr h, uint flags);
    [DllImport("kernel32.dll")] static extern bool FreeLibrary(IntPtr h);
    delegate bool NameProc(IntPtr h, IntPtr type, IntPtr name, IntPtr p);
    delegate bool LangProc(IntPtr h, IntPtr type, IntPtr name, ushort lang, IntPtr p);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool EnumResourceNames(IntPtr h, IntPtr type, NameProc cb, IntPtr p);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)] static extern bool EnumResourceLanguages(IntPtr h, IntPtr type, IntPtr name, LangProc cb, IntPtr p);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern IntPtr BeginUpdateResource(string f, bool del);
    [DllImport("kernel32.dll", SetLastError = true, CharSet = CharSet.Unicode)] static extern bool UpdateResource(IntPtr h, IntPtr type, IntPtr name, ushort lang, IntPtr data, uint size);
    [DllImport("kernel32.dll", SetLastError = true)] static extern bool EndUpdateResource(IntPtr h, bool discard);

    // name: an integer id (low word) or a string, kept as either
    class Entry { public int Type; public int Id; public string Name; public ushort Lang; }

    public static int Strip(string path) {
        var found = new List<Entry>();
        IntPtr module = LoadLibraryEx(path, IntPtr.Zero, 2);   // LOAD_LIBRARY_AS_DATAFILE
        if (module == IntPtr.Zero) throw new Exception("can't open " + path);
        try {
            foreach (int type in new[] { 14, 3 }) {   // RT_GROUP_ICON, RT_ICON
                EnumResourceNames(module, (IntPtr)type, (h, t, name, p) => {
                    long v = name.ToInt64();
                    int id = (v >> 16) == 0 ? (int)v : -1;
                    string s = id < 0 ? Marshal.PtrToStringUni(name) : null;
                    EnumResourceLanguages(h, t, name, (h2, t2, n2, lang, p2) => {
                        found.Add(new Entry { Type = type, Id = id, Name = s, Lang = lang });
                        return true;
                    }, IntPtr.Zero);
                    return true;
                }, IntPtr.Zero);
            }
        } finally { FreeLibrary(module); }
        if (found.Count == 0) return 0;
        IntPtr update = BeginUpdateResource(path, false);
        if (update == IntPtr.Zero) throw new Exception("BeginUpdateResource failed: " + Marshal.GetLastWin32Error());
        foreach (var e in found) {
            IntPtr name = e.Id >= 0 ? (IntPtr)e.Id : Marshal.StringToHGlobalUni(e.Name);
            try {
                if (!UpdateResource(update, (IntPtr)e.Type, name, e.Lang, IntPtr.Zero, 0))
                    throw new Exception("UpdateResource failed: " + Marshal.GetLastWin32Error());
            } finally { if (e.Id < 0) Marshal.FreeHGlobal(name); }
        }
        if (!EndUpdateResource(update, false)) throw new Exception("EndUpdateResource failed: " + Marshal.GetLastWin32Error());
        return found.Count;
    }
}
"@
$n = [IconStrip]::Strip((Resolve-Path -LiteralPath $Exe).Path)
"$Exe : $n icon resources removed"
