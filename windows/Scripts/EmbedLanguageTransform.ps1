# Makes one installer package that shows itself in two languages: a copy of
# the base package with the difference to its localized build embedded as a
# transform. Windows Installer applies a transform stored under the name of
# a language id by itself when that language is among the ones the package's
# summary lists and is the user's display language; everyone else sees the
# base package. `make package` runs this.
param(
    [Parameter(Mandatory = $true)]
    [string]$BasePackage,
    [Parameter(Mandatory = $true)]
    [string]$LocalizedPackage,
    # The localized package's language id, 1028 for zh-TW.
    [Parameter(Mandatory = $true)]
    [int]$Language,
    [Parameter(Mandatory = $true)]
    [string]$Output,
    # wix.exe of the version that built the packages.
    [Parameter(Mandatory = $true)]
    [string]$Wix
)

$ErrorActionPreference = "Stop"

Add-Type -TypeDefinition @'
using System;
using System.Runtime.InteropServices;
using System.Text;

public static class MacishTypeInstallerPackage {
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiOpenDatabaseW(string path, IntPtr persist, out IntPtr database);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiDatabaseOpenViewW(IntPtr database, string query, out IntPtr view);
    [DllImport("msi.dll")]
    static extern uint MsiViewExecute(IntPtr view, IntPtr record);
    [DllImport("msi.dll")]
    static extern uint MsiViewModify(IntPtr view, int mode, IntPtr record);
    [DllImport("msi.dll")]
    static extern IntPtr MsiCreateRecord(uint count);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiRecordSetStringW(IntPtr record, uint field, string value);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiRecordSetStreamW(IntPtr record, uint field, string path);
    [DllImport("msi.dll")]
    static extern uint MsiDatabaseCommit(IntPtr database);
    [DllImport("msi.dll")]
    static extern uint MsiCloseHandle(IntPtr handle);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiGetSummaryInformationW(IntPtr database, string path, uint updateCount, out IntPtr summary);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiSummaryInfoGetPropertyW(IntPtr summary, uint property, out uint type, out int value, IntPtr time, StringBuilder text, ref uint size);
    [DllImport("msi.dll", CharSet = CharSet.Unicode)]
    static extern uint MsiSummaryInfoSetPropertyW(IntPtr summary, uint property, uint type, int value, IntPtr time, string text);
    [DllImport("msi.dll")]
    static extern uint MsiSummaryInfoPersist(IntPtr summary);

    const int c_OpenTransact = 1;
    const int c_ModifyAssign = 3;
    // The summary's Template: "<platform>;<language>[,<language>...]".
    const uint c_Template = 7;
    const uint c_String = 30;

    static void Check(uint result, string step) {
        if (result != 0) throw new Exception(step + " failed: " + result);
    }

    // Stores `transform` in `package` as the substorage `language` names and
    // adds the language to the ones the summary lists. Returns the Template.
    public static string Embed(string package, int language, string transform) {
        IntPtr database;
        Check(MsiOpenDatabaseW(package, (IntPtr)c_OpenTransact, out database), "opening the package");
        try {
            IntPtr view;
            Check(MsiDatabaseOpenViewW(database, "SELECT `Name`, `Data` FROM `_Storages`", out view), "opening the storages");
            IntPtr record = MsiCreateRecord(2);
            try {
                Check(MsiViewExecute(view, IntPtr.Zero), "reading the storages");
                Check(MsiRecordSetStringW(record, 1, language.ToString()), "naming the transform");
                Check(MsiRecordSetStreamW(record, 2, transform), "reading the transform");
                Check(MsiViewModify(view, c_ModifyAssign, record), "storing the transform");
            } finally {
                MsiCloseHandle(record);
                MsiCloseHandle(view);
            }
            IntPtr summary;
            Check(MsiGetSummaryInformationW(database, null, 1, out summary), "opening the summary");
            string template;
            try {
                uint type;
                int number;
                uint size = 256;
                StringBuilder text = new StringBuilder((int)size);
                Check(MsiSummaryInfoGetPropertyW(summary, c_Template, out type, out number, IntPtr.Zero, text, ref size), "reading the template");
                template = text.ToString() + "," + language;
                Check(MsiSummaryInfoSetPropertyW(summary, c_Template, c_String, 0, IntPtr.Zero, template), "writing the template");
                Check(MsiSummaryInfoPersist(summary), "saving the summary");
            } finally {
                MsiCloseHandle(summary);
            }
            Check(MsiDatabaseCommit(database), "saving the package");
            return template;
        } finally {
            MsiCloseHandle(database);
        }
    }
}
'@

$transform = Join-Path (Split-Path $BasePackage) "$Language.mst"
# -serr f: the two builds differ in code page, which a transform between
# languages is expected to change.
& $Wix msi transform $BasePackage $LocalizedPackage -serr f -out $transform -nologo -acceptEula wix7
if ($LASTEXITCODE -ne 0) { throw "could not make the language transform" }
Copy-Item $BasePackage $Output -Force
$template = [MacishTypeInstallerPackage]::Embed($Output, $Language, $transform)
Remove-Item $transform -Force
Write-Host "languages: $template"
