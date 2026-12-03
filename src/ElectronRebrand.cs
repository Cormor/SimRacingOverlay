using System;
using System.Collections.Generic;
using System.ComponentModel;
using System.Diagnostics;
using System.Globalization;
using System.IO;
using System.Runtime.InteropServices;
using System.Text;
using System.Web.Script.Serialization;
using Microsoft.Win32.SafeHandles;

// Zero-dependency Win32 PE resource rebrander for SimRacingOverlay's Electron runtime.
// Renames electron.exe (and electron_wer.dll if present) to the app's own name,
// updates RT_VERSION and optionally embeds app.ico while preserving RT_MANIFEST.
internal static class ElectronRebrand
{
    private const uint LOAD_LIBRARY_AS_DATAFILE = 0x00000002;
    private const ushort LANG_EN_US = 1033; // 0x0409
    private const int ERROR_RESOURCE_DATA_NOT_FOUND = 1812;
    private const int ERROR_RESOURCE_TYPE_NOT_FOUND = 1813;
    private const int ERROR_RESOURCE_NAME_NOT_FOUND = 1814;
    private static readonly IntPtr RT_ICON = new IntPtr(3);
    private static readonly IntPtr RT_GROUP_ICON = new IntPtr(14);
    private static readonly IntPtr RT_VERSION = new IntPtr(16);
    private static readonly IntPtr RT_MANIFEST = new IntPtr(24);

    private delegate bool EnumResNameProc(IntPtr hModule, IntPtr lpszType, IntPtr lpszName, IntPtr lParam);
    private delegate bool EnumResLangProc(IntPtr hModule, IntPtr lpszType, IntPtr lpszName, ushort wIDLanguage, IntPtr lParam);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr LoadLibraryExW(string lpFileName, IntPtr hFile, uint dwFlags);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool FreeLibrary(IntPtr hModule);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EnumResourceNamesW(IntPtr hModule, IntPtr lpszType, EnumResNameProc lpEnumFunc, IntPtr lParam);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EnumResourceLanguagesW(IntPtr hModule, IntPtr lpszType, IntPtr lpszName, EnumResLangProc lpEnumFunc, IntPtr lParam);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    private static extern IntPtr BeginUpdateResourceW(string pFileName, [MarshalAs(UnmanagedType.Bool)] bool bDeleteExistingResources);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, IntPtr lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode, SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool UpdateResourceW(IntPtr hUpdate, IntPtr lpType, string lpName, ushort wLanguage, byte[] lpData, uint cbData);

    [DllImport("kernel32.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool EndUpdateResourceW(IntPtr hUpdate, [MarshalAs(UnmanagedType.Bool)] bool fDiscard);

    [DllImport("imagehlp.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool ImageEnumerateCertificates(SafeFileHandle fileHandle, ushort typeFilter, out uint certificateCount, IntPtr indices, uint indexCount);

    [DllImport("imagehlp.dll", SetLastError = true)]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool ImageRemoveCertificate(SafeFileHandle fileHandle, uint index);

    private sealed class ResourceEntry
    {
        public bool IsInt;
        public ushort IntId;
        public string StringName;
        public ushort Lang;
    }

    private static bool IsResourceNotFoundError(int err)
    {
        return err == ERROR_RESOURCE_DATA_NOT_FOUND ||
               err == ERROR_RESOURCE_TYPE_NOT_FOUND ||
               err == ERROR_RESOURCE_NAME_NOT_FOUND;
    }

    private static uint CountAuthenticodeCertificates(string exePath)
    {
        using (var fs = new FileStream(exePath, FileMode.Open, FileAccess.Read, FileShare.ReadWrite))
        {
            uint count;
            if (!ImageEnumerateCertificates(fs.SafeFileHandle, 0x00FF, out count, IntPtr.Zero, 0))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "ImageEnumerateCertificates failed: " + exePath);
            return count;
        }
    }

    private static uint StripAuthenticodeCertificates(string exePath)
    {
        using (var fs = new FileStream(exePath, FileMode.Open, FileAccess.ReadWrite, FileShare.None))
        {
            uint count;
            if (!ImageEnumerateCertificates(fs.SafeFileHandle, 0x00FF, out count, IntPtr.Zero, 0))
                throw new Win32Exception(Marshal.GetLastWin32Error(), "ImageEnumerateCertificates failed: " + exePath);
            for (int i = (int)count - 1; i >= 0; i--)
            {
                if (!ImageRemoveCertificate(fs.SafeFileHandle, (uint)i))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "ImageRemoveCertificate failed at index " + i);
            }
            return count;
        }
    }

    private static List<ResourceEntry> EnumResources(string exePath, IntPtr resType)
    {
        var entries = new List<ResourceEntry>();
        IntPtr module = LoadLibraryExW(exePath, IntPtr.Zero, LOAD_LIBRARY_AS_DATAFILE);
        if (module == IntPtr.Zero)
            throw new Win32Exception(Marshal.GetLastWin32Error(), "LoadLibraryExW failed: " + exePath);
        try
        {
            Exception langFailure = null;
            bool okNames = EnumResourceNamesW(module, resType, delegate(IntPtr hm, IntPtr lt, IntPtr ln, IntPtr lp)
            {
                ulong raw = unchecked((ulong)ln.ToInt64());
                bool isInt = (raw >> 16) == 0;
                ushort intId = isInt ? (ushort)raw : (ushort)0;
                string strName = isInt ? null : Marshal.PtrToStringUni(ln);
                bool okLangs = EnumResourceLanguagesW(hm, lt, ln, delegate(IntPtr hm2, IntPtr lt2, IntPtr ln2, ushort lang, IntPtr lp2)
                {
                    entries.Add(new ResourceEntry { IsInt = isInt, IntId = intId, StringName = strName, Lang = lang });
                    return true;
                }, IntPtr.Zero);
                if (!okLangs)
                {
                    int err = Marshal.GetLastWin32Error();
                    if (!IsResourceNotFoundError(err))
                    {
                        langFailure = new Win32Exception(err, "EnumResourceLanguagesW failed for resource type " + resType);
                        return false;
                    }
                }
                return true;
            }, IntPtr.Zero);
            if (langFailure != null) throw langFailure;
            if (!okNames)
            {
                int err = Marshal.GetLastWin32Error();
                if (!IsResourceNotFoundError(err))
                    throw new Win32Exception(err, "EnumResourceNamesW failed for resource type " + resType);
            }
        }
        finally
        {
            FreeLibrary(module);
        }
        return entries;
    }

    private static void DeleteResourceEntries(IntPtr hUpdate, IntPtr resType, List<ResourceEntry> entries)
    {
        foreach (var e in entries)
        {
            bool ok = e.IsInt
                ? UpdateResourceW(hUpdate, resType, new IntPtr(e.IntId), e.Lang, null, 0)
                : UpdateResourceW(hUpdate, resType, e.StringName, e.Lang, null, 0);
            if (!ok)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "Failed to remove existing resource type " + resType);
        }
    }

    private static void Align4(MemoryStream ms)
    {
        while ((ms.Position & 3) != 0) ms.WriteByte(0);
    }

    private static byte[] BuildBlock(string key, ushort type, byte[] valueBytes, ushort? overrideValueLength, List<byte[]> children)
    {
        using (var ms = new MemoryStream())
        using (var bw = new BinaryWriter(ms, Encoding.Unicode, true))
        {
            bw.Write((ushort)0);
            bw.Write(overrideValueLength.HasValue ? overrideValueLength.Value : (ushort)(valueBytes != null ? valueBytes.Length : 0));
            bw.Write(type);
            bw.Write(Encoding.Unicode.GetBytes(key + "\0"));
            Align4(ms);
            if (valueBytes != null && valueBytes.Length > 0)
            {
                bw.Write(valueBytes);
                if (children != null && children.Count > 0) Align4(ms);
            }
            if (children != null)
            {
                for (int i = 0; i < children.Count; i++)
                {
                    Align4(ms);
                    bw.Write(children[i]);
                }
            }
            long len = ms.Length;
            if (len > ushort.MaxValue) throw new InvalidOperationException("Version resource block too large.");
            ms.Position = 0;
            bw.Write((ushort)len);
            return ms.ToArray();
        }
    }

    private static ushort[] ParseVersionParts(string versionText)
    {
        var parts = new ushort[4];
        if (string.IsNullOrWhiteSpace(versionText)) return parts;
        string clean = versionText.Trim();
        int dash = clean.IndexOfAny(new[] { '-', '+', ' ' });
        if (dash >= 0) clean = clean.Substring(0, dash);
        string[] segs = clean.Split('.');
        for (int i = 0; i < Math.Min(4, segs.Length); i++)
        {
            ushort val;
            if (ushort.TryParse(segs[i], NumberStyles.Integer, CultureInfo.InvariantCulture, out val)) parts[i] = val;
        }
        return parts;
    }

    private static byte[] BuildVersionInfo(
        string fileVersionStr,
        string productVersionStr,
        string fileDescription,
        string productName,
        string companyName,
        string internalName,
        string originalFilename,
        string legalCopyright)
    {
        ushort[] fv = ParseVersionParts(fileVersionStr);
        ushort[] pv = ParseVersionParts(productVersionStr);

        byte[] fixedInfo;
        using (var ms = new MemoryStream(52))
        using (var bw = new BinaryWriter(ms))
        {
            bw.Write(0xFEEF04BDu);
            bw.Write(0x00010000u);
            bw.Write(((uint)fv[0] << 16) | fv[1]);
            bw.Write(((uint)fv[2] << 16) | fv[3]);
            bw.Write(((uint)pv[0] << 16) | pv[1]);
            bw.Write(((uint)pv[2] << 16) | pv[3]);
            bw.Write(0x0000003Fu);
            bw.Write(0x00000000u);
            bw.Write(0x00040004u); // VOS_NT_WINDOWS32
            bw.Write(0x00000001u); // VFT_APP
            bw.Write(0x00000000u);
            bw.Write(0x00000000u);
            bw.Write(0x00000000u);
            fixedInfo = ms.ToArray();
        }

        var pairs = new List<KeyValuePair<string, string>>();
        Action<string, string> addPair = delegate(string k, string v)
        {
            if (!string.IsNullOrEmpty(v)) pairs.Add(new KeyValuePair<string, string>(k, v));
        };
        addPair("CompanyName", companyName);
        addPair("FileDescription", fileDescription);
        addPair("FileVersion", fileVersionStr);
        addPair("InternalName", internalName);
        addPair("LegalCopyright", legalCopyright);
        addPair("OriginalFilename", originalFilename);
        addPair("ProductName", productName);
        addPair("ProductVersion", productVersionStr);

        var stringBlocks = new List<byte[]>();
        foreach (var kv in pairs)
        {
            string valWithNull = kv.Value + "\0";
            byte[] valBytes = Encoding.Unicode.GetBytes(valWithNull);
            stringBlocks.Add(BuildBlock(kv.Key, 1, valBytes, (ushort)valWithNull.Length, null));
        }

        byte[] stringTable = BuildBlock("040904B0", 1, null, 0, stringBlocks);
        byte[] stringFileInfo = BuildBlock("StringFileInfo", 1, null, 0, new List<byte[]> { stringTable });

        byte[] translationVal = new byte[] { 0x09, 0x04, 0xB0, 0x04 };
        byte[] varBlock = BuildBlock("Translation", 0, translationVal, 4, null);
        byte[] varFileInfo = BuildBlock("VarFileInfo", 1, null, 0, new List<byte[]> { varBlock });

        return BuildBlock("VS_VERSION_INFO", 0, fixedInfo, (ushort)fixedInfo.Length, new List<byte[]> { stringFileInfo, varFileInfo });
    }

    private sealed class IconImage
    {
        public byte Width;
        public byte Height;
        public byte ColorCount;
        public byte Reserved;
        public ushort Planes;
        public ushort BitCount;
        public byte[] Data;
    }

    private static List<IconImage> ParseIco(string icoPath)
    {
        byte[] bytes = File.ReadAllBytes(icoPath);
        if (bytes.Length < 6) throw new InvalidDataException("ICO file is too small: " + icoPath);
        ushort reserved = BitConverter.ToUInt16(bytes, 0);
        ushort type = BitConverter.ToUInt16(bytes, 2);
        ushort count = BitConverter.ToUInt16(bytes, 4);
        if (reserved != 0 || type != 1 || count == 0) throw new InvalidDataException("Invalid ICO header: " + icoPath);
        if ((ulong)bytes.Length < 6UL + (ulong)count * 16UL) throw new InvalidDataException("Truncated ICO directory: " + icoPath);

        var images = new List<IconImage>(count);
        for (int i = 0; i < count; i++)
        {
            int off = 6 + i * 16;
            uint size = BitConverter.ToUInt32(bytes, off + 8);
            uint imgOffset = BitConverter.ToUInt32(bytes, off + 12);
            if (size == 0 || size > int.MaxValue || imgOffset > int.MaxValue || (ulong)imgOffset + (ulong)size > (ulong)bytes.Length)
                throw new InvalidDataException("Invalid ICO image entry #" + i);
            byte[] data = new byte[size];
            Buffer.BlockCopy(bytes, (int)imgOffset, data, 0, (int)size);
            ushort planes = BitConverter.ToUInt16(bytes, off + 4);
            ushort bitCount = BitConverter.ToUInt16(bytes, off + 6);
            if (planes == 0) planes = 1;
            if (bitCount == 0) bitCount = 32;
            images.Add(new IconImage
            {
                Width = bytes[off],
                Height = bytes[off + 1],
                ColorCount = bytes[off + 2],
                Reserved = bytes[off + 3],
                Planes = planes,
                BitCount = bitCount,
                Data = data
            });
        }
        return images;
    }

    private static byte[] BuildGroupIcon(List<IconImage> images)
    {
        using (var ms = new MemoryStream(6 + images.Count * 14))
        using (var bw = new BinaryWriter(ms))
        {
            bw.Write((ushort)0);
            bw.Write((ushort)1);
            bw.Write((ushort)images.Count);
            for (int i = 0; i < images.Count; i++)
            {
                var img = images[i];
                bw.Write(img.Width);
                bw.Write(img.Height);
                bw.Write(img.ColorCount);
                bw.Write(img.Reserved);
                bw.Write(img.Planes);
                bw.Write(img.BitCount);
                bw.Write((uint)img.Data.Length);
                bw.Write((ushort)(i + 1));
            }
            return ms.ToArray();
        }
    }

    private static Dictionary<string, string> ParseArgs(string[] args)
    {
        var map = new Dictionary<string, string>(StringComparer.OrdinalIgnoreCase);
        for (int i = 0; i < args.Length; i++)
        {
            string a = args[i];
            if (!a.StartsWith("--")) throw new ArgumentException("Unexpected argument: " + a);
            string key = a.Substring(2);
            if (string.Equals(key, "strip-signature", StringComparison.OrdinalIgnoreCase))
            {
                map[key] = "true";
                continue;
            }
            if (i + 1 >= args.Length) throw new ArgumentException("Missing value for --" + key);
            map[key] = args[++i];
        }
        string configPath;
        if (map.TryGetValue("config", out configPath) && !string.IsNullOrWhiteSpace(configPath))
        {
            string raw = File.ReadAllText(Path.GetFullPath(configPath), Encoding.UTF8);
            var json = new JavaScriptSerializer();
            var cfg = json.Deserialize<Dictionary<string, object>>(raw);
            if (cfg != null)
            {
                foreach (var kv in cfg)
                {
                    if (kv.Value != null && !map.ContainsKey(kv.Key))
                        map[kv.Key] = Convert.ToString(kv.Value, CultureInfo.InvariantCulture);
                }
            }
        }
        return map;
    }

    private static string GetOpt(Dictionary<string, string> map, string key, string fallback = null)
    {
        string v;
        return map.TryGetValue(key, out v) && !string.IsNullOrWhiteSpace(v) ? v : fallback;
    }

    private static int Main(string[] args)
    {
        try { Console.OutputEncoding = new UTF8Encoding(false); } catch (IOException) { }
        var json = new JavaScriptSerializer();
        try
        {
            // Phase 1: Pure read-only validation and payload preparation before any mutation.
            var opts = ParseArgs(args);
            string dirArg = GetOpt(opts, "dir");
            string exeName = GetOpt(opts, "exe-name");
            if (string.IsNullOrWhiteSpace(dirArg))
                throw new ArgumentException("--dir is required.");
            string dir = Path.GetFullPath(dirArg);
            if (!Directory.Exists(dir))
                throw new DirectoryNotFoundException("Electron runtime directory not found: " + dir);
            if (string.IsNullOrWhiteSpace(exeName))
                throw new ArgumentException("--exe-name is required.");
            if (!exeName.EndsWith(".exe", StringComparison.OrdinalIgnoreCase))
                exeName += ".exe";
            if (exeName.IndexOfAny(Path.GetInvalidFileNameChars()) >= 0 || exeName.IndexOf('\\') >= 0 || exeName.IndexOf('/') >= 0)
                throw new ArgumentException("Invalid executable name: " + exeName);
            if (string.Equals(exeName, "electron.exe", StringComparison.OrdinalIgnoreCase))
                throw new ArgumentException("Target executable name must not remain electron.exe.");

            string baseName = Path.GetFileNameWithoutExtension(exeName);
            string productName = GetOpt(opts, "product-name", baseName);
            string fileDescription = GetOpt(opts, "file-description", productName);
            string companyName = GetOpt(opts, "company-name", "\u783a\u884c");
            string version = GetOpt(opts, "version", "1.0.0");
            string internalName = GetOpt(opts, "internal-name", baseName);
            string legalCopyright = GetOpt(opts, "copyright", null);
            string iconPath = GetOpt(opts, "icon", null);
            bool stripSignature = string.Equals(GetOpt(opts, "strip-signature", "false"), "true", StringComparison.OrdinalIgnoreCase);

            string legacyExe = Path.Combine(dir, "electron.exe");
            string targetExe = Path.Combine(dir, exeName);
            string sourceExe = File.Exists(legacyExe) ? legacyExe : File.Exists(targetExe) ? targetExe : null;
            if (sourceExe == null)
                throw new FileNotFoundException("Neither electron.exe nor " + exeName + " exists in " + dir);

            List<IconImage> iconImages = null;
            if (!string.IsNullOrEmpty(iconPath))
            {
                iconPath = Path.GetFullPath(iconPath);
                if (!File.Exists(iconPath)) throw new FileNotFoundException("Icon file not found: " + iconPath);
                iconImages = ParseIco(iconPath);
            }

            uint existingCerts = CountAuthenticodeCertificates(sourceExe);
            if (existingCerts > 0 && !stripSignature)
                throw new InvalidOperationException("Target executable has " + existingCerts + " Authenticode signature(s). Pass --strip-signature to strip before modifying PE resources and re-sign afterwards.");

            var existingVersions = EnumResources(sourceExe, RT_VERSION);
            var existingIcons = iconImages != null ? EnumResources(sourceExe, RT_ICON) : null;
            var existingGroupIcons = iconImages != null ? EnumResources(sourceExe, RT_GROUP_ICON) : null;
            var manifestsBefore = EnumResources(sourceExe, RT_MANIFEST);

            byte[] versionData = BuildVersionInfo(
                version,
                version,
                fileDescription,
                productName,
                companyName,
                internalName,
                exeName,
                legalCopyright);
            byte[] groupData = iconImages != null ? BuildGroupIcon(iconImages) : null;

            // Phase 2: All validations passed; apply file renames and PE resource updates.
            bool renamedExe = false;
            if (string.Equals(sourceExe, legacyExe, StringComparison.OrdinalIgnoreCase))
            {
                if (File.Exists(targetExe)) File.Delete(targetExe);
                File.Move(legacyExe, targetExe);
                renamedExe = true;
            }

            uint strippedCerts = existingCerts > 0 ? StripAuthenticodeCertificates(targetExe) : 0u;

            string legacyWer = Path.Combine(dir, "electron_wer.dll");
            string targetWer = Path.Combine(dir, baseName + "_wer.dll");
            bool renamedWer = false;
            if (File.Exists(legacyWer))
            {
                if (File.Exists(targetWer)) File.Delete(targetWer);
                File.Move(legacyWer, targetWer);
                renamedWer = true;
            }

            IntPtr hUpdate = BeginUpdateResourceW(targetExe, false);
            if (hUpdate == IntPtr.Zero)
                throw new Win32Exception(Marshal.GetLastWin32Error(), "BeginUpdateResourceW failed: " + targetExe);

            bool ended = false;
            try
            {
                DeleteResourceEntries(hUpdate, RT_VERSION, existingVersions);
                if (!UpdateResourceW(hUpdate, RT_VERSION, new IntPtr(1), LANG_EN_US, versionData, (uint)versionData.Length))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateResourceW(RT_VERSION) failed.");

                if (iconImages != null)
                {
                    DeleteResourceEntries(hUpdate, RT_GROUP_ICON, existingGroupIcons);
                    DeleteResourceEntries(hUpdate, RT_ICON, existingIcons);
                    for (int i = 0; i < iconImages.Count; i++)
                    {
                        byte[] img = iconImages[i].Data;
                        if (!UpdateResourceW(hUpdate, RT_ICON, new IntPtr(i + 1), LANG_EN_US, img, (uint)img.Length))
                            throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateResourceW(RT_ICON #" + (i + 1) + ") failed.");
                    }
                    if (!UpdateResourceW(hUpdate, RT_GROUP_ICON, new IntPtr(1), LANG_EN_US, groupData, (uint)groupData.Length))
                        throw new Win32Exception(Marshal.GetLastWin32Error(), "UpdateResourceW(RT_GROUP_ICON) failed.");
                }

                // EndUpdateResourceW always closes/frees hUpdate regardless of return value.
                ended = true;
                if (!EndUpdateResourceW(hUpdate, false))
                    throw new Win32Exception(Marshal.GetLastWin32Error(), "EndUpdateResourceW failed.");
            }
            finally
            {
                if (!ended) EndUpdateResourceW(hUpdate, true);
            }

            // Phase 3: Readback verification.
            FileVersionInfo readback = FileVersionInfo.GetVersionInfo(targetExe);
            if (!string.Equals(readback.FileDescription, fileDescription, StringComparison.Ordinal) ||
                !string.Equals(readback.ProductName, productName, StringComparison.Ordinal) ||
                !string.Equals(readback.CompanyName, companyName, StringComparison.Ordinal) ||
                !string.Equals(readback.OriginalFilename, exeName, StringComparison.Ordinal) ||
                !string.Equals(readback.InternalName, internalName, StringComparison.Ordinal) ||
                !string.Equals(readback.FileVersion, version, StringComparison.Ordinal) ||
                !string.Equals(readback.ProductVersion, version, StringComparison.Ordinal))
            {
                throw new InvalidOperationException("PE version info readback mismatch after update.");
            }

            int verifiedIconCount = iconImages != null ? EnumResources(targetExe, RT_ICON).Count : 0;
            int verifiedGroupCount = iconImages != null ? EnumResources(targetExe, RT_GROUP_ICON).Count : 0;
            int manifestsAfter = EnumResources(targetExe, RT_MANIFEST).Count;
            if (iconImages != null && (verifiedIconCount != iconImages.Count || verifiedGroupCount != 1))
                throw new InvalidOperationException("Icon resource readback mismatch after update.");
            if (manifestsBefore.Count > 0 && manifestsAfter != manifestsBefore.Count)
                throw new InvalidOperationException("Manifest resource count changed unexpectedly.");

            Console.WriteLine(json.Serialize(new
            {
                ok = true,
                executable = targetExe,
                renamedExe = renamedExe,
                renamedWer = renamedWer,
                werExists = File.Exists(targetWer),
                legacyExeExists = File.Exists(legacyExe),
                existingSignatures = existingCerts,
                strippedSignatures = strippedCerts,
                iconUpdated = iconImages != null,
                iconCount = verifiedIconCount,
                manifestPreserved = manifestsAfter == manifestsBefore.Count,
                versionInfo = new
                {
                    productName = readback.ProductName,
                    fileDescription = readback.FileDescription,
                    companyName = readback.CompanyName,
                    originalFilename = readback.OriginalFilename,
                    internalName = readback.InternalName,
                    fileVersion = readback.FileVersion,
                    productVersion = readback.ProductVersion
                }
            }));
            return 0;
        }
        catch (Exception ex)
        {
            Console.Error.WriteLine(json.Serialize(new { ok = false, error = ex.Message, detail = ex.ToString() }));
            return 1;
        }
    }
}
